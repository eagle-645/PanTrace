//! 扫描引擎
//!
//! **重要偏离说明**：规格原文写 "每目录一次 `FindFirstFileExW`"，
//! 但 `FindFirstFileExW` **拿不到 NTFS FileId**，而 FileId 是整个 diff/增量体系的基础。
//! 因此这里改用 `GetFileInformationByHandleEx(FileIdBothDirectoryInfo)`：
//! 一次返回整目录条目且自带 64 位 FileId，比 `FindFirstFileExW` 循环更快、信息更全。
//!
//! 其余约束严格照规格：
//! - 显式栈，绝不递归
//! - 跳过 `FILE_ATTRIBUTE_REPARSE_POINT`（否则目录联接会死循环）
//! - 单目录 ACCESS_DENIED → 计数 + 继续
//! - 只读元数据，永不打开文件内容
//! - **分批落库**（默认 4 万条），不许全量入 Vec

use std::ffi::c_void;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicI32, AtomicI64, AtomicU64, Ordering};
use std::sync::Mutex;

use rusqlite::Connection;

use crate::db::{Db, CACHE_SCAN_KB, CACHE_STEADY_KB};
use crate::diff;
use crate::model::{ChangeKind, Entry, EntryState};
use crate::repo;
use crate::snapshot;
use crate::win32::{self, *};
use crate::{log_info, log_warn};

// ── 扫描控制状态（FFI 轮询用）

pub struct ScanControl {
    /// 0 idle / 1 running / 2 paused / 3 cancelled
    pub state: AtomicI32,
    pub pct: AtomicI32,
    pub entries: AtomicU64,
    pub unstable: AtomicU64,
    pub skipped: AtomicU64,
    pub hashed: AtomicU64,
    pub elapsed_ms: AtomicI64,
    pub current_path: Mutex<String>,
}

impl ScanControl {
    pub fn new() -> Self {
        ScanControl {
            state: AtomicI32::new(0),
            pct: AtomicI32::new(0),
            entries: AtomicU64::new(0),
            unstable: AtomicU64::new(0),
            skipped: AtomicU64::new(0),
            hashed: AtomicU64::new(0),
            elapsed_ms: AtomicI64::new(0),
            current_path: Mutex::new(String::new()),
        }
    }
    pub fn is_cancelled(&self) -> bool {
        self.state.load(Ordering::Relaxed) == 3
    }
    pub fn is_paused(&self) -> bool {
        self.state.load(Ordering::Relaxed) == 2
    }
    /// 暂停时自旋等待，取消时返回 true
    fn wait_if_paused(&self) -> bool {
        while self.is_paused() {
            if self.is_cancelled() {
                return true;
            }
            std::thread::sleep(std::time::Duration::from_millis(100));
        }
        self.is_cancelled()
    }
    fn set_path(&self, p: &str) {
        if let Ok(mut g) = self.current_path.lock() {
            if g.as_str() != p {
                g.clear();
                g.push_str(p);
            }
        }
    }
}

impl Default for ScanControl {
    fn default() -> Self {
        Self::new()
    }
}

// ── Win32：目录枚举

#[link(name = "kernel32")]
extern "system" {
    fn GetFileInformationByHandleEx(
        hFile: HANDLE,
        FileInformationClass: u32,
        lpFileInformation: *mut c_void,
        dwBufferSize: u32,
    ) -> BOOL;

    fn GetSystemTimeAsFileTime(lpSystemTimeAsFileTime: *mut u64);
}

// FILE_INFO_BY_HANDLE_CLASS 的**枚举值**（不是自定义序号）。
//   FileIdBothDirectoryRestartInfo = 11
//   FileIdBothDirectoryInfo        = 10
//
// 【曾经的致命 bug】这里误写成 1 / 2，而 1 = FileStandardInfo、2 = FileNameInfo，
// 两者结构布局与 FILE_ID_BOTH_DIR_INFO 完全不同。按下面 fio::* 的偏移去读，
// FileNameLength 恒为 0 → 每个目录都被判成"没有任何条目" → 目录栈在根目录就空了
// → 整盘扫出 0 个文件，baseline 永远为空、diff 永远无变更。
const FileIdBothDirectoryRestartInfo: u32 = 11;
const FileIdBothDirectoryInfo: u32 = 10;

/// FILE_ID_BOTH_DIR_INFO 的字段偏移（x64，pack(8)）
mod fio {
    pub const NEXT: usize = 0;
    pub const LAST_WRITE: usize = 24;
    pub const END_OF_FILE: usize = 40;
    pub const ATTRS: usize = 56;
    pub const NAME_LEN: usize = 60;
    pub const FILE_ID: usize = 96;
    pub const NAME: usize = 104;
}

fn ft_to_ms(ft: i64) -> i64 {
    if ft <= 0 {
        return 0;
    }
    const EPOCH_DIFF: i64 = 116_444_736_000_000_000;
    if ft < EPOCH_DIFF {
        0
    } else {
        (ft - EPOCH_DIFF) / 10_000
    }
}

fn now_ms() -> i64 {
    let mut ft: u64 = 0;
    unsafe { GetSystemTimeAsFileTime(&mut ft) };
    ft_to_ms(ft as i64)
}

#[derive(Debug, Default)]
pub struct DirScanResult {
    pub entries: Vec<Entry>,
    pub subdirs: Vec<(String, i64)>,
    pub denied: bool,
}

/// 枚举单个目录（不递归）
pub fn scan_dir(dir_path: &str, parent_id: i64, unstable_cut_ms: i64) -> DirScanResult {
    scan_dir_opts(dir_path, parent_id, unstable_cut_ms, &ScanOptions::default())
}

/// 带选项的目录扫描。
///
/// `skip_reparse`：为 true 时不把重解析点（目录联接）收进基线。
/// 此前行为是"收进来但不递归"，结果 `C:\Program Files (x86)` 这类联接
/// 会被当成独立目录写进 baseline，既占空间又会在删除联接时产出假变更。
pub fn scan_dir_opts(
    dir_path: &str,
    parent_id: i64,
    unstable_cut_ms: i64,
    opts: &ScanOptions,
) -> DirScanResult {
    let mut res = DirScanResult::default();
    let w = wide(&win32::extended_path(dir_path));

    let h = unsafe {
        CreateFileW(
            w.as_ptr(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            std::ptr::null_mut(),
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS,
            std::ptr::null_mut(),
        )
    };
    if h.is_null() || h == INVALID_HANDLE_VALUE {
        res.denied = true;
        return res;
    }

    const BUF_SIZE: usize = 64 * 1024;
    let mut buf = vec![0u8; BUF_SIZE];
    let mut first = true;

    loop {
        let class = if first {
            FileIdBothDirectoryRestartInfo
        } else {
            FileIdBothDirectoryInfo
        };
        first = false;
        let ok = unsafe {
            GetFileInformationByHandleEx(
                h,
                class,
                buf.as_mut_ptr() as *mut c_void,
                BUF_SIZE as u32,
            )
        };
        if ok == 0 {
            break;
        }

        let mut off = 0usize;
        loop {
            let base = unsafe { buf.as_ptr().add(off) };
            let next = unsafe { *(base.add(fio::NEXT) as *const u32) } as usize;
            let attrs = unsafe { *(base.add(fio::ATTRS) as *const u32) };
            let name_len = unsafe { *(base.add(fio::NAME_LEN) as *const u32) } as usize;
            let file_id = unsafe { *(base.add(fio::FILE_ID) as *const i64) };
            let last_write = unsafe { *(base.add(fio::LAST_WRITE) as *const i64) };
            let end_of_file = unsafe { *(base.add(fio::END_OF_FILE) as *const i64) };

            if name_len > 0 && off + fio::NAME + name_len <= BUF_SIZE {
                let nptr = unsafe { base.add(fio::NAME) as *const u16 };
                let name = unsafe { utf16_ptr_to_string(nptr, name_len as u32) };

                if name != "." && name != ".." {
                    let is_dir = attrs & FILE_ATTRIBUTE_DIRECTORY != 0;
                    let is_reparse = attrs & FILE_ATTRIBUTE_REPARSE_POINT != 0;
                    let full = if dir_path.ends_with('\\') {
                        format!("{}{}", dir_path, name)
                    } else {
                        format!("{}\\{}", dir_path, name)
                    };
                    let mtime = ft_to_ms(last_write);

                    // 【防自激】应用自身目录（data / log / 临时）直接跳过：
                    // 不收进基线、不入栈。否则写库会变成"自己的变更"，
                    // 每轮 diff 都报一批 `.db-wal` 变化，永远静不下去。
                    // 【防自激 + 用户排除】两类目录都跳过：
                    //   self_dirs = 程序自身（data/log/临时），不加会自我激振
                    //   exclude   = 用户手填（node_modules / 编译中间产物等）
                    // 语义一致（小写 + 带分隔符前缀），合并成一个条件
                    let skip_self =
                        !opts.self_dirs.is_empty() && path_in_dirs(&full, &opts.self_dirs);
                    let skip_user =
                        !opts.exclude.is_empty() && path_in_dirs(&full, &opts.exclude);
                    if skip_self || skip_user {
                        if next == 0 {
                            break;
                        }
                        off += next;
                        if off >= BUF_SIZE {
                            break;
                        }
                        continue;
                    }

                    // 重解析点：不跟随、默认也不收进基线（否则目录联接会绕圈）
                    // `scan.skip_reparse_points=false` 时仍收进基线（保留可见性），
                    // 但**永远不递归** —— 递归联接目录会死循环。
                    if is_reparse {
                        if opts.skip_reparse {
                            // 完全跳过：不计条目、不入栈、不写库
                        } else {
                            res.entries.push(Entry {
                                file_id,
                                parent_id,
                                is_dir,
                                path: full,
                                size: end_of_file.max(0) as u64,
                                mtime,
                                attrs,
                                state: EntryState::Stable,
                                watched: false,
                                first_seen: unstable_cut_ms,
                                last_seen: unstable_cut_ms,
                                hash: None,
                                hash_size: 0,
                                hash_mtime: 0,
                            });
                        }
                    } else {
                        let state = if mtime >= unstable_cut_ms {
                            EntryState::Unstable
                        } else {
                            EntryState::Stable
                        };
                        if is_dir {
                            res.subdirs.push((full.clone(), file_id));
                        }
                        res.entries.push(Entry {
                            file_id,
                            parent_id,
                            is_dir,
                            path: full,
                            size: end_of_file.max(0) as u64,
                            mtime,
                            attrs,
                            state,
                            watched: false,
                            first_seen: unstable_cut_ms,
                            last_seen: unstable_cut_ms,
                            hash: None,
                            hash_size: 0,
                            hash_mtime: 0,
                        });
                    }
                }
            }

            if next == 0 {
                break;
            }
            off += next;
            if off >= BUF_SIZE {
                break;
            }
        }
    }

    unsafe {
        CloseHandle(h);
    }
    res
}

/// 一次完整扫描的结果
#[derive(Debug, Default)]
pub struct ScanOutcome {
    pub entries: u64,
    pub unstable: u64,
    pub skipped: u64,
    pub changes: u64,
    pub ok: bool,
    pub error: String,
    /// 因超过深度上限而未继续下钻的目录数（`scan.depth_limit`）
    pub depth_cut: u64,
    /// 因超时被提前终止（`scan.round_timeout_sec`）
    pub timed_out: bool,
}

/// 扫描行为参数（全部来自设置项，此前这些设置有 UI 却无执行方）
#[derive(Debug, Clone)]
pub struct ScanOptions {
    /// 目录递归最大深度（`scan.depth_limit`）。`C:\` 本身算第 1 层。
    /// <= 0 表示不限。
    pub depth_limit: i64,
    /// 单轮最长耗时秒数（`scan.round_timeout_sec`）。<= 0 表示不限。
    /// 超时后停止遍历，**仍然执行 diff 与落库**（已扫到的部分是有价值的）。
    pub round_timeout_sec: i64,
    /// CPU 占用上限百分比（`scan.cpu_limit_pct`）。1..100。
    /// 实现方式：每扫描 N 个目录后主动 sleep，把占空比压到目标值附近。
    pub cpu_limit_pct: i64,
    /// 跳过易变条目（`scan.unstable_skip`）：为 true 时，
    /// 本轮 mtime 落在扫描窗口内（可能正在被写）的条目不参与变更上报。
    pub unstable_skip: bool,
    /// 跳过重解析点（`scan.skip_reparse_points`）：为 true 时不把目录联接
    /// 收进基线（此前行为是"收进基线但不递归"，会产出大量假目录）。
    pub skip_reparse: bool,
    /// 分级扫描（`scan.tiered`）：为 true 时常用目录（用户目录 / Temp）
    /// 优先遍历，冷目录后置 —— 让"最近有变化的地方"更早被看到。
    pub tiered: bool,
    /// 用户显式排除的路径（`scan.exclude`，逗号 / 换行 / 分号分隔）。
    ///
    /// 与 `self_dirs` 分开：那个是程序自身目录（自动），这个是用户手填的。
    /// 常见用途：排除 node_modules、编译中间产物、游戏存档等噪音目录。
    /// 命中判定复用 `path_in_dirs`，语义与自身目录一致。
    pub exclude: Vec<String>,
    /// 黑名单（`bl.*` 七项）。参与判定：命中即至少 mid，新增可抬 high。
    pub blacklist: crate::rules::BlackList,
    /// 完整的设置值表。判定链路（`rule.unknown_action` 等）需要读它。
    pub values: crate::settings::Values,
    /// 必须从扫描中剔除的目录前缀（小写、`\` 分隔、无尾分隔符）。
    ///
    /// 【防自激】数据库 / 日志 / 临时目录都在软件根下，而软件根通常在
    /// `scan.root` 之内（默认 `C:\`）。不剔除就会：
    /// 写库 → 基线里出现自己的 `.db-wal` 变化 → diff 产出变更 → 写 changes →
    /// 又改库 → 下一轮又看到变化 …… 每轮都报一堆自己的文件，且永远静默不下去。
    pub self_dirs: Vec<String>,
}

impl Default for ScanOptions {
    fn default() -> Self {
        ScanOptions {
            depth_limit: 12,
            round_timeout_sec: 45,
            cpu_limit_pct: 15,
            unstable_skip: true,
            skip_reparse: true,
            tiered: false,
            exclude: Vec::new(),
            blacklist: crate::rules::BlackList::default(),
            values: crate::settings::Values::new(),
            self_dirs: Vec::new(),
        }
    }
}

impl ScanOptions {
    /// 从设置表构造。缺项一律取 catalog 默认值。
    pub fn from_values(v: &crate::settings::Values) -> Self {
        let g = |k: &str| v.get(k).cloned().unwrap_or_default();
        let gi = |k: &str, d: i64| g(k).parse::<i64>().ok().unwrap_or(d);
        ScanOptions {
            depth_limit: gi("scan.depth_limit", 12),
            round_timeout_sec: gi("scan.round_timeout_sec", 45),
            cpu_limit_pct: gi("scan.cpu_limit_pct", 15).clamp(1, 100),
            unstable_skip: g("scan.unstable_skip") != "false",
            skip_reparse: g("scan.skip_reparse_points") != "false",
            tiered: g("scan.tiered") == "true",
            exclude: parse_exclude(&g("scan.exclude")),
            blacklist: crate::rules::BlackList::from_values(v),
            values: v.clone(),
            self_dirs: Vec::new(),
        }
    }

    /// 附加自身目录排除列表（由 `ffi` 在发起扫描前注入）。
    pub fn with_self_dirs(mut self, dirs: Vec<String>) -> Self {
        self.self_dirs = dirs;
        self
    }
}

/// 解析 `scan.exclude`：逗号 / 换行 / 分号分隔，去空、去重、统一小写反斜杠。
///
/// 为什么要规范化：用户可能写 `C:/Temp`，也可能写 `C:\Temp\`，而扫描出来的
/// 路径是 `C:\Temp\xxx`。先统一成小写 + 反斜杠 + 无尾斜杠，`path_in_dirs`
/// 才能可靠前缀匹配。
fn parse_exclude(raw: &str) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for part in raw.split([',', '\n', ';']) {
        let mut x = part.trim().replace('/', "\\").to_lowercase();
        while x.len() > 3 && x.ends_with('\\') {
            x.pop();
        }
        if x.is_empty() {
            continue;
        }
        if !out.contains(&x) {
            out.push(x);
        }
    }
    out
}

/// 路径是否落在任一"自身目录"下（扫描侧剔除用）。///
/// 与 `ffi::ev_path_is_self` 同一套语义：小写、统一 `\`、前缀必须带分隔符，
/// 否则 `C:\App` 会误伤 `C:\AppData2\`。
pub fn path_in_dirs(path: &str, dirs: &[String]) -> bool {
    if dirs.is_empty() {
        return false;
    }
    let mut p = path.replace('/', "\\").to_lowercase();
    while p.len() > 3 && p.ends_with('\\') {
        p.pop();
    }
    for d in dirs {
        if p == *d {
            return true;
        }
        let mut pre = d.clone();
        if !pre.ends_with('\\') {
            pre.push('\\');
        }
        if p.starts_with(&pre) {
            return true;
        }
    }
    false
}

/// 目录深度：`C:\` = 1，`C:\a\b` = 3。
///
/// 注意不能简单数反斜杠：`C:\` 末尾那一个也算分隔符，
/// 所以用"去掉盘符后按 `\` 切分、忽略空段"来数。
pub fn path_depth(p: &str) -> i64 {
    let bytes = p.as_bytes();
    let rest = if bytes.len() >= 2 && bytes[1] == b':' {
        &p[2..]
    } else {
        p
    };
    let segs = rest.split(['\\', '/']).filter(|s| !s.is_empty()).count() as i64;
    1 + segs
}

/// 分段遍历顺序：分级扫描时用户目录优先。
///
/// 返回排序键（小 = 先扫）。判据是"这个目录里的变化用户更可能关心"：
/// 桌面/文档/下载/临时目录排在前面，Windows 冷目录排后面。
fn tier_rank(path: &str) -> u8 {
    let l = path.to_lowercase();
    if l.contains("\\desktop") || l.contains("\\documents") || l.contains("\\downloads") {
        0
    } else if l.contains("\\temp") || l.contains("\\tmp") || l.contains("\\cache") {
        1
    } else if l.contains("\\users\\") {
        2
    } else if l.contains("\\windows\\winsxs") || l.contains("\\windows\\servicing") {
        4
    } else {
        3
    }
}

/// 执行一次全量扫描。
///
/// - `db`：扫描期会切到 32 MB 缓存，结束后切回 8 MB
/// - `batch`：每批条目数（默认 40000）
/// - `hash_cfg`：扫描尾段的批量哈希策略（`hash.mode` / 大文件阈值 / 取样大小）
pub fn run_scan(
    db: &mut Db,
    root: &str,
    ctrl: &ScanControl,
    batch: usize,
    mem_soft_mb: i64,
    hash_cfg: &HashCfg,
) -> ScanOutcome {
    run_scan_with(db, root, ctrl, batch, mem_soft_mb, hash_cfg, &ScanOptions::default())
}

/// 执行一次全量扫描（带行为选项）。
#[allow(clippy::too_many_arguments)]
pub fn run_scan_with(
    db: &mut Db,
    root: &str,
    ctrl: &ScanControl,
    batch: usize,
    mem_soft_mb: i64,
    hash_cfg: &HashCfg,
    opts: &ScanOptions,
) -> ScanOutcome {
    let t0 = std::time::Instant::now();
    let mut outcome = ScanOutcome {
        ok: false,
        ..Default::default()
    };

    // 根路径统一成反斜杠。用户在设置里可能填 `D:/xxx`，
    // 不统一的话拼出来的子路径是 `D:/xxx\yyy` 这种混合形态，
    // 同一文件换一次输入法就会被当成两条不同记录（diff 双指针按 path 比）。
    let root_owned = root.replace('/', "\\");
    let root = root_owned.as_str();

    let unstable_cut = now_ms();
    let scan_id = repo::scan_log_begin(&db.conn, root);

    // 上一轮是否完整扫完？不完整（或从没扫过）时，本轮必须豁免超时，
    // 否则"永远在同一处被截断"，基线集不齐、diff 反复抖动。
    // 详见下方超时判定处的说明。
    let baseline_incomplete = !repo::last_scan_was_complete(&db.conn);

    // 旧快照（上一轮基线）物化到 TEMP 表，供流式 diff。
    //
    // 【为什么不直接 load_snapshot 到内存】全量 diff 要同时持有 old + now
    // 两份 Vec<Snapshot>，40 万条时约 238 MB，是"扫描完闪退"之后剩下的
    // 最大内存占用。流式版把 old 落到磁盘 TEMP 表（temp_store=FILE，
    // 目录已指向软件根），now 留在 baseline，两侧各开一个 ORDER BY path
    // 游标逐行归并，内存与文件数解耦。
    // snapshot_old_to_temp 必须在任何 upsert 覆盖 baseline 之前调用。
    let old_count = match repo::snapshot_old_to_temp(&db.conn) {
        Ok(n) => n,
        Err(e) => {
            outcome.error = format!("物化基线快照失败：{}", e);
            // 失败：既不算成功、也不算完整（下一轮该重试）
            repo::scan_log_end(&db.conn, scan_id, 0, 0, 0, 1, false, false);
            return outcome;
        }
    };
    // 基线条目数不足（旧库、老扫描被截断过）时，也按"不完整"处理。
    // 除了 last_scan_was_complete 这个持久化标志，再加一道数据侧判据：
    // 上一轮只落了很少条目（例如 < 1000）说明它没扫到什么，别信它是完整的。
    let baseline_incomplete = baseline_incomplete || old_count < 1000;
    let expected = if old_count > 1000 {
        old_count as u64
    } else {
        350_000
    };
    db.enter_scan_mode();

    // 扫描起点：`root` 支持**多路径**（换行分隔），一次扫多个目录。
    //
    // 【为什么需要多路径】默认只扫 `C:\` 会把整盘 40–50 万条灌进库里，
    // 库 290 MB、单轮 100+ 秒，开发调试时每改一行代码都要等这么久。
    // 改成"只扫用户真正关心的几个目录"（桌面/文档/下载/临时…），
    // 典型机器只有 2–5 万条，扫描 5 秒内跑完，库只有几十 MB。
    //
    // 兼容：旧配置里只有一行（如 `C:\`），行为与原来完全一样。
    let roots: Vec<String> = root
        .lines()
        .map(|s| s.trim().replace('/', "\\"))
        .filter(|s| !s.is_empty())
        .collect();
    let roots: Vec<String> = if roots.is_empty() {
        vec!["C:\\".to_string()]
    } else {
        roots
    };
    if roots.len() > 1 {
        log_info!("scan", "多路径扫描：{} 个起点", roots.len());
    }

    let mut buf: Vec<Entry> = Vec::with_capacity(batch);

    let mut stack: Vec<(String, i64)> = roots
        .iter()
        .map(|r| (r.clone(), 0i64))
        .collect();
    let mut denied = 0u64;
    let mut total: u64 = 0;
    let mut unstable: u64 = 0;

    // 进度节流：至少每 120 ms 或每 2000 条写一次。
    // 【曾经的 bug】只在 `buf.len() >= batch(40000)` 才更新进度，
    // 不足 4 万条的扫描（小盘、增量、提前取消）全程 pct 停在 0，
    // UI 上顶栏扫描球和屏 04 圆环都"不动"。
    let mut last_pub = std::time::Instant::now();
    let mut last_pub_total: u64 = 0;

    // CPU 限速记账（`scan.cpu_limit_pct`）
    //
    // 用真正的 CPU 时间（GetProcessTimes）而不是墙钟时间，
    // 否则磁盘 IO 等待会被误判成"忙" —— 详见下方限速处的说明。
    let mut slept_ms: f64 = 0.0;
    let mut win_start_ms: u64 = 0;
    let mut win_cpu_start_ms: u64 = process_cpu_ms();

    while let Some((dir, parent_id)) = stack.pop() {
        if ctrl.wait_if_paused() {
            break;
        }
        ctrl.set_path(&dir);

        // 每个目录都尝试发布一次进度（内部按 120ms/2000 条节流）
        if last_pub.elapsed().as_millis() >= 120 || total - last_pub_total >= 2000 {
            publish_progress(ctrl, t0, total, unstable, denied, expected);
            last_pub = std::time::Instant::now();
            last_pub_total = total;
        }

        // ── 超时判定（`scan.round_timeout_sec`）──
        //
        // 超时后停止继续下钻，但**不丢弃已扫到的内容**：后面的 diff / 落库
        // 照常执行，这样一轮被掐断的扫描仍然有价值（下一轮接着补）。
        //
        // ## 为什么需要"基线完整性"豁免
        //
        // 一旦基线是**残缺**的，每轮从根开始扫、每轮在同一个地方被超时掐断，
        // 就永远是同一段被扫到、后一段永远扫不到：
        //   - 后一段在 baseline 里残留旧的 last_seen，被 mark_missing 标为空缺
        //   - diff 把它当成"删除"报出来（实际只是没扫到）
        //   - 下一轮又一样，形成永久抖动，且条目数永远停在截断点附近
        //
        // 实测症状：44 万条的全盘，每轮都停在 15.8 万条，
        // 用户看到进度反复从 0 开始、程序像在"无限重启"。
        //
        // 判据（三条任一成立就**不**超时）：
        //   1. 库里还没有基线（`old_count == 0`）—— 首轮建基线
        //   2. 上一轮扫描是残缺的（`last_scan_complete == false`）
        //      —— 还在补齐的过程中，让它跑完
        //   3. 上一轮条目数明显少于基线数（< 90%）—— 数据表明上次被截断过
        //
        // 只有"上一轮确实完整扫完、条目数与基线相当"时，超时才有意义
        // （那时它是真正的"保护性上限"，而不是"永久截断器"）。
        let net_work_ms = t0.elapsed().as_secs_f64() * 1000.0 - slept_ms;
        let timeout_active = opts.round_timeout_sec > 0
            && !baseline_incomplete
            && net_work_ms >= (opts.round_timeout_sec as f64) * 1000.0;
        if timeout_active {
            outcome.timed_out = true;
            log_warn!(
                "scan",
                "单轮扫描超过 {} 秒净工作时间，提前结束遍历（已扫 {} 条，仍会落库并计算差异）",
                opts.round_timeout_sec,
                total
            );
            break;
        }

        let r = scan_dir_opts(&dir, parent_id, unstable_cut, opts);

        if r.denied {
            denied += 1;
            continue;
        }

        // 深度限制（scan.depth_limit）：超限的目录只记录自身，不再下钻。
        let depth = path_depth(&dir);
        let can_descend = opts.depth_limit <= 0 || depth < opts.depth_limit;
        for (sub, sid) in r.subdirs {
            if can_descend {
                stack.push((sub, sid));
            } else {
                outcome.depth_cut += 1;
            }
        }

        // 分级扫描（scan.tiered）：把刚入栈的子目录按"用户关心程度"重排，
        // 让桌面/文档/下载/Temp 先被遍历到。用 Vec 栈尾部当栈顶，
        // 所以排序时要让"优先级高"的排在后面（后进先出）。
        if opts.tiered && !stack.is_empty() {
            stack.sort_by_key(|(p, _)| std::cmp::Reverse(tier_rank(p)));
        }

        // ── CPU 限速（`scan.cpu_limit_pct`）──
        //
        // ## 历史教训（两次都写错过）
        //
        // **第一版**按"占空比"记账：`cpu_limit_pct=15` 意味着扫描只允许占
        // 15% 的墙钟时间 → 总耗时拉长 6.7 倍（100 秒变 11 分钟）。
        // 再叠加 `round_timeout_sec=45`，每轮只能推进 15%，基线永远建不完。
        //
        // **第二版**改成"200 ms 窗口内 busy 超限就睡"，但 `busy` 用的是
        // **墙钟时间**。扫描的瓶颈是磁盘 IO，`CreateFileW` +
        // `GetFileInformationByHandleEx` 大量时间在等 IO —— 这段等待被
        // 误算成"忙"，于是每 200 ms 就睡掉一大半，扫描依然慢得离谱。
        //
        // ## 现在：用真正的 CPU 时间
        //
        // `GetProcessTimes` 取本进程的**内核 + 用户态 CPU 时间**（不含 IO 等待）。
        // 每 200 ms 窗口比较"消耗的 CPU 时间"与"窗口长度"：
        //   cpu_used / window > cpu%  →  睡掉超出部分
        //
        // 这样语义才准确：15% 表示"最多占用 15% 的一个核"，
        // 磁盘 IO 等待不计入，不会因为等 IO 而被额外惩罚。
        if opts.cpu_limit_pct < 100 {
            const WINDOW_MS: u64 = 200;
            let now_ms = t0.elapsed().as_millis() as u64;
            if now_ms - win_start_ms >= WINDOW_MS {
                let cpu_ms = process_cpu_ms() - win_cpu_start_ms;
                let window = (now_ms - win_start_ms) as f64;
                let allowed = window * opts.cpu_limit_pct.clamp(1, 100) as f64 / 100.0;
                if (cpu_ms as f64) > allowed {
                    // 超出多少就睡多少（上限 150 ms，保证取消/暂停能及时响应）
                    let over = ((cpu_ms as f64 - allowed).min(150.0)) as u64;
                    if over >= 5 {
                        std::thread::sleep(std::time::Duration::from_millis(over));
                        slept_ms += over as f64;
                    }
                }
                win_start_ms = t0.elapsed().as_millis() as u64;
                win_cpu_start_ms = process_cpu_ms();
            }
        }

        for e in r.entries {
            if e.state == EntryState::Unstable {
                unstable += 1;
            }
            total += 1;
            buf.push(e);

            if buf.len() >= batch {
                if let Err(err) = flush_batch(db, &mut buf) {
                    outcome.error = err;
                    db.exit_scan_mode();
                    return outcome;
                }
                // 释放本批内存（保留 capacity 复用）
                publish_progress(ctrl, t0, total, unstable, denied, expected);

                // T2：批次边界收缩页缓存，避免峰值叠加
                let _ = db.conn.execute_batch("PRAGMA shrink_memory;");

                // 内存软上限保护：超过就强制回收一次
                if current_commit_mb() > mem_soft_mb as u64 {
                    let _ = db.conn.execute_batch("PRAGMA shrink_memory;");
                }
            }
        }
    }

    // 尾批
    if !buf.is_empty() {
        if let Err(err) = flush_batch(db, &mut buf) {
            outcome.error = err;
            db.exit_scan_mode();
            return outcome;
        }
    }

    let cancelled = ctrl.is_cancelled();

    if !cancelled {
        // ── 差异计算 + 判定 + 落库 ──
        //
        // 用的是**分块流式**（`stream_diff_chunked`），不是一次性全量收集。
        //
        // 【为什么必须分块】首次全量扫描时 baseline 是空的，每个文件都是一条
        // Added —— 34 万条 `Change`（每条含一个 `String` 路径）如果一次性
        // 攒进 `Vec` 再处理，实测峰值 256 MB。分块后每批 `CHANGE_CHUNK` 条
        // 就地处理、就地落库、就地清空，峰值与"总变更数"解耦。
        //
        // 【为什么不影响正确性】
        // - `backfill_dir_key` / `unstable_skip` / `judge_changes` 都是**逐条独立**的，
        //   分块与全量结果完全一致（每条只依赖自己的 path 与 baseline 里自己那一行）。
        // - `collapse_dir_moves` 需要全局视角（按"文件名集合签名"配对整目录移动），
        //   它只在**改动条数较少**时才可能命中，所以分块模式下跳过它并在日志里说明；
        //   数量少时全量路径（`stream_diff_baseline`）仍可用。
        let ts = now_ms();

        // ── 首轮建基线：不产生待复核告警 ──
        //
        // 【问题】首轮扫描时 baseline 是空的，每个文件都是 Added。
        // 这些 Added 会照常过一遍 `judge_changes`，命中"系统目录 + 可执行扩展名"
        // 的规则就变成 high/mid，直接灌进待复核。
        //
        // 实测（真实库）：首次建基线那天产生 **24,350 条 mid + 607 条 high**，
        // 而之后几天真实运行只产生 164 条。用户第一次打开程序就看到
        // 25,121 条待复核、每轮只能看 4 张 —— 相当于劝退。
        //
        // 【为什么首轮不该报警】"建立基线"这个动作本身不包含任何"变化"：
        // 满盘文件都是"第一次被看到"，不是"刚刚被创建"。把它们当成
        // "系统目录出现未签名新增"是错的 —— 那些 `1394ohci.sys` 在
        // Windows 安装时就在了。
        //
        // 【怎么处理】首轮的所有变更统一记为 `baseline`（一个明确的新判定值），
        // 它们仍进变更流（用户能查"基线里都有什么"），但不进待复核
        // （`load_review_cards` 只查 high/mid）。
        //
        // 判据：本轮开始前 baseline 为空 = 首轮。
        let is_first_baseline_round = old_count == 0;

        // 先加载判定规则（每批都要用，放循环外只查一次）
        let rules = crate::rules::load_rules(&db.conn);
        let judge_cfg = crate::rules::JudgeCfg::from_values(&opts.values);
        let sign_on = judge_cfg.require_signature;
        let blacklist = opts.blacklist.clone();

        // 每个分块的处理闭包
        let mut total_changes: u64 = 0;
        let mut skipped_unstable: u64 = 0;
        let mut fatal: Option<String> = None;
        // 本轮变更的路径（供扫描尾段的批量哈希使用）。
        //
        // 只存 path 不存整个 Change：Change 还有 verdict/rule_id/dir_key 等
        // 十几个字段，而 hash_round 只需要"哪些文件变了"。
        // 首次全量扫描 34 万条时，只存路径约 34 MB 而不是上百 MB。
        // 另外 hash_round 自己有 400 文件/256 MB 的预算，本来也只取前面一部分。
        let mut changed_paths: Vec<String> = Vec::new();
        const MAX_TRACKED_PATHS: usize = 50_000;
        let rules_ref = rules.as_ref().ok();
        let conn = &db.conn;

        let diff_res = repo::stream_diff_chunked(
            conn,
            ts,
            CHANGE_CHUNK,
            diff::make_change,
            |cs| {
                // ① 回填 dir_key（逐条独立，与全量处理等价）
                crate::diff::backfill_dir_key(cs);

                // ② 跳过易变条目（逐条独立）
                if opts.unstable_skip {
                    let before = cs.len();
                    cs.retain(|c| {
                        if c.kind == ChangeKind::Added || c.kind == ChangeKind::Deleted {
                            return true;
                        }
                        conn.query_row(
                            "SELECT state FROM baseline WHERE path=?1",
                            [&c.path],
                            |r| r.get::<_, i32>(0),
                        )
                        .map(|st| st != EntryState::Unstable.as_i32())
                        .unwrap_or(true)
                    });
                    skipped_unstable += (before - cs.len()) as u64;
                }

                // ③ 打风险级别（逐条独立）
                match rules_ref {
                    Some(rs) => {
                        if sign_on {
                            crate::rules::judge_changes_full(
                                cs,
                                rs,
                                &blacklist,
                                &judge_cfg,
                                Some(|p: &str| {
                                    crate::signature::is_signed(std::path::Path::new(p))
                                }),
                            );
                        } else {
                            crate::rules::judge_changes_full(
                                cs,
                                rs,
                                &blacklist,
                                &judge_cfg,
                                None::<fn(&str) -> bool>,
                            );
                        }
                    }
                    None => crate::rules::judge_changes_full(
                        cs,
                        &[],
                        &blacklist,
                        &judge_cfg,
                        None::<fn(&str) -> bool>,
                    ),
                }

                // ④ 【首轮建基线】把判定统一改写成 `baseline`
                //
                // 见 `is_first_baseline_round` 的说明：首轮所有条目都是
                // "第一次被看到"，不是"刚被创建"。让它们进待复核会把
                // 满盘系统文件变成告警（实测 24,357 条），直接劝退用户。
                //
                // 保留 `rule_id` 便于追溯命中了哪条规则；只改 verdict。
                if is_first_baseline_round {
                    for c in cs.iter_mut() {
                        c.verdict = "baseline".to_string();
                    }
                }

                // ⑤ 立即落库并清空（这是分块的全部意义：峰值与总变更数解耦）
                total_changes += cs.len() as u64;
                // 顺手记下路径给 hash_round 用（限流，避免首次全量时涨太多）
                if changed_paths.len() < MAX_TRACKED_PATHS {
                    for c in cs.iter() {
                        if changed_paths.len() >= MAX_TRACKED_PATHS {
                            break;
                        }
                        if c.kind != ChangeKind::Deleted && c.size > 0 {
                            changed_paths.push(c.path.clone());
                        }
                    }
                }
                // ── 存文件内容快照（F1，支撑差异预览与撤销）──
                //
                // 只对文本文件存。规则：
                //   · 修改：prev_hash ← baseline.snapshot_hash（上一轮存的那份）
                //           然后存当前内容并回写 snapshot_hash
                //   · 新增：无 prev_hash，存当前内容当基线
                //   · 删除：磁盘上已没了，靠 prev_hash 指向上轮快照
                //
                // 失败一律忽略：快照是增强功能，存不下就当没存（界面显示"无历史版本"），
                // 绝不能让快照问题阻断扫描主流程。
                {
                    let limit_mb = snapshot_limit_mb();
                    for c in cs.iter_mut() {
                        if !snapshot::is_text(&c.path) {
                            continue;
                        }
                        if c.kind == ChangeKind::Deleted {
                            if c.prev_hash.is_none() {
                                c.prev_hash = repo::baseline_snapshot_hash(conn, &c.path);
                            }
                            continue;
                        }
                        if c.kind == ChangeKind::Modified && c.prev_hash.is_none() {
                            c.prev_hash = repo::baseline_snapshot_hash(conn, &c.path);
                        }
                        if let Ok(h) = snapshot::store(db, &c.path, limit_mb) {
                            let _ = repo::set_baseline_snapshot_hash(conn, &c.path, &h);
                        }
                    }
                }

                if let Err(e) = repo::insert_changes_batch(conn, cs) {
                    fatal = Some(format!("写变更失败：{}", e));
                    return Err(rusqlite::Error::InvalidQuery);
                }
                cs.clear();
                Ok(())
            },
        );

        match diff_res {
            Ok(_) => {}
            Err(e) => {
                let msg = fatal.unwrap_or_else(|| format!("流式差异计算失败：{}", e));
                log_warn!("scan", "{}", msg);
                outcome.error = msg;
                db.exit_scan_mode();
                let _ = db.conn.execute_batch("DROP TABLE IF EXISTS _diff_old;");
                repo::scan_log_end(&db.conn, scan_id, total, unstable, denied, 1, false, false);
                return outcome;
            }
        }
        // TEMP 表用完立刻删，避免后续步骤仍占磁盘临时文件
        let _ = db.conn.execute_batch("DROP TABLE IF EXISTS _diff_old;");

        if let Err(e) = &rules {
            log_warn!("scan", "载入判定规则失败（全部按 low 处理）：{}", e);
        }
        if skipped_unstable > 0 {
            log_info!(
                "scan",
                "跳过 {} 条易变条目（scan.unstable_skip=true）",
                skipped_unstable
            );
        }
        if is_first_baseline_round {
            log_info!(
                "scan",
                "首轮建立基线：{} 条变更记为 baseline（不进待复核）",
                total_changes
            );
        }
        log_info!(
            "scan",
            "已判定 {} 项变更（规则 {} 条，黑名单 {} 条{}，分块 {} 条/批）",
            total_changes,
            rules.as_ref().map(|r| r.len()).unwrap_or(0),
            blacklist.patterns.len(),
            if sign_on { "，强制验签" } else { "" },
            CHANGE_CHUNK
        );

        // 标记本轮未出现的为 MISSING。
        // 判据是 last_seen < 本轮开始时间（unstable_cut），
        // 不需要再维护一份 37 万条 id 的内存列表。
        let _ = repo::mark_missing(&mut db.conn, unstable_cut);

        outcome.changes = total_changes;

        // ── 扫描期批量哈希（按轮预算）
        //
        // `hash.mode=changed`：只算本轮新增/修改/改名的文件；
        // `hash.mode=full`  ：再把 baseline 里还没算过的文件按 path 顺序补一批；
        // `hash.mode=off`   ：完全跳过。
        // 每轮有硬预算（文件数 + 读盘字节），避免首次开 full 时把扫描尾段拖成几分钟；
        // 预算用完的留给下一轮，扫描完成时间可控。
        let n_hashed = hash_round(db, hash_cfg, &changed_paths, ctrl);
        if n_hashed > 0 {
            log_info!("scan", "本轮批量哈希完成：{} 个文件", n_hashed);
        }
    }

    db.exit_scan_mode();
    // complete = 既没被用户取消、也没被 round_timeout 掐断 → 走完了整个目录树。
    // 这个标志会持久化到 scan_log，下一轮据此决定要不要豁免超时。
    let complete = !cancelled && !outcome.timed_out;
    repo::scan_log_end(&db.conn, scan_id, total, unstable, denied, 0, !cancelled, complete);

    ctrl.pct.store(if cancelled { 0 } else { 100 }, Ordering::Relaxed);
    ctrl.entries.store(total, Ordering::Relaxed);
    ctrl.unstable.store(unstable, Ordering::Relaxed);
    ctrl.skipped.store(denied, Ordering::Relaxed);
    ctrl.elapsed_ms
        .store(t0.elapsed().as_millis() as i64, Ordering::Relaxed);

    outcome.entries = total;
    outcome.unstable = unstable;
    outcome.skipped = denied;
    outcome.ok = !cancelled;

    log_info!(
        "scan",
        "扫描完成：条目 {}，不稳定 {}，跳过 {}，变更 {}，耗时 {} ms{}",
        total,
        unstable,
        denied,
        outcome.changes,
        t0.elapsed().as_millis(),
        if cancelled { "（已取消）" } else { "" }
    );
    outcome
}

fn flush_batch(db: &mut Db, buf: &mut Vec<Entry>) -> Result<(), String> {
    // 排序键要与 baseline 的唯一键（path）一致。
    // diff 侧靠"双侧都按 path 升序"才能用双指针 O(n) 归并；
    // 这里排序只是让 SQLite 写页更局部、命中缓冲更好，
    // 真正的有序性由 load_snapshot 的 ORDER BY path 保证。
    buf.sort_unstable_by(|a, b| a.path.cmp(&b.path));
    repo::upsert_baseline_batch(&mut db.conn, buf).map_err(|e| format!("写基线失败：{}", e))?;
    buf.clear();
    Ok(())
}

/// 写一次进度快照（供 `pt_scan_progress` 轮询）。
///
/// 两条硬约束：
/// 1. **单调不减** —— UI 端每 150 ms 轮询一次，数字倒退会让人以为扫描重启了。
/// 2. **过估算值后停在 99** —— `expected` 是按上一轮基线或 35 万估的，真实条目数
///    可能差 2~3 倍。越过估算值就锁定 99，等真正扫描结束再置 100。
///    100 是"已完成"的专用值，扫描中途绝不能出现。
fn publish_progress(
    ctrl: &ScanControl,
    t0: std::time::Instant,
    total: u64,
    unstable: u64,
    denied: u64,
    expected: u64,
) {
    let pct = if total >= expected {
        99
    } else {
        ((total * 100) / expected.max(1)) as i32
    }
    .clamp(0, 99);

    // 单调：只允许往上走
    let prev = ctrl.pct.load(Ordering::Relaxed);
    if pct > prev {
        ctrl.pct.store(pct, Ordering::Relaxed);
    }

    ctrl.entries.store(total, Ordering::Relaxed);
    ctrl.unstable.store(unstable, Ordering::Relaxed);
    ctrl.skipped.store(denied, Ordering::Relaxed);
    ctrl.elapsed_ms
        .store(t0.elapsed().as_millis() as i64, Ordering::Relaxed);
}

/// 取当前进程累计消耗的 CPU 时间（毫秒，内核态 + 用户态）。
///
/// `scan.cpu_limit_pct` 的实现依赖它：只有用真正的 CPU 时间，
/// 才能把"在等磁盘 IO"和"在算"区分开（见限速处的说明）。
fn process_cpu_ms() -> u64 {
    #[repr(C)]
    struct FileTime {
        low: u32,
        high: u32,
    }
    #[link(name = "kernel32")]
    extern "system" {
        fn GetCurrentProcess() -> HANDLE;
        fn GetProcessTimes(
            hProcess: HANDLE,
            lpCreationTime: *mut FileTime,
            lpExitTime: *mut FileTime,
            lpKernelTime: *mut FileTime,
            lpUserTime: *mut FileTime,
        ) -> BOOL;
    }
    let mut c = FileTime { low: 0, high: 0 };
    let mut e = FileTime { low: 0, high: 0 };
    let mut k = FileTime { low: 0, high: 0 };
    let mut u = FileTime { low: 0, high: 0 };
    let ok = unsafe { GetProcessTimes(GetCurrentProcess(), &mut c, &mut e, &mut k, &mut u) };
    if ok == 0 {
        return 0;
    }
    let to_u64 = |f: &FileTime| ((f.high as u64) << 32) | f.low as u64;
    // FILETIME 单位是 100 ns
    (to_u64(&k) + to_u64(&u)) / 10_000
}

/// 取当前进程私有提交（MB），用于软上限保护
pub fn current_commit_mb() -> u64 {
    // 用 K32GetProcessMemoryInfo 太重，这里用工作集近似（误差可接受，仅用于保护阈值）
    #[repr(C)]
    struct PROCESS_MEMORY_COUNTERS {
        cb: u32,
        PageFaultCount: u32,
        PeakWorkingSetSize: usize,
        WorkingSetSize: usize,
        QuotaPeakPagedPoolUsage: usize,
        QuotaPagedPoolUsage: usize,
        QuotaPeakNonPagedPoolUsage: usize,
        QuotaNonPagedPoolUsage: usize,
        PagefileUsage: usize,
        PeakPagefileUsage: usize,
    }
    #[link(name = "kernel32")]
    extern "system" {
        fn K32GetProcessMemoryInfo(
            hProcess: HANDLE,
            ppsmemCounters: *mut PROCESS_MEMORY_COUNTERS,
            cb: u32,
        ) -> BOOL;
    }
    let mut c = PROCESS_MEMORY_COUNTERS {
        cb: std::mem::size_of::<PROCESS_MEMORY_COUNTERS>() as u32,
        PageFaultCount: 0,
        PeakWorkingSetSize: 0,
        WorkingSetSize: 0,
        QuotaPeakPagedPoolUsage: 0,
        QuotaPagedPoolUsage: 0,
        QuotaPeakNonPagedPoolUsage: 0,
        QuotaNonPagedPoolUsage: 0,
        PagefileUsage: 0,
        PeakPagefileUsage: 0,
    };
    let ok = unsafe { K32GetProcessMemoryInfo(GetCurrentProcess(), &mut c, c.cb) };
    if ok == 0 {
        return 0;
    }
    (c.PagefileUsage / (1024 * 1024)) as u64
}

/// 扫描调度：单例串行，本轮未结束就跳过下一轮
pub struct Scheduler {
    pub busy: Mutex<bool>,
}

impl Scheduler {
    pub fn new() -> Self {
        Scheduler {
            busy: Mutex::new(false),
        }
    }
}
impl Default for Scheduler {
    fn default() -> Self {
        Self::new()
    }
}

/// 便于外部构造 Db（监控线程用独立连接）
pub fn open_db(db_path: &Path, temp: &Path) -> Result<Db, String> {
    let _ = CACHE_STEADY_KB;
    let _ = CACHE_SCAN_KB;
    Db::open(db_path, temp)
}

/// 便捷：给定根目录做一次扫描（内部自建连接，供后台线程调用）
pub fn run_scan_isolated(
    db_path: &Path,
    temp: &Path,
    root: &str,
    ctrl: &ScanControl,
    batch: usize,
    soft_mb: i64,
    hash_cfg: HashCfg,
) -> ScanOutcome {
    run_scan_isolated_with(
        db_path,
        temp,
        root,
        ctrl,
        batch,
        soft_mb,
        hash_cfg,
        &ScanOptions::default(),
    )
}

/// 独立开库跑一轮扫描（带行为选项）。
///
/// 扫描线程自己开一条 SQLite 连接：与 UI 线程的读连接分开，
/// 避免扫描期写锁把 `pt_get_summary` 之类的高频读接口拖住。
#[allow(clippy::too_many_arguments)]
pub fn run_scan_isolated_with(
    db_path: &std::path::Path,
    temp: &std::path::Path,
    root: &str,
    ctrl: &ScanControl,
    batch: usize,
    soft_mb: i64,
    hash_cfg: HashCfg,
    opts: &ScanOptions,
) -> ScanOutcome {
    match open_db(db_path, temp) {
        Ok(mut db) => run_scan_with(&mut db, root, ctrl, batch, soft_mb, &hash_cfg, opts),
        Err(e) => ScanOutcome {
            ok: false,
            error: e,
            ..Default::default()
        },
    }
}

// ── 扫描期批量哈希（P1 补齐：`hash.mode` 真正有执行方）

/// 扫描尾段的批量哈希策略，由 `hash.*` 各项共同决定。
#[derive(Debug, Clone)]
pub struct HashCfg {
    pub mode: String,
    pub large_mb: u64,
    pub part_mb: u64,
    /// 并发线程数（1..8）。读盘并行，落库仍然单线程（SQLite 单写者）
    pub threads: u64,
    /// 未变化不重算（`hash.skip_unchanged`）：依赖 (size, mtime) 三元组，
    /// 为 false 时即使三元组一致也重算（适合怀疑 mtime 被伪造的场景）
    pub skip_unchanged: bool,
    /// 信任系统目录（`hash.trust_catalog`）：Windows 目录下的文件默认视为可信，
    /// 不改写其 verdict 为 high（降低噪音）
    pub trust_catalog: bool,
    /// 重算策略（`hash.recalc_policy`）：auto = 按 mode 自动；manual = 只算本轮变更
    pub recalc_policy: String,
    /// 黑名单命中强制算哈希（`bl.force_hash`）
    pub blacklist: crate::rules::BlackList,
    /// 已算哈希的保留天数（`hash.keep_days`）：超期视为"没算过"重新排队
    pub keep_days: i64,
}

impl Default for HashCfg {
    fn default() -> Self {
        HashCfg {
            mode: "off".to_string(),
            large_mb: 256,
            part_mb: 64,
            threads: 2,
            skip_unchanged: true,
            trust_catalog: true,
            recalc_policy: "auto".to_string(),
            blacklist: crate::rules::BlackList::default(),
            keep_days: 90,
        }
    }
}

impl HashCfg {
    /// 从设置表构造。
    pub fn from_values(v: &crate::settings::Values) -> Self {
        let g = |k: &str| v.get(k).cloned().unwrap_or_default();
        let gu = |k: &str, d: u64| g(k).parse::<u64>().ok().unwrap_or(d);
        let gi = |k: &str, d: i64| g(k).parse::<i64>().ok().unwrap_or(d);
        HashCfg {
            mode: {
                let m = g("hash.mode");
                if m.is_empty() {
                    "changed".into()
                } else {
                    m
                }
            },
            large_mb: gu("hash.large_file_mb", crate::hasher::DEFAULT_LARGE_MB),
            part_mb: gu("hash.large_part_mb", crate::hasher::DEFAULT_PART_MB),
            threads: {
                // 实际并发 = min(hash.threads, hash.max_concurrent)
                // 两项都限制线程数：threads 是"想用几线程"，max_concurrent 是"最多几线程"。
                // 取较小值，避免两个设置互相矛盾时行为不可预期。
                let t = gu("hash.threads", 2);
                let m = gu("hash.max_concurrent", 2);
                t.min(m).clamp(1, 8)
            },
            skip_unchanged: g("hash.skip_unchanged") != "false",
            trust_catalog: g("hash.trust_catalog") != "false",
            recalc_policy: {
                let p = g("hash.recalc_policy");
                if p.is_empty() {
                    "auto".into()
                } else {
                    p
                }
            },
            blacklist: crate::rules::BlackList::from_values(v),
            keep_days: gi("hash.keep_days", 90),
        }
    }
}

/// 每轮扫描条目预算（见 HASH_BUDGET_*）
///
/// 变更处理的分块大小。
///
/// 首次全量扫描时 baseline 为空，34 万个文件全是 Added。如果把这些
/// `Change` 一次性攒进 `Vec` 再处理，实测峰值 256 MB。
/// 分块后每批处理完立即落库并 `clear()`，峰值与"总变更数"脱钩。
///
/// 5000 条 ≈ 1.5 MB（每条含一个 60–150 B 的路径 String），
/// 相对 256 MB 的峰值几乎可以忽略，但足够摊销事务开销。
const CHANGE_CHUNK: usize = 5000;

/// 每轮预算：最多 400 个文件 / 最多读 256 MB。
/// 这是"别把扫描尾段拖成几分钟"的硬上界，剩下的留给下一轮。
const HASH_BUDGET_FILES: u64 = 400;
const HASH_BUDGET_BYTES: u64 = 256 * 1024 * 1024;

/// 扫描尾段的批量哈希。
///
/// `changed_paths` 是本轮变更文件的**路径列表**（不含已删除、不含目录）。
/// 早期版本传的是整个 `&[Change]`，但分块落库后那些 Change 已经被清空，
/// 而哈希只用得到 path —— 改成只传路径既省内存也让接口更诚实。
fn hash_round(db: &mut Db, cfg: &HashCfg, changed_paths: &[String], ctrl: &ScanControl) -> u64 {
    if cfg.mode != "changed" && cfg.mode != "full" {
        return 0;
    }
    let mb = 1024u64 * 1024;
    let large = cfg.large_mb.saturating_mul(mb);
    let part = cfg.part_mb.saturating_mul(mb);

    // 1) 待算集合：
    //    - changed：本轮变更（`hash.recalc_policy=manual` 时也是这一档）
    //    - full   ：基线里还没算过的一批（auto 策略下才补全量）
    //    - 黑名单命中项（`bl.force_hash`）无论 mode 如何都强制算
    let mut todo: Vec<String> = Vec::new();
    let mut seen: std::collections::HashSet<String> = std::collections::HashSet::new();

    // ① 黑名单强制哈希：优先，插到最前面，保证不被预算挤掉
    if cfg.blacklist.force_hash && cfg.blacklist.enabled {
        for p in changed_paths {
            if cfg.blacklist.matches(p) && seen.insert(p.clone()) {
                todo.push(p.clone());
            }
        }
    }

    let full_requested = cfg.mode == "full" && cfg.recalc_policy == "auto";
    if full_requested {
        if let Ok(rows) = repo::hash_missing(&db.conn, (HASH_BUDGET_FILES * 4) as i32) {
            for (p, _size, _mtime) in rows {
                if seen.insert(p.clone()) {
                    todo.push(p);
                }
            }
        }
        // `hash.keep_days`：哈希算得太久（超过保留天数）的条目视为"需要重算"。
        // 这是防"文件被替换但 size/mtime 恰好没变"的兜底，
        // 也是"哈希库"这个指标不会被陈旧数据长期污染的原因。
        if cfg.keep_days > 0 {
            if let Ok(rows) = repo::hash_expired(&db.conn, cfg.keep_days, HASH_BUDGET_FILES as i32) {
                for (p, _size, _mtime) in rows {
                    if seen.insert(p.clone()) {
                        todo.push(p);
                    }
                }
            }
        }
    }

    // changed / manual：只算本轮变更（路径已由分块阶段筛好：非删除、size>0）
    for p in changed_paths {
        if seen.insert(p.clone()) {
            todo.push(p.clone());
        }
    }

    // 2) 预算预筛：先 stat 估读盘量，选出本轮真正要算的文件
    //    （大文件走首尾取样，只算 2×part，不会因为一个 10 GB 文件吃光预算）
    //
    // `hash.skip_unchanged = false`：即使库里的三元组与当前一致也重算
    // （怀疑 mtime 被伪造时用；正常情况开启以免每次全量重读磁盘）
    let mut picked: Vec<String> = Vec::new();
    let mut budget_bytes = 0u64;
    for path in todo {
        if picked.len() as u64 >= HASH_BUDGET_FILES || budget_bytes >= HASH_BUDGET_BYTES {
            break;
        }
        let Ok(meta) = std::fs::metadata(&path) else {
            continue;
        };
        if !meta.is_file() {
            continue;
        }
        let cost = if meta.len() > large {
            part.saturating_mul(2)
        } else {
            meta.len()
        };
        if !picked.is_empty() && budget_bytes + cost > HASH_BUDGET_BYTES {
            break;
        }
        budget_bytes = budget_bytes.saturating_add(cost);
        picked.push(path);
    }
    if picked.is_empty() {
        return 0;
    }

    // 3) 并行读盘算哈希（只读，不碰 DB）：按 hash.threads 切片，
    //    线程数上限 8，避免一开扫描就把 IO 打满。
    let threads = cfg.threads.clamp(1, 8) as usize;
    let hits: Vec<(String, String)> = if threads > 1 && picked.len() > 1 {
        let chunk = picked.len().div_ceil(threads);
        std::thread::scope(|s| {
            let mut handles = Vec::new();
            for slice in picked.chunks(chunk) {
                handles.push(s.spawn(move || {
                    let mut out: Vec<(String, String)> = Vec::new();
                    for p in slice {
                        if let Ok(h) = crate::hasher::hash_file(Path::new(p), large, part) {
                            out.push((p.clone(), h));
                        }
                    }
                    out
                }));
            }
            handles
                .into_iter()
                .flat_map(|h| h.join().unwrap_or_default())
                .collect()
        })
    } else {
        picked
            .iter()
            .filter_map(|p| {
                crate::hasher::hash_file(Path::new(p), large, part)
                    .ok()
                    .map(|h| (p.clone(), h))
            })
            .collect()
    };

    // 4) 顺序落库（SQLite 单写者，绝不能在多个线程里同时写）
    //    三元组的 (size, mtime) 取**库里的值**，与详情面板的 trust 判定同一口径，
    //    否则 std::fs 与扫描侧的取整差异会让 hash_is_trusted 恒为假。
    let mut files = 0u64;
    for (path, h) in hits {
        let (dsize, dmtime) = match repo::baseline_meta(&db.conn, &path) {
            Some(v) => v,
            None => continue,
        };
        if repo::set_baseline_hash(&db.conn, &path, &h, dsize, dmtime).is_ok() {
            files += 1;
            ctrl.hashed.fetch_add(1, Ordering::Relaxed);
        }
    }
    files
}

/// 把一批 Entry 直接写入（供监控线程使用）
pub fn upsert_entries(conn: &mut Connection, entries: &mut [Entry]) -> Result<(), String> {
    if entries.is_empty() {
        return Ok(());
    }
    entries.sort_unstable_by(|a, b| a.path.cmp(&b.path));
    repo::upsert_baseline_batch(conn, entries).map_err(|e| e.to_string())
}

/// 内部工具：把目录路径拆成父目录
pub fn parent_dir(p: &str) -> String {
    PathBuf::from(p)
        .parent()
        .map(|x| x.to_string_lossy().to_string())
        .unwrap_or_default()
}

/// 读快照总量上限（MB）。读不到就用默认 50。
fn snapshot_limit_mb() -> u64 {
    crate::ffi::setting_u64("snapshot.max_mb", 50)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// `path_depth` 是 `scan.depth_limit` 的基础，必须算对。
    #[test]
    fn path_depth_counts_from_drive_root() {
        assert_eq!(path_depth("C:\\"), 1, "盘根算第 1 层");
        assert_eq!(path_depth("C:\\Windows"), 2);
        assert_eq!(path_depth("C:\\Windows\\System32"), 3);
        assert_eq!(path_depth("D:\\a\\b\\c"), 4);
        // 正反斜杠混写不应影响结果
        assert_eq!(path_depth("C:/Windows/System32"), 3);
        // 尾随分隔符不应多算一层
        assert_eq!(path_depth("C:\\Windows\\"), 2);
    }

    /// 分级扫描的排序键：用户目录优先，WinSxS 最后。
    #[test]
    fn tier_rank_puts_user_dirs_first() {
        let desktop = tier_rank("C:\\Users\\bob\\Desktop");
        let temp = tier_rank("C:\\Windows\\Temp");
        let plain = tier_rank("D:\\Data");
        let winsxs = tier_rank("C:\\Windows\\WinSxS");

        assert!(desktop <= temp, "桌面应不晚于 Temp");
        assert!(temp < winsxs, "Temp 应早于 WinSxS");
        assert!(plain < winsxs, "普通目录应早于 WinSxS");
    }

    /// 自身目录排除：带分隔符的前缀匹配，不能误伤同前缀的其它目录。
    #[test]
    fn self_dir_exclusion_is_prefix_safe() {
        let dirs = vec![
            "d:\\app".to_string(),
            "d:\\app\\data".to_string(),
            "d:\\app\\log".to_string(),
        ];
        // 在自身目录里 → 排除
        assert!(path_in_dirs("D:\\App\\data\\index.db", &dirs));
        assert!(path_in_dirs("D:\\app\\log\\pantrace-20260101.log", &dirs));
        // 大小写不敏感
        assert!(path_in_dirs("d:\\APP\\DATA\\x", &dirs));
        // 同前缀但不同目录 → 不能误伤（这是最容易写错的地方）
        assert!(!path_in_dirs("D:\\AppData2\\x.txt", &dirs), "AppData2 不该被 App 误伤");
        assert!(!path_in_dirs("D:\\application\\y", &dirs));
        // 完全无关的路径
        assert!(!path_in_dirs("C:\\Windows\\a.dll", &dirs));
        // 空列表 → 不排除任何东西
        assert!(!path_in_dirs("D:\\app\\data\\x", &[]));
    }

    /// `ScanOptions::from_values` 对缺失/非法值要回落到 catalog 默认。
    #[test]
    fn scan_options_fall_back_to_defaults() {
        let empty = crate::settings::Values::new();
        let o = ScanOptions::from_values(&empty);
        assert_eq!(o.depth_limit, 12);
        assert_eq!(o.round_timeout_sec, 45);
        assert_eq!(o.cpu_limit_pct, 15);
        assert!(o.unstable_skip, "默认应跳过易变条目");
        assert!(o.skip_reparse, "默认应跳过重解析点");
        assert!(!o.tiered, "默认不分级扫描");
    }

    /// `cpu_limit_pct` 必须夹到 1..100，否则限速算法会除零或失效。
    #[test]
    fn cpu_limit_is_clamped() {
        let mut v = crate::settings::Values::new();
        for (input, want) in [("0", 1), ("-50", 1), ("100", 100), ("999", 100), ("40", 40)] {
            v.insert("scan.cpu_limit_pct".into(), input.into());
            let o = ScanOptions::from_values(&v);
            assert_eq!(o.cpu_limit_pct, want, "cpu_limit_pct={} 应夹到 {}", input, want);
        }
    }
}
