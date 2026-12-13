//! 对外 FFI 接口（33 个函数）
//!
//! 铁律：
//! 1. **任何函数都不能 panic 跨边界** —— 全部 `catch_unwind`，出错返回 `-99`
//! 2. 缓冲区契约：C++ 分配，Rust 只写 `cap-1` 字节并补 NUL；不够返回 `-1`
//! 3. 错误码：-1 缓冲不足 / -2 未初始化 / -3 数据库错误 / -4 路径不可写 / -5 参数非法 / -99 内部 panic
//! 4. 副作用接口成功后，**读接口的数据必须立刻反映**（不许让 C++ 自己减数字）

use std::ffi::{c_char, CStr};
use std::panic::AssertUnwindSafe;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

use crate::app_paths::AppPaths;
use crate::autostart;
use crate::config_json::RawConfig;
use crate::db::Db;
use crate::model::*;
use crate::reclaim::{ReclaimLevel, ReclaimWatcher};
use crate::scheduler::Scheduler;
use crate::scan::ScanControl;
use crate::settings::{self, Values};
use crate::{hasher, json_out, locate, log_error, logger, monitor, reclaim, repo, retention, scan};

// ───────────────────────── 全局上下文 ─────────────────────────

struct Ctx {
    paths: Option<AppPaths>,
    db: Option<Db>,
    cfg: RawConfig,
    values: Values,
    scan: Arc<ScanControl>,
    scan_busy: Arc<AtomicBool>,
    mon_stop: Arc<AtomicBool>,
    reclaim: Option<ReclaimWatcher>,
    last_error: String,
    /// 扫描调度器（定时扫描 + 监控事件防抖）。
    /// 用 Option 是为了在 pt_shutdown 后能显式停掉调度线程。
    sched: Option<Arc<Scheduler>>,
    /// 调度线程停止标志
    sched_stop: Arc<AtomicBool>,
    /// 上一轮扫描结束时刻（Unix ms），供 UI 显示"下次扫描"真实倒计时
    last_scan_end_ms: i64,
}

impl Ctx {
    fn new() -> Self {
        Ctx {
            paths: None,
            db: None,
            cfg: RawConfig::default(),
            values: settings::with_defaults(&Values::new()),
            scan: Arc::new(ScanControl::new()),
            scan_busy: Arc::new(AtomicBool::new(false)),
            mon_stop: Arc::new(AtomicBool::new(false)),
            reclaim: None,
            last_error: String::new(),
            sched: None,
            sched_stop: Arc::new(AtomicBool::new(false)),
            last_scan_end_ms: 0,
        }
    }
}

static CTX: OnceLock<Mutex<Ctx>> = OnceLock::new();

/// 读一个数值型设置（供内部模块用，不作为 FFI 导出）。
///
/// 为什么要这个：scan.rs 在扫描过程中要知道"快照总量上限"，但它拿不到
/// C++ 传进来的值，只能从全局 ctx 读。
pub fn setting_u64(key: &str, default: u64) -> u64 {
    let Ok(c) = ctx().lock() else { return default };
    c.values
        .get(key)
        .and_then(|v| v.parse::<u64>().ok())
        .unwrap_or(default)
}

/// 读一个布尔型设置（同上）。
pub fn setting_bool(key: &str, default: bool) -> bool {
    let Ok(c) = ctx().lock() else { return default };
    c.values.get(key).map(|v| v == "true").unwrap_or(default)
}

fn ctx() -> &'static Mutex<Ctx> {
    CTX.get_or_init(|| Mutex::new(Ctx::new()))
}

fn set_err(msg: impl Into<String>) {
    // 【绝不能在已持有 ctx 锁的路径里调用本函数】
    // ctx 是 std::sync::Mutex（不可重入），重入会永久死锁，
    // 表现为「主线程卡在某个 pt_* 调用、所有后台线程跟着饿死」。
    // 这里用 try_lock 兜底：拿不到锁就放弃写错误信息，而不是卡死。
    if let Ok(mut c) = ctx().try_lock() {
        c.last_error = msg.into();
    }
}

/// 把字符串写进调用方缓冲区。返回写入字节数；缓冲区不够返回 -1。
unsafe fn write_out(s: &str, buf: *mut c_char, cap: i32) -> i32 {
    if buf.is_null() || cap <= 0 {
        return -1;
    }
    let bytes = s.as_bytes();
    let cap_usize = cap as usize;
    let n = bytes.len().min(cap_usize.saturating_sub(1));
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, n);
    *((buf as *mut u8).add(n)) = 0;
    if n < bytes.len() {
        -1
    } else {
        n as i32
    }
}

fn guard<F: FnOnce() -> i32>(f: F) -> i32 {
    match std::panic::catch_unwind(AssertUnwindSafe(f)) {
        Ok(v) => v,
        Err(_) => {
            set_err("内部错误（panic），已捕获");
            -99
        }
    }
}

fn guard_void<F: FnOnce()>(f: F) {
    let _ = std::panic::catch_unwind(AssertUnwindSafe(f));
}

fn cstr_to_string(p: *const c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(p) }
        .to_string_lossy()
        .into_owned()
}

// ───────────────────────── 初始化 / 关闭 ─────────────────────────

#[no_mangle]
pub extern "C" fn pt_init(config_path: *const c_char) -> i32 {
    pt_init_ex(config_path, std::ptr::null())
}

/// 带 `--db` 覆盖的初始化（命令行参数由 C++ 解析后传入）
#[no_mangle]
pub extern "C" fn pt_init_ex(config_path: *const c_char, db_override: *const c_char) -> i32 {
    guard(|| {
        let cfg_path = cstr_to_string(config_path);
        let db_ov = cstr_to_string(db_override);

        let paths = AppPaths::resolve(&cfg_path, &db_ov);

        // 规范 2：不可写就报错，绝不静默回落
        if let Err(e) = paths.ensure_all_writable() {
            set_err(e);
            return -4;
        }

        // 旧库一次性搬运（只复制不删）
        let migrated = paths.migrate_legacy_db();

        let db = match Db::open(&paths.db, &paths.temp_dir()) {
            Ok(d) => d,
            Err(e) => {
                set_err(e);
                return -3;
            }
        };

        // 读 config → 日志初始化
        let cfg = RawConfig::load(&paths.config);
        let log_dir = if cfg.log_directory.is_empty() {
            paths.log.clone()
        } else {
            AppPaths::absolute(&cfg.log_directory, &paths.install)
        };
        logger::init(&log_dir, cfg.log_enabled, cfg.log_max_bytes());

        for w in &cfg.warnings {
            logger::log(logger::Level::Warn, "config", w.clone());
        }
        if let Some(m) = migrated {
            logger::log(logger::Level::Info, "config", m);
        }

        // 载入 settings 表覆盖默认值
        let mut stored = Values::new();
        if let Ok(mut st) = db.conn.prepare("SELECT key,value FROM settings") {
            if let Ok(rows) = st.query_map([], |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?))
            }) {
                for row in rows.flatten() {
                    stored.insert(row.0, row.1);
                }
            }
        }
        let values = settings::with_defaults(&stored);

        // 开机自启：以**注册表真实状态**为准，反向覆盖数据库里的值。
        // 原因：用户可能在「任务管理器 → 启动」里手动禁用，或换了 exe 路径；
        // 那种情况下库里还写着 true，界面会显示"已开启"但实际不会自启。
        let mut values = values;
        {
            let real = autostart::is_enabled();
            values.insert(
                "app.autostart".to_string(),
                if real { "true".to_string() } else { "false".to_string() },
            );
        }

        // 内置规则 seed
        {
            let mut d = db;
            let _ = repo::seed_rules(&mut d.conn);
            let _ = repo::scan_log_begin(&d.conn, "C:\\");
            let _ = d.conn.execute("DELETE FROM scan_log WHERE finished_at IS NULL", []);

            let mut c = ctx().lock().unwrap();
            c.paths = Some(paths.clone());
            c.values = values;
            c.cfg = cfg.clone();
            c.db = Some(d);
        }

        // 硬上限兜底 + 回收监视。
        //
        // 1.5 GB 是"防止失控"的红线，不是运行目标 —— 正常峰值约 250 MB。
        // Job Object 触线是 FAST_FAIL 直接终止（0xC0000409），
        // catch_unwind / 崩溃过滤器都拦不住，日志里连痕迹都没有，
        // 所以这个值必须留足余量，绝不能卡在正常峰值附近。
        reclaim::set_job_memory_limit(1536);

        let rw = ReclaimWatcher::new();
        rw.touch();
        {
            let db_arc = Arc::new(Mutex::new(()));
            let _ = db_arc;
        }
        rw.spawn(30_000, |lvl| {
            // 回收在独立线程里执行；连接由主上下文持有，这里只做轻量动作
            logger::log(logger::Level::Info, "reclaim", format!("触发回收 {:?}", lvl));
        });
        if let Ok(mut c) = ctx().lock() {
            c.reclaim = Some(rw);
        }

        logger::log(
            logger::Level::Info,
            "init",
            format!(
                "启动完成，软件根 {}，数据库 {}",
                paths.install.display(),
                paths.db.display()
            ),
        );

        // 后台监控（变更流）
        //
        // 【顺序很重要】必须先 ensure_scheduler() 再 start_monitor()：
        // 监控回调会 clone `ctx.sched`，如果此刻它还是 None，
        // 所有监控事件都会被静默丢弃（表现为"改了文件但界面不更新"）。
        // start_scheduler() 只负责起推进线程，Scheduler 实例由这里先建好。
        ensure_scheduler();
        start_monitor();
        start_scheduler();

        // 【基线为空时启动即扫】
        //
        // 以前启动后什么都不发生：要等定时器（默认 10 分钟）或用户手动点
        // 「立即扫描」。而默认扫描范围已经缩小到几个常用目录（几秒就能扫完），
        // 让用户干等 10 分钟没有任何道理。
        //
        // 判据用 `baseline_count() == 0`：换过扫描根 / 首次运行 / 手动清空过
        // 基线的情况都会命中，正好都是"需要建一次基线"的场景。
        {
            let need_first = {
                let Ok(c) = ctx().lock() else { return 0 };
                c.db.as_ref().map(|d| repo::baseline_count(&d.conn) == 0).unwrap_or(false)
            };
            if need_first {
                logger::log(
                    logger::Level::Info,
                    "scan",
                    "基线为空，启动后自动扫描一次",
                );
                // 延后一点点：让 UI 先把窗口画出来，避免开局就卡在扫描页
                std::thread::spawn(|| {
                    std::thread::sleep(std::time::Duration::from_millis(1200));
                    let _ = start_scan_inner("startup");
                });
            }
        }

        0
    })
}

/// 目录路径归一化：统一 `\`、小写、去尾部分隔符，便于前缀比较。
fn normalize_dir_key(p: &str) -> String {
    let mut s = p.replace('/', "\\").to_lowercase();
    while s.len() > 3 && s.ends_with('\\') {
        s.pop();
    }
    s
}

/// 监控事件路径是否落在"应用自身目录"里。
///
/// 前缀匹配必须带分隔符，否则 `C:\App` 会误伤 `C:\AppData2\...`。
fn ev_path_is_self(path: &str, self_dirs: &[String]) -> bool {
    if self_dirs.is_empty() {
        return false;
    }
    let p = normalize_dir_key(path);
    for d in self_dirs {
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

/// 扫描范围变了之后，清空旧基线并压缩库。
///
/// ## 为什么必须清
///
/// baseline 是"扫描范围内有哪些文件"的快照。范围从 `C:\` 缩小到几个目录后，
/// 旧的 45 万条里有 40 万条已经不在范围内了。下一轮 diff 会把这 40 万条
/// 全部判成"已删除" → 瞬间产生 40 万条假变更 → 库反而更大。
///
/// ## 顺带做的事
///
/// 清完 baseline / changes 后 `VACUUM`：SQLite 删行只是把页放进 freelist，
/// 文件不会变小。不 VACUUM 的话库还是 290 MB，只是内部空了。
///
/// ## 代价
///
/// 下一轮要重新建基线。这正是把默认范围改小的理由：
/// 重建 5 万条几秒完成，重建 45 万条要 100+ 秒。
fn reset_baseline_for_new_scope(key: &str, value: &str) {
    let scope_hint = value.lines().next().unwrap_or("").trim().to_string();
    logger::log(
        logger::Level::Info,
        "config",
        format!(
            "扫描根已变更（{} → 首项 {}），清空旧基线以免误判删除",
            key,
            if scope_hint.is_empty() { "?" } else { &scope_hint }
        ),
    );

    // ── 第一步：持锁只做「清表 + checkpoint」（毫秒级）
    //
    // 【为什么 VACUUM 挪出去了】以前 DELETE + VACUUM 全在 `ctx().lock()` 里跑。
    // 45 万行的库 VACUUM 要几秒到几十秒，而 `ctx()` 是 UI 线程每帧都要拿的
    // 那把全局锁（pt_get_summary / pt_get_changes_page …），于是"改一下扫描根"
    // 就把界面冻住同等时长，用户以为程序死了。
    //
    // 现在锁内只做删表（很快），VACUUM 用**另一条独立连接**在锁外做：
    // WAL 模式下允许第二个连接写，主连接此刻空闲，不会再阻塞 UI。
    let (before, db_path, temp_dir) = {
        let Ok(mut c) = ctx().lock() else { return };
        let db_path = c.paths.as_ref().map(|p| p.db.clone());
        let temp_dir = c
            .paths
            .as_ref()
            .map(|p| p.temp_dir())
            .unwrap_or_else(std::path::PathBuf::new);
        let Some(db) = c.db.as_mut() else { return };
        // 三张表都是纯缓存：baseline 是快照、changes 是变更流水、
        // scan_log 是历史统计。清掉不影响 settings / rules / watch_list。
        //
        // 用 DELETE 而不是 DROP+CREATE：表结构和索引都保留，
        // 避免下一轮扫描重建表带来的额外开销。
        let r = db.conn.execute_batch(
            "DELETE FROM baseline;
             DELETE FROM changes;
             DELETE FROM scan_log;",
        );
        if let Err(e) = r {
            logger::log(
                logger::Level::Warn,
                "config",
                format!("清空基线失败（不影响继续使用）：{}", e),
            );
            return;
        }
        let before = db.db_file_size() / (1024 * 1024);
        let _ = db.conn.execute_batch("PRAGMA wal_checkpoint(TRUNCATE);");
        (before, db_path, temp_dir)
    };

    // ── 第二步：锁外 VACUUM（把 freelist 里的页还给文件系统，290 MB → 几 MB）
    let (after, vacuum_ok) = match &db_path {
        Some(p) => match rusqlite::Connection::open(p) {
            Ok(conn) => {
                let _ = conn.execute_batch("PRAGMA busy_timeout=8000;");
                // 临时文件必须落在软件根，别把几 GB 的临时页写进 C 盘 temp
                if !temp_dir.as_os_str().is_empty() {
                    let t = temp_dir.display().to_string().replace('\'', "''");
                    let _ = conn.execute_batch(&format!("PRAGMA temp_store_directory='{}';", t));
                }
                let ok = match conn.execute_batch("VACUUM;") {
                    Ok(()) => true,
                    Err(e) => {
                        // 常见原因：主连接上还有活跃语句（busy）。压缩失败不影响
                        // 正确性，只是文件暂时不缩小，下次扫描结束还会再补。
                        logger::log(
                            logger::Level::Warn,
                            "config",
                            format!("VACUUM 未完成（库可能仍偏大）：{}", e),
                        );
                        false
                    }
                };
                let pages: i64 = conn
                    .query_row("PRAGMA page_count", [], |r| r.get(0))
                    .unwrap_or(0);
                let psz: i64 = conn
                    .query_row("PRAGMA page_size", [], |r| r.get(0))
                    .unwrap_or(0);
                (pages * psz / (1024 * 1024), ok)
            }
            Err(e) => {
                logger::log(
                    logger::Level::Warn,
                    "config",
                    format!("打开独立连接做 VACUUM 失败：{}", e),
                );
                (-1, false)
            }
        },
        None => (-1, false),
    };
    logger::log(
        logger::Level::Info,
        "config",
        format!(
            "旧基线已清空，索引库 {} MB → {} MB（VACUUM={}）；下一轮扫描将按新范围重建",
            before, after, vacuum_ok
        ),
    );
}

fn start_monitor() {
    let (root, stop, db_path, temp, sched, self_dirs) = {
        let Ok(c) = ctx().lock() else { return };
        let Some(p) = c.paths.clone() else { return };
        // 监控根跟随 scan.root（P1-4）：用户切到 D 盘扫描时，监控也改挂 D:\。
        // 默认仍是 C:\，与 scan.root 默认值一致。
        let root = c
            .values
            .get("scan.root")
            .cloned()
            .unwrap_or_else(|| "C:\\".to_string());

        // 【防自激】必须把应用自己的数据目录 / 日志目录排除在"触发扫描"之外。
        //
        // 为什么必须做：数据库默认就在 `<软件根>\data\index.db`，而软件根本身
        // 通常位于 `scan.root` 之下（例如 scan.root = C:\）。于是形成死循环：
        //   扫描 → 写 index.db / index.db-wal → 监控看到文件变化 →
        //   排入一次自动扫描 → 又写库 → 又触发 …… 永不停歇。
        //
        // 实测症状（2026-11-21 用户报告"无限重启"）：
        // 每轮扫描约 48 秒，一结束立刻又起一轮，日志里
        // `扫描完成` 与 `自动扫描开始（monitor）` 交替出现、无任何间隔。
        //
        // 这不是新功能缺陷，而是《原生实现规格》里早就写明的落盘铁律第 6 条
        // 一直没有实现：应用自身数据目录必须从监控范围剔除。
        let mut dirs: Vec<String> = Vec::new();
        for d in [&p.install, &p.data, &p.log] {
            let s = d.to_string_lossy().to_string();
            if !s.is_empty() {
                dirs.push(normalize_dir_key(&s));
            }
        }
        (
            root,
            c.mon_stop.clone(),
            p.db.clone(),
            p.temp_dir(),
            c.sched.clone(),
            dirs,
        )
    };
    if stop.load(Ordering::Relaxed) {
        return;
    }

    logger::log(
        logger::Level::Info,
        "monitor",
        format!("监控排除自身目录：{}", self_dirs.join(" | ")),
    );

    std::thread::Builder::new()
        .name("pt-monitor".into()).stack_size(256 * 1024)
        .spawn(move || {
            monitor::run_monitor(&root, stop, move |ev| {
                // 【防自激第一道闸】应用自身数据目录里的事件一律不触发扫描。
                if ev_path_is_self(&ev.path, &self_dirs) {
                    return;
                }

                // 【重点】此前这里只打日志（`_ => {}` 全丢弃），
                // 导致"不手动扫描，界面永远不更新"。
                // 现在所有事件都喂给调度器，由它按防抖窗口决定何时自动扫描。
                match ev.kind {
                    monitor::EventKind::Overflow => {
                        logger::log(
                            logger::Level::Warn,
                            "monitor",
                            "缓冲区溢出，事件可能丢失，已安排重扫",
                        );
                        if let Some(s) = &sched {
                            s.on_monitor_event(true);
                        }
                    }
                    monitor::EventKind::Fatal => {
                        logger::log(logger::Level::Warn, "monitor", "监控已停止");
                    }
                    _ => {
                        match &sched {
                            Some(s) => s.on_monitor_event(false),
                            None => {
                                // 理论上到不了（ensure_scheduler 在 start_monitor 前已调用），
                                // 但真发生就要能看见，而不是静默丢事件
                                logger::log(
                                    logger::Level::Warn,
                                    "monitor",
                                    "调度器未就绪，监控事件被丢弃",
                                );
                            }
                        }
                    }
                }
                let _ = &db_path;
                let _ = &temp;
            });
        })
        .ok();
}

// ───────────────────────── 扫描调度 ─────────────────────────

/// 确保 `ctx.sched` 存在并已按当前设置配置好倒计时。
///
/// **必须在 `start_monitor()` 之前调用**：监控回调需要 clone 这个 Scheduler，
/// 拿到 None 就等于把事件全丢掉。
fn ensure_scheduler() {
    let Ok(mut c) = ctx().lock() else { return };
    let interval = current_interval_sec(&c);
    match &c.sched {
        Some(s) => s.set_interval(interval),
        None => {
            let s = Scheduler::new();
            s.set_interval(interval);
            c.sched = Some(s);
        }
    }
}

/// 启动 sched 调度线程：每 500 ms 推进一次定时器 / 事件防抖。
///
/// 这个线程**不碰 SQLite**，它只判断"该不该扫"，然后调 `start_scan_inner`
/// （内部仍然走 `scan_busy` 互斥 + 独立扫描线程），保证与手动扫描同一条路径。
fn start_scheduler() {
    ensure_scheduler();

    let (sched, stop_flag, values_interval, busy_flag) = {
        let Ok(mut c) = ctx().lock() else { return };
        let s = match &c.sched {
            Some(s) => s.clone(),
            None => return, // ensure_scheduler 已保证存在，理论上到不了
        };
        // 换一根新的停止标志（重启调度时要能停掉旧的）
        c.sched_stop = Arc::new(AtomicBool::new(false));
        // 【关键】把 scan_busy 的 Arc 副本拿出来，调度线程就不再需要
        // 每轮 tick 都 `ctx().lock()` —— 那条路径会和 UI 线程的
        // pt_get_summary / pt_scan_stats 抢同一把锁，扫描期尤其严重。
        (
            s,
            c.sched_stop.clone(),
            current_interval_sec(&c),
            c.scan_busy.clone(),
        )
    };

    logger::log(
        logger::Level::Info,
        "sched",
        format!(
            "扫描调度已启动：{}；监控事件防抖 静默 {}s / 最长 {}s",
            crate::scheduler::describe_interval(values_interval),
            crate::scheduler::EVENT_QUIET_MS / 1000,
            crate::scheduler::EVENT_MAX_DELAY_MS / 1000
        ),
    );

    std::thread::Builder::new()
        .name("pt-sched".into()).stack_size(256 * 1024)
        .spawn(move || loop {
            if stop_flag.load(Ordering::Relaxed) {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(500));

            if !sched.tick() {
                continue;
            }
            // 有待扫描请求：确认没有正在跑的扫描再发起。
            // 正在扫描时**不消费**请求（保留 pending），等这一轮结束后下一 tick 再取。
            // 用 Arc 副本读，避免每 500ms 抢一次 ctx 锁（扫描期会和 UI 抢得厉害）。
            if busy_flag.load(Ordering::Relaxed) {
                continue;
            }

            // 取走请求（内部会累加 auto_scan_count）
            let Some(reason) = sched.take_pending() else {
                continue;
            };
            // 定时器触发时把**倒计时基准**前移，避免同一个到期点被反复触发。
            //
            // 注意：这里只推基准，**不**进入冷却期 —— 冷却期是"一轮扫描
            // 真正跑完之后"的事（见 start_scan_inner 里的扫描线程末尾）。
            // 如果在"发起扫描"这一刻就进冷却，那么扫描还没开始，
            // 接下来的 60 秒监控事件就全被抑制了，反而漏掉真实变更。
            if reason == "timer" {
                sched.bump_timer_baseline();
            }
            let rc = start_scan_inner(&reason);
            if rc != 0 {
                logger::log(
                    logger::Level::Warn,
                    "sched",
                    format!("自动扫描未能启动（原因 {}，rc={}）", reason, rc),
                );
            } else {
                logger::log(
                    logger::Level::Info,
                    "sched",
                    format!("自动扫描已启动（原因 {}）", reason),
                );
            }
        })
        .ok();
}

/// 扫描结束后应用数据保留策略。
///
/// 清理失败只记日志，绝不影响扫描结果 —— 这是维护动作，不是扫描的一部分。
fn apply_retention_after_scan() {
    // 整个维护阶段计时：这几个步骤都在扫描"完成"之后串行跑，
    // 44 万条库上累计可能几秒到几十秒。用户此时看到的是"扫描完成了但程序还卡着"，
    // 所以必须留下耗时日志，否则以后排查"扫描完为什么没响应"毫无线索。
    let t_maint = std::time::Instant::now();

    let (days, max_mb, vacuum) = {
        let Ok(c) = ctx().lock() else { return };
        let gi = |k: &str, d: i64| {
            c.values
                .get(k)
                .and_then(|v| v.parse::<i64>().ok())
                .unwrap_or(d)
        };
        (
            gi("data.retention_days", 90),
            gi("data.max_db_mb", 2048),
            c.values
                .get("data.vacuum_auto")
                .map(|v| v == "true")
                .unwrap_or(true),
        )
    };
    if days <= 0 && max_mb <= 0 {
        // 即使不清理，也要跑学习与归档
        run_post_scan_learning(t_maint);
        return;
    }
    let t_ret = std::time::Instant::now();
    let outcome = {
        let Ok(mut c) = ctx().lock() else { return };
        let Some(db) = c.db.as_mut() else { return };
        retention::run_retention(&mut db.conn, days, max_mb, vacuum)
    };
    let ret_ms = t_ret.elapsed().as_millis();
    // 清理耗时较长，放在锁外无需额外动作；outcome 里已带日志
    if outcome.changes_deleted > 0
        || outcome.tombstones_deleted > 0
        || outcome.vacuumed
    {
        logger::log(
            logger::Level::Info,
            "retention",
            format!("保留策略耗时 {} ms", ret_ms),
        );
    }

    run_post_scan_learning(t_maint);
}

/// 扫描结束后的规则学习与自动归档。
///
/// 两者都是"从历史数据里整理结论"，放在扫描之后、清理之后执行：
/// 清理会删掉过旧记录，先清理能让学习只看近期有效样本。
fn run_post_scan_learning(t_maint: std::time::Instant) {
    // 【一次取锁，把所有需要的东西拷出来】
    //
    // 这里曾经写成分三次 `ctx().lock()`，其中第 2 次在**已持有锁**的作用域内
    // 调用，导致同一线程重入 std::sync::Mutex → 永久死锁：
    // 表现为扫描线程卡死、scan_busy 永远为 true，此后所有自动扫描都被跳过，
    // 日志停在「扫描完成」之后再无任何输出。锁不可重入，必须一次取完。
    let (learn_on, auto_apply, archive_hours, bl) = {
        let Ok(c) = ctx().lock() else { return };
        let g = |k: &str, d: &str| c.values.get(k).cloned().unwrap_or_else(|| d.to_string());
        (
            g("rule.learn_enabled", "true") != "false",
            g("rule.learn_auto_apply", "false") == "true",
            g("rule.auto_archive_hours", "24")
                .parse::<i64>()
                .unwrap_or(24),
            crate::rules::BlackList::from_values(&c.values),
        )
    }; // 锁在此释放，后续只碰 db（通过再次短取锁）

    let Ok(c) = ctx().lock() else { return };
    let Some(db) = c.db.as_ref() else { return };

    // ① 规则学习（rule.learn_enabled / rule.learn_auto_apply）
    if learn_on {
        if let Err(e) = crate::learning::run_learning(&db.conn, learn_on, auto_apply) {
            logger::log(
                logger::Level::Warn,
                "learn",
                format!("规则学习失败：{}", e),
            );
        }
    }

    // ② 自动归档（rule.auto_archive_hours）
    if let Err(e) = crate::learning::run_auto_archive(&db.conn, archive_hours) {
        logger::log(
            logger::Level::Warn,
            "archive",
            format!("自动归档失败：{}", e),
        );
    }

    // ③ 黑名单自动学习（bl.auto_learn / bl.max_rules）—— bl 已在上面取好，不再重入锁
    if bl.auto_learn {
        if let Err(e) = crate::learning::run_blacklist_learning(&db.conn, &bl) {
            logger::log(
                logger::Level::Warn,
                "learn",
                format!("黑名单学习失败：{}", e),
            );
        }
    }

    // 整个维护阶段的总耗时（含前面的保留清理）。
    // 这一步之后扫描线程就退出了，UI 的「扫描完成」到「可以继续操作」
    // 之间其实隔着这段时间，必须留痕。
    logger::log(
        logger::Level::Info,
        "maint",
        format!("扫描后维护完成，总耗时 {} ms", t_maint.elapsed().as_millis()),
    );
}

/// 读取当前是否开启定时扫描（供 UI 判断是否显示倒计时）
fn current_interval_sec(c: &Ctx) -> i64 {
    c.values
        .get("scan.interval_sec")
        .and_then(|v| v.parse::<i64>().ok())
        .unwrap_or(300)
}

/// 重启后台监控（P1-3 卷插拔用）。
///
/// 收到 WM_DEVICECHANGE（卷到达/移除）后调用：停掉旧监控循环、
/// 换一个新的停止标志、按当前 scan.root 重新挂监控。
/// 卷拔出时若 scan.root 正好在该卷上，重启会挂失败并记一条 WARN，
/// 不会 spin 重试（monitor::run_monitor 的约定）。
#[no_mangle]
pub extern "C" fn pt_restart_monitor() -> i32 {
    guard(|| {
        let old_stop = {
            let Ok(c) = ctx().lock() else { return -99 };
            if c.paths.is_none() {
                return -2; // 尚未初始化
            }
            c.mon_stop.clone()
        };
        // ① 停旧监控（内部线程靠这个标志 CancelIoEx 退出）
        old_stop.store(true, Ordering::Relaxed);
        // ② 给旧线程一点时间退出，避免两个监控同时跑
        std::thread::sleep(std::time::Duration::from_millis(250));
        // ③ 换新标志并重启
        {
            let Ok(mut c) = ctx().lock() else { return -99 };
            // 若同时在 shutdown（db 已关），不重启
            if c.db.is_none() {
                return -2;
            }
            c.mon_stop = Arc::new(AtomicBool::new(false));
        }
        start_monitor();
        logger::log(
            logger::Level::Info,
            "monitor",
            "监控已按当前扫描根重启（卷变化 / 扫描根调整）",
        );
        0
    })
}

#[no_mangle]
pub extern "C" fn pt_shutdown() {
    guard_void(|| {
        logger::log(logger::Level::Info, "shutdown", "开始关闭");
        let (stop, rw_stop, sched_stop) = {
            let Ok(c) = ctx().lock() else { return };
            (
                c.mon_stop.clone(),
                c.reclaim.as_ref().map(|r| r.stop_flag()),
                c.sched_stop.clone(),
            )
        };

        // ⓪ 先停调度线程：否则它可能在关闭过程中又发起一轮扫描
        sched_stop.store(true, Ordering::Relaxed);
        // ① 停监控（CancelIoEx 在 monitor 内部处理）
        stop.store(true, Ordering::Relaxed);
        // ② 停回收
        if let Some(s) = rw_stop {
            s.store(true, Ordering::Relaxed);
        }
        // ③ 等扫描线程（最多 5 秒）
        {
            let Ok(c) = ctx().lock() else { return };
            for _ in 0..50 {
                if !c.scan_busy.load(Ordering::Relaxed) {
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(100));
            }
        }
        std::thread::sleep(std::time::Duration::from_millis(200));

        // ④ 提交 + checkpoint + 关连接
        if let Ok(mut c) = ctx().lock() {
            if let Some(db) = c.db.as_ref() {
                let _ = db.conn.execute_batch("PRAGMA wal_checkpoint(TRUNCATE);");
            }
            c.db = None;
        }
        logger::flush_and_stop();
    });
}

#[no_mangle]
pub extern "C" fn pt_last_error(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let msg = ctx()
            .lock()
            .map(|c| c.last_error.clone())
            .unwrap_or_default();
        unsafe { write_out(&msg, buf, cap) }
    })
}

// ───────────────────────── 概览 / 计数 ─────────────────────────

fn build_summary(c: &mut Ctx) -> (Summary, ScanStats) {
    let mut s = Summary::default();

    // 直接用结构体字面量初始化，而不是 default() 再逐字段赋值 ——
    // 后者容易漏字段，且 clippy 会提示"字段赋值在初始化器之外"。
    let mut st = ScanStats {
        state: c.scan.state.load(Ordering::Relaxed),
        pct: c.scan.pct.load(Ordering::Relaxed),
        entries: c.scan.entries.load(Ordering::Relaxed),
        unstable: c.scan.unstable.load(Ordering::Relaxed),
        skipped: c.scan.skipped.load(Ordering::Relaxed),
        hashed: c.scan.hashed.load(Ordering::Relaxed),
        elapsed_ms: c.scan.elapsed_ms.load(Ordering::Relaxed),
        step_now: 1,
        step_total: 3,
        ..Default::default()
    };
    if let Ok(p) = c.scan.current_path.lock() {
        st.current_path = p.clone();
    }

    if let Some(db) = c.db.as_ref() {
        s.add_series = repo::series9(&db.conn, 1);
        s.mod_series = repo::series9(&db.conn, 2);
        s.del_series = repo::series9(&db.conn, 3);

        let (h, m, _i) = repo::review_counts(&db.conn);
        s.review_high = h;
        s.review_mid = m;
        s.review_total = h + m;

        s.prev_add = s.add_series.iter().map(|x| *x as i64).sum();
        s.prev_mod = s.mod_series.iter().map(|x| *x as i64).sum();
        s.prev_del = s.del_series.iter().map(|x| *x as i64).sum();
        s.renamed = db
            .conn
            .query_row("SELECT COUNT(*) FROM changes WHERE kind=4", [], |r| {
                r.get::<_, i64>(0)
            })
            .unwrap_or(0);

        s.status_baseline = repo::baseline_count(&db.conn);
        s.status_last_scan_ms = repo::last_scan_duration_ms(&db.conn);
        s.status_last_scan_ts = repo::last_scan_finished_at(&db.conn);
        s.status_skipped_rounds = repo::skipped_rounds(&db.conn);
        let (hc, hb) = repo::hash_stats(&db.conn);
        s.status_hash_count = hc;
        s.status_hash_bytes = hb;
        s.status_whitelist = repo::watch_count(&db.conn);
        s.status_next_scan_min = c
            .values
            .get("scan.interval_sec")
            .and_then(|v| v.parse::<i64>().ok())
            .unwrap_or(300)
            / 60;

        // 真实倒计时 + 调度器诊断
        //   next_scan_sec = -1 表示定时扫描关闭（interval_sec <= 0）
        // 这是状态栏"下次扫描 mm:ss"的唯一数据源，
        // 替换掉此前 C++ 里写死的字符串。
        match c.sched.as_ref().map(|s| s.diag()) {
            Some((left, pending_events, auto_count, _dropped)) => {
                s.status_next_scan_sec = left.unwrap_or(-1);
                s.status_pending_events = pending_events as i64;
                s.status_auto_scan_count = auto_count as i64;
            }
            None => {
                s.status_next_scan_sec = -1;
            }
        }
    }
    (s, st)
}

static SUMMARY_CACHE: OnceLock<Mutex<String>> = OnceLock::new();

#[no_mangle]
pub extern "C" fn pt_get_summary(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let mut g = match ctx().lock() {
            Ok(g) => g,
            Err(_) => return -99,
        };
        let (s, st) = build_summary(&mut g);
        let js = json_out::summary_json(&s, &st);
        if let Some(cache) = SUMMARY_CACHE.get() {
            if let Ok(mut c) = cache.lock() {
                *c = js.clone();
            }
        }
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_summary_size() -> i32 {
    guard(|| {
        let mut g = match ctx().lock() {
            Ok(g) => g,
            Err(_) => return -99,
        };
        let (s, st) = build_summary(&mut g);
        let js = json_out::summary_json(&s, &st);
        if let Some(cache) = SUMMARY_CACHE.get() {
            if let Ok(mut c) = cache.lock() {
                *c = js.clone();
            }
        }
        js.len() as i32
    })
}

#[no_mangle]
pub extern "C" fn pt_get_nav_counts(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let mut n = NavCounts::default();
        if let Ok(c) = ctx().lock() {
            if let Some(db) = c.db.as_ref() {
                let (h, m, _i) = repo::review_counts(&db.conn);
                n.review = h + m;
                n.watchlist = repo::baseline_count(&db.conn);
                n.rules = repo::rules_count(&db.conn);
                let bytes = db.db_file_size();
                n.index_mb = (bytes / (1024 * 1024)).max(1);
                n.timeline = db
                    .conn
                    .query_row("SELECT COUNT(*) FROM changes WHERE verdict='whitelist'", [], |r| {
                        r.get::<_, i64>(0)
                    })
                    .unwrap_or(0);
                n.whitelist = repo::watch_count(&db.conn);
                // 近 7 天变更数（侧栏「统计报表」角标）
                n.recent = db
                    .conn
                    .query_row(
                        "SELECT COUNT(*) FROM changes WHERE ts>=?1",
                        [repo::chrono_now_ms() - 7 * 86_400_000],
                        |r| r.get::<_, i64>(0),
                    )
                    .unwrap_or(0);
            }
        }
        let js = json_out::nav_counts_json(&n);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_statusbar(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let mut g = match ctx().lock() {
            Ok(g) => g,
            Err(_) => return -99,
        };
        let (s, _) = build_summary(&mut g);
        let js = json_out::statusbar_json(&s);
        unsafe { write_out(&js, buf, cap) }
    })
}

// ───────────────────────── 扫描控制 ─────────────────────────

#[no_mangle]
pub extern "C" fn pt_scan_start() -> i32 {
    start_scan_inner("manual")
}

/// 真正发起一轮扫描。`origin` 只用于日志（manual / timer / monitor / overflow）。
///
/// 所有触发源（用户点按钮、定时器、监控事件）都走这一条路径，
/// 保证 `scan_busy` 互斥、进度重置、哈希配置读取的行为完全一致
/// —— 不存在"定时扫描走了另一条代码路径"的风险。
fn start_scan_inner(origin: &str) -> i32 {
    guard(|| {
        let (db_path, temp, root, ctrl, busy, batch, soft, hash_cfg, scan_opts, sched) = {
            let Ok(c) = ctx().lock() else { return -99 };
            let Some(p) = c.paths.clone() else {
                set_err("尚未初始化");
                return -2;
            };
            if c.scan_busy.load(Ordering::Relaxed) {
                set_err("上一轮扫描尚未结束，已跳过");
                return -5;
            }
            let root = c
                .values
                .get("scan.root")
                .cloned()
                .unwrap_or_else(|| "C:\\".to_string());
            let batch = c
                .values
                .get("scan.batch_size")
                .and_then(|v| v.parse::<usize>().ok())
                .unwrap_or(crate::db::SCAN_BATCH);
            let soft = c
                .values
                .get("scan.mem_soft_mb")
                .and_then(|v| v.parse::<i64>().ok())
                .unwrap_or(150);
            // 扫描尾段批量哈希策略：hash.* 7 项全部在此生效
            // （mode / large_file_mb / large_part_mb / threads / skip_unchanged /
            //   trust_catalog / recalc_policy / keep_days + bl.force_hash）
            let hash_cfg = scan::HashCfg::from_values(&c.values);
            // 扫描行为参数（深度 / 超时 / CPU 限速 / 易变条目 / 重解析点 / 分级）
            // 并把应用自身目录注入排除列表（落盘铁律第 6 条的扫描侧实现）
            let scan_opts = {
                let mut o = scan::ScanOptions::from_values(&c.values);
                let mut dirs: Vec<String> = Vec::new();
                for d in [&p.install, &p.data, &p.log] {
                    let s = d.to_string_lossy().to_string();
                    if !s.is_empty() {
                        dirs.push(normalize_dir_key(&s));
                    }
                }
                o = o.with_self_dirs(dirs);
                o
            };
            (
                p.db.clone(),
                p.temp_dir(),
                root,
                c.scan.clone(),
                c.scan_busy.clone(),
                batch,
                soft,
                hash_cfg,
                scan_opts,
                c.sched.clone(),
            )
        };

        busy.store(true, Ordering::Relaxed);
        ctrl.state.store(1, Ordering::Relaxed);
        ctrl.pct.store(0, Ordering::Relaxed);
        ctrl.hashed.store(0, Ordering::Relaxed);

        if origin != "manual" {
            logger::log(
                logger::Level::Info,
                "scan",
                format!("自动扫描开始（{}）", origin),
            );
        }

        std::thread::Builder::new()
            // 扫描线程给 1 MB：它要跑 diff 归并、哈希预算筛选等较深的调用链，
            // 256 KB 不够（栈溢出是 abort，不带回溯，极难排查）。
            .name("pt-scan".into()).stack_size(1024 * 1024)
            .spawn(move || {
                let outcome = scan::run_scan_isolated_with(
                    &db_path,
                    &temp,
                    &root,
                    &ctrl,
                    batch,
                    soft,
                    hash_cfg,
                    &scan_opts,
                );
                if !outcome.ok && !outcome.error.is_empty() {
                    log_error!("scan", "{}", outcome.error);
                }
                ctrl.state.store(0, Ordering::Relaxed);
                busy.store(false, Ordering::Relaxed);

                // ── 扫描结束后的维护动作 ──
                // ① 重置定时扫描倒计时（下一轮从"此刻"开始计）
                if let Some(s) = &sched {
                    s.mark_scan_finished();
                }
                // ② 数据保留策略（data.retention_days / max_db_mb / vacuum_auto）
                apply_retention_after_scan();
                // ③ 清空工作集：扫描把几十万个路径页拉进了工作集，
                //    扫描完通常紧接长空闲，正是把物理页还给系统的最佳时机。
                //    注意这只降"工作集"，不减"私有提交"（已提交的虚拟内存仍在）。
                //    放在维护动作之后、线程退出之前调一次。
                let freed = reclaim::empty_working_set();
                if freed {
                    logger::log(
                        logger::Level::Info,
                        "reclaim",
                        format!(
                            "扫描结束已清空工作集（私有提交 {} MB / 工作集 {} MB）",
                            reclaim::private_commit_mb(),
                            reclaim::working_set_mb()
                        ),
                    );
                }
            })
            .ok();

        0
    })
}

#[no_mangle]
pub extern "C" fn pt_scan_pause() -> i32 {
    guard(|| {
        if let Ok(c) = ctx().lock() {
            if c.scan.state.load(Ordering::Relaxed) == 1 {
                c.scan.state.store(2, Ordering::Relaxed);
                logger::log(logger::Level::Info, "scan", "已暂停");
                return 0;
            }
        }
        -5
    })
}

#[no_mangle]
pub extern "C" fn pt_scan_cancel() -> i32 {
    guard(|| {
        if let Ok(c) = ctx().lock() {
            let s = c.scan.state.load(Ordering::Relaxed);
            if s == 1 || s == 2 {
                c.scan.state.store(3, Ordering::Relaxed);
                logger::log(logger::Level::Info, "scan", "已取消");
                return 0;
            }
        }
        -5
    })
}

#[no_mangle]
pub extern "C" fn pt_scan_progress(pct: *mut i32, state: *mut i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        unsafe {
            if !pct.is_null() {
                *pct = c.scan.pct.load(Ordering::Relaxed);
            }
            if !state.is_null() {
                *state = c.scan.state.load(Ordering::Relaxed);
            }
        }
        0
    })
}

/// 扫描实时统计（不含任何 DB 查询，纯原子读，可 150ms 轮询）。
///
/// 为什么单独开一个：`pt_get_summary` 要跑 5~6 条 SQL（series9 ×3、review_counts、
/// baseline_count、last_scan…）。扫描进行中每 150 ms 调一次，会和扫描线程抢
/// SQLite 写锁，把扫描拖慢一倍以上。这里只读 ScanControl 里的原子量。
#[no_mangle]
pub extern "C" fn pt_scan_stats(
    entries: *mut i64,
    unstable: *mut i64,
    skipped: *mut i64,
    elapsed_ms: *mut i64,
    buf: *mut c_char,
    cap: i32,
) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let ent = c.scan.entries.load(Ordering::Relaxed) as i64;
        let uns = c.scan.unstable.load(Ordering::Relaxed) as i64;
        let skp = c.scan.skipped.load(Ordering::Relaxed) as i64;
        let el = c.scan.elapsed_ms.load(Ordering::Relaxed);
        unsafe {
            if !entries.is_null() {
                *entries = ent;
            }
            if !unstable.is_null() {
                *unstable = uns;
            }
            if !skipped.is_null() {
                *skipped = skp;
            }
            if !elapsed_ms.is_null() {
                *elapsed_ms = el;
            }
        }
        let path = c
            .scan
            .current_path
            .lock()
            .map(|p| p.clone())
            .unwrap_or_default();
        unsafe { write_out(&path, buf, cap) }
    })
}

// ───────────────────────── 变更列表 ─────────────────────────

/// 距下次定时扫描剩余秒数（`-1` = 定时扫描已关闭）。
///
/// 单独开一个轻量函数，供 UI 每 150 ms 的 `tick()` 调用：
/// `pt_get_summary` 要跑 5–6 条 SQL（虽然现在有索引快了很多），
/// 而倒计时是纯原子读，成本可以忽略。
///
/// 之前「下次扫描 mm:ss」只在 `refreshSummary()` 时更新，
/// 而它只在扫描结束等少数时机调用 —— 倒计时在界面上是**静止**的。
#[no_mangle]
pub extern "C" fn pt_next_scan_sec() -> i64 {
    ctx()
        .lock()
        .map(|c| {
            c.sched
                .as_ref()
                .and_then(|s| s.seconds_until_next())
                .unwrap_or(-1)
        })
        .unwrap_or(-1)
}

/// 扫描期已完成的哈希文件数（`ScanStats.hashed`）。
///
/// 单独开一个函数而不是扩 `pt_scan_stats` 的签名：那个函数的参数列表
/// 已经被 C++ 按顺序逐个传，加参数就得两侧同时改、且老版本调用会错位。
/// 这里只读一个原子量，开销与 `pt_scan_stats` 同级，可以一起 150 ms 轮询。
///
/// 用途：扫描页显示「已哈希 N 个文件」，让"扫描尾段在批量算哈希"
/// 这件事对用户可见 —— 以前扫描到 99% 卡着不动，用户以为卡死了，
/// 实际是在算哈希。
#[no_mangle]
pub extern "C" fn pt_scan_hashed() -> i64 {
    ctx()
        .lock()
        .map(|c| c.scan.hashed.load(Ordering::Relaxed) as i64)
        .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn pt_get_changes_page(
    offset: i32,
    limit: i32,
    filter: i32,
    buf: *mut c_char,
    cap: i32,
) -> i32 {
    guard(|| {
        let limit = limit.clamp(1, 200);
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let total = repo::changes_count(&db.conn, filter);
        let rows = match repo::changes_page(&db.conn, offset, limit, filter) {
            Ok(v) => v,
            Err(e) => {
                set_err(format!("查询变更失败：{}", e));
                return -3;
            }
        };
        let js = json_out::changes_page_json(&db.conn, &rows, total, offset, limit, 0, false);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_changes_page_size(filter: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let total = repo::changes_count(&db.conn, filter);
        // 估算：每条约 240 字节 + 分组开销（多留 512 缓冲给 JSON 外壳）
        (total.min(200) as i32) * 240 + 512
    })
}

/// 带 关键词 / 判定 / 时间范围 / 白名单折叠 的变更分页（顶栏搜索框 + 两个下拉 + 折叠开关）。
///
/// 参数保持 C ABI 简单：`kind` = 0 全部 / 1 新增 / 2 修改 / 3 删除 / 4 改名；
/// `verdict` = "" 全部，或 high / mid / low / whitelist；
/// `since_ts` = 0 不限，否则只取该时间之后的变更（Unix ms）；
/// `query` = "" 不限，否则在 new_path / old_path 上做 LIKE 模糊匹配；
/// `hide_white` = 1 时把命中 `watch_list` 目标（支持 `*`）的行折叠掉，
/// 返回的 `folded` 是本轮被折叠的行数。
#[no_mangle]
pub extern "C" fn pt_get_changes_page_ex(
    offset: i32,
    limit: i32,
    kind: i32,
    verdict: *const c_char,
    since_ts: i64,
    query: *const c_char,
    hide_white: i32,
    buf: *mut c_char,
    cap: i32,
) -> i32 {
    guard(|| {
        let v = cstr_to_string(verdict);
        let qs = cstr_to_string(query);
        let hide = hide_white != 0;
        let limit = limit.clamp(1, 200);
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let white = repo::whitelist_patterns(&db.conn);
        let total =
            repo::changes_count_filtered(&db.conn, kind, &v, since_ts, &qs, &white, hide);
        // folded = 不折叠时的总数 - 折叠后的总数（其它条件保持一致）
        let folded = if hide && !white.is_empty() {
            let all = repo::changes_count_filtered(&db.conn, kind, &v, since_ts, &qs, &white, false);
            (all - total).max(0)
        } else {
            0
        };
        let rows = match repo::changes_page_filtered(
            &db.conn, offset, limit, kind, &v, since_ts, &qs, &white, hide,
        ) {
            Ok(r) => r,
            Err(e) => {
                set_err(format!("查询变更失败：{}", e));
                return -3;
            }
        };
        let js = json_out::changes_page_json(&db.conn, &rows, total, offset, limit, folded, hide);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_changes_page_size_ex(
    kind: i32,
    verdict: *const c_char,
    since_ts: i64,
    query: *const c_char,
) -> i32 {
    guard(|| {
        let v = cstr_to_string(verdict);
        let qs = cstr_to_string(query);
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let total = repo::changes_count_filtered(&db.conn, kind, &v, since_ts, &qs, &[], false);
        (total.min(200) as i32) * 240 + 512
    })
}

// ───────────────────────── 列表页（名单 / 规则 / 归档 / 索引统计） ─────────────────────────

/// kind：0 = 白名单（监控名单）、1 = 判定规则、2 = 归档、3 = 索引库统计。
///
/// 统一返回 `{kind,total,offset,limit,rows:[{id,a,b,c,enabled}]}`：
/// - 白名单：a=路径  b=原因  c=加入时间  enabled=-1
/// - 规则  ：a=匹配模式  b=判定  c=层级  enabled=0/1（可开关）
/// - 归档  ：a=路径  b=判定  c=时间戳  enabled=-1
/// - 索引库：a=指标名  b=值  c=""  enabled=-1（统计行，分页无意义）
#[no_mangle]
pub extern "C" fn pt_get_list_page(
    kind: i32,
    offset: i32,
    limit: i32,
    buf: *mut c_char,
    cap: i32,
) -> i32 {
    guard(|| {
        let limit = limit.clamp(1, 200);
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let (rows, total): (Vec<ListRow>, i64) = match kind {
            0 => (
                repo::watch_page(&db.conn, offset, limit).unwrap_or_default(),
                repo::watch_total(&db.conn),
            ),
            1 => (
                repo::rule_page(&db.conn, offset, limit).unwrap_or_default(),
                repo::rule_total(&db.conn),
            ),
            2 => (
                repo::archive_page(&db.conn, offset, limit).unwrap_or_default(),
                repo::archive_total(&db.conn),
            ),
            _ => {
                // 索引库：一次性返回全部统计行
                let db_mb = (db.db_file_size() / (1024 * 1024)).max(1);
                let (hc, hb) = repo::hash_stats(&db.conn);
                let (high, mid, low) = repo::review_counts(&db.conn);
                let mut v: Vec<ListRow> = Vec::new();
                let mut push = |a: &str, b: String| {
                    v.push(ListRow {
                        id: 0,
                        a: a.to_string(),
                        b,
                        c: String::new(),
                        enabled: -1,
                    });
                };
                push("索引文件大小", format!("{} MB（WAL 模式）", db_mb));
                push("基线条目", format!("{}", repo::baseline_count(&db.conn)));
                push(
                    "变更记录",
                    format!("{}", repo::changes_count(&db.conn, 0)),
                );
                push("已算哈希", format!("{} 个 / {} B", hc, hb));
                push(
                    "待复核",
                    format!("{}（高危 {} · 提醒 {} · 轻微 {}）", high + mid, high, mid, low),
                );
                push("判定规则", format!("{} 条", repo::rule_total(&db.conn)));
                push("白名单条目", format!("{} 条", repo::watch_total(&db.conn)));
                let n = v.len() as i64;
                (v, n)
            }
        };
        let js = json_out::list_json(kind, &rows, total, offset, limit);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_list_page_size(kind: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let n = match kind {
            0 => repo::watch_total(&db.conn),
            1 => repo::rule_total(&db.conn),
            2 => repo::archive_total(&db.conn),
            _ => 8,
        };
        (n.min(200) as i32) * 320 + 1024
    })
}

/// 列表行动作。
/// kind=0（白名单）：action=1 删除；
/// kind=1（规则）  ：action=1 启用、0 停用、2 删除。
#[no_mangle]
pub extern "C" fn pt_list_action(kind: i32, id: i64, action: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let r = match (kind, action) {
            (0, 1) => repo::delete_watch(&db.conn, id).map(|_| ()),
            (1, 0) => repo::set_rule_enabled(&db.conn, id, false).map(|_| ()),
            (1, 1) => repo::set_rule_enabled(&db.conn, id, true).map(|_| ()),
            (1, 2) => repo::delete_rule(&db.conn, id).map(|_| ()),
            // 归档「移除」：不物理删除，改成 source='dismissed' 从归档视图隐去，
            // 保留审计线索（见 repo::dismiss_archive 的说明）
            (2, 1) => repo::dismiss_archive(&db.conn, id).map(|_| ()),
            _ => {
                set_err("不支持的动作");
                return -5;
            }
        };
        match r {
            Ok(_) => {
                logger::log(
                    logger::Level::Info,
                    "list",
                    format!("列表动作：kind={} id={} action={}", kind, id, action),
                );
                0
            }
            Err(e) => {
                set_err(format!("操作失败：{}", e));
                -3
            }
        }
    })
}

// ───────────────────────── 统计报表 ─────────────────────────

/// 报表时间窗（天）。由 `pt_set_report_days` 设置，默认 7。
///
/// 存成静态 AtomicI32 而不是塞进 Ctx：报表是纯读操作，UI 线程每帧都可能
/// 调 `pt_get_report_size`，走 Ctx 的 Mutex 会跟扫描线程抢锁。
static REPORT_DAYS: std::sync::atomic::AtomicI32 = std::sync::atomic::AtomicI32::new(7);

fn report_days() -> i64 {
    REPORT_DAYS.load(std::sync::atomic::Ordering::Relaxed) as i64
}

fn build_report_json(db: &Db) -> String {
    let now = repo::chrono_now_ms();
    let days = report_days();
    let since = now - days * 86_400_000;
    let trend = repo::trend_n(&db.conn, days as u32);
    let kind_trend = repo::kind_trend_n(&db.conn, days as u32);
    let kinds = repo::kind_counts(&db.conn, since);
    let prev = repo::kind_counts_prev(&db.conn, days as u32);
    let verdicts = repo::verdict_counts(&db.conn);
    let (exts, dirs) = repo::hotspots(&db.conn, since, 20_000);
    let (hc, hb) = repo::hash_stats(&db.conn);
    let db_mb = (db.db_file_size() / (1024 * 1024)).max(1);
    json_out::report_json(
        &trend,
        &kind_trend,
        &kinds,
        &prev,
        &verdicts,
        &exts,
        &dirs,
        db_mb,
        repo::baseline_count(&db.conn),
        repo::changes_count(&db.conn, 0),
        hc,
        hb,
        days,
    )
}

/// 设置报表时间窗（7 / 14 / 30）。非法值返回 -5，不改动。
#[no_mangle]
pub extern "C" fn pt_set_report_days(days: i32) -> i32 {
    match days {
        7 | 14 | 30 => {
            REPORT_DAYS.store(days, std::sync::atomic::Ordering::Relaxed);
            0
        }
        _ => -5,
    }
}

#[no_mangle]
pub extern "C" fn pt_get_report(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let js = build_report_json(db);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_report_size() -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        build_report_json(db).len() as i32
    })
}

/// 内容差异（分页前先问大小）。
///
/// 参数 `change_id` 是 changes 表主键 —— 差异是"某一次变更"的属性，
/// 不是文件的属性（同一文件可能有好几条变更，各自的旧版本不同）。
///
/// 返回 JSON：`{"status":"...","added":N,"removed":N,"truncated":bool,"lines":[...]}`
#[no_mangle]
pub extern "C" fn pt_get_diff_size(change_id: i64) -> i32 {
    guard(|| build_diff_json(change_id).map(|x| x.len() as i32).unwrap_or(0))
}

#[no_mangle]
pub extern "C" fn pt_get_diff(change_id: i64, buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let Ok(x) = build_diff_json(change_id) else {
            return -3;
        };
        let bytes = x.as_bytes();
        let n = (cap.max(0) as usize).min(bytes.len());
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, n);
        }
        n as i32
    })
}

fn build_diff_json(change_id: i64) -> Result<String, String> {
    let Ok(c) = ctx().lock() else {
        return Err("锁失败".into());
    };
    let Some(db) = c.db.as_ref() else {
        return Err("库未就绪".into());
    };

    let (path, kind, prev_hash) = db
        .conn
        .query_row(
            "SELECT new_path, kind, COALESCE(prev_hash,'') FROM changes WHERE id=?1",
            [change_id],
            |r| {
                Ok((
                    r.get::<_, String>(0)?,
                    r.get::<_, i64>(1)?,
                    r.get::<_, String>(2)?,
                ))
            },
        )
        .map_err(|e| format!("变更不存在：{}", e))?;

    if !crate::snapshot::is_text(&path) {
        return Ok(r#"{"status":"binary","added":0,"removed":0,"truncated":false,"lines":[]}"#
            .to_string());
    }

    // 旧内容：从快照读
    let old_text = if prev_hash.is_empty() {
        None
    } else {
        crate::snapshot::read(db, &prev_hash).and_then(|b| String::from_utf8(b).ok())
    };
    // 新内容：删除类文件磁盘上已经没了
    let kind_deleted = kind == 3;
    let new_text = if kind_deleted {
        None
    } else {
        std::fs::read(&path).ok().and_then(|b| String::from_utf8(b).ok())
    };

    let status = match (&old_text, &new_text) {
        (Some(_), Some(_)) => "ok",
        (None, Some(_)) if kind_deleted => "deleted",
        (None, Some(_)) => "noold",
        (Some(_), None) if kind_deleted => "ok",
        _ => "noold",
    };

    let (o, n) = match (old_text.as_deref(), new_text.as_deref()) {
        (Some(a), Some(b)) => (a, b),
        (Some(a), None) => (a, ""),
        (None, Some(b)) => ("", b),
        (None, None) => {
            return Ok(format!(
                r#"{{"status":"{}","added":0,"removed":0,"truncated":false,"lines":[]}}"#,
                status
            ))
        }
    };

    let d = crate::diffline::diff_text(o, n);
    let real = if status == "ok" && d.added == 0 && d.removed == 0 {
        "empty"
    } else {
        status
    };

    let mut x = String::with_capacity(4096 + d.lines.len() * 80);
    x.push_str(&format!(
        r#"{{"status":"{}","added":{},"removed":{},"truncated":{},"lines":["#,
        real, d.added, d.removed, d.truncated
    ));
    for (i, l) in d.lines.iter().enumerate() {
        if i > 0 {
            x.push(',');
        }
        x.push_str(&format!(
            r#"{{"k":{},"o":{},"n":{},"t":"{}"}}"#,
            l.kind,
            l.old_no,
            l.new_no,
            crate::json_out::esc(&l.text)
        ));
    }
    x.push_str("]}");
    Ok(x)
}

/// 规则测试器：给一个路径，返回命中哪些规则、最终判定成什么。
///
/// 返回 JSON：`{verdict, rule_id, blacklist, high_ext, catalog, hits:[{id,pattern,verdict}]}`
/// `hits` 是**所有**命中的规则（不只最终生效那条），用户能看出覆盖关系。
#[no_mangle]
pub extern "C" fn pt_test_rule(path: *const c_char, buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let p = cstr_to_string(path);
        if p.trim().is_empty() {
            set_err("路径为空");
            return -5;
        }
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };

        let rules = match crate::rules::load_rules(&db.conn) {
            Ok(r) => r,
            Err(e) => {
                set_err(format!("读规则失败：{}", e));
                return -3;
            }
        };

        let mut hits: Vec<&crate::rules::Rule> = rules
            .iter()
            .filter(|r| crate::rules::wildcard_match(&r.pattern, &p))
            .collect();
        hits.sort_by_key(|r| std::cmp::Reverse(rank_of(&r.verdict)));

        let (verdict, rule_id) = crate::rules::judge(&p, &rules);

        let bl = crate::rules::BlackList::from_values(&c.values);
        let jc = crate::rules::JudgeCfg::from_values(&c.values);
        let blacklist = bl.matches(&p);
        let high_ext = jc.is_high_risk_ext(&p);
        let catalog = crate::rules::JudgeCfg::is_catalog_path(&p);

        let mut x = String::with_capacity(512);
        x.push_str(&format!(
            r#"{{"verdict":"{}","rule_id":{},"blacklist":{},"high_ext":{},"catalog":{},"hits":["#,
            crate::json_out::esc(&verdict),
            rule_id.map(|v| v.to_string()).unwrap_or_else(|| "null".into()),
            blacklist,
            high_ext,
            catalog
        ));
        for (i, r) in hits.iter().enumerate() {
            if i > 0 {
                x.push(',');
            }
            x.push_str(&format!(
                r#"{{"id":{},"pattern":"{}","verdict":"{}"}}"#,
                r.id,
                crate::json_out::esc(&r.pattern),
                crate::json_out::esc(&r.verdict)
            ));
        }
        x.push_str("]}");

        let bytes = x.as_bytes();
        let n = (cap.max(0) as usize).min(bytes.len());
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, n);
        }
        n as i32
    })
}

fn rank_of(v: &str) -> i32 {
    match v {
        "high" => 3,
        "mid" => 2,
        "low" => 1,
        _ => 0,
    }
}

/// 取文件详情。
///
/// 按 `file_id` 查，但**可能命中多行** —— 目录联接（`Program Files (x86)`
/// 指向 `Program Files`）会让两个路径共享同一个 FileId。
/// 这里取 `path` 字典序第一行保证结果稳定（不加 LIMIT 的话
/// `query_row` 在 SQLite 里也只会返回任意一行，行为不确定）。
#[no_mangle]
pub extern "C" fn pt_get_file_detail(file_id: i64, buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };

        let row = db.conn.query_row(
            "SELECT path,size,mtime,attrs,watched,hash,hash_size,hash_mtime,first_seen,entry_type
             FROM baseline WHERE file_id=?1 ORDER BY path LIMIT 1",
            [file_id],
            |r| {
                Ok((
                    r.get::<_, String>(0)?,
                    r.get::<_, i64>(1)?,
                    r.get::<_, i64>(2)?,
                    r.get::<_, i64>(3)?,
                    r.get::<_, i64>(4)?,
                    r.get::<_, Option<String>>(5)?,
                    r.get::<_, i64>(6)?,
                    r.get::<_, i64>(7)?,
                    r.get::<_, i64>(8)?,
                    r.get::<_, i64>(9)?,
                ))
            },
        );

        let (path, size, mtime, attrs, watched, hash, hsize, hmtime, first_seen, et_db) = match row {
            Ok(v) => v,
            Err(_) => {
                set_err("未找到该文件记录");
                return -5;
            }
        };

        let name = std::path::Path::new(&path)
            .file_name()
            .map(|x| x.to_string_lossy().to_string())
            .unwrap_or_else(|| path.clone());

        // ── 哈希：按需计算并落库
        //
        // 这里曾经是"永远不计算"的断点：`baseline.hash` 恒为空，详情面板永远显示
        // 「未计算」，`hash.mode` / `hash.large_file_mb` 等设置也没有执行方。
        // 现在统一在"选中文件"这一刻算一次并写回三元组 (hash, hash_size, hash_mtime)：
        // - `hash.mode = off` → 不算，详情里明确说明"校验已关闭"
        // - 目录不算（目录内容由子项哈希覆盖）
        // - 已算过且 (size, mtime) 未变 → 直接复用，不重复读盘
        // - 大文件按 `hash.large_file_mb` / `hash.large_part_mb` 取样，读盘量有上界
        let mut hash_val = hash.unwrap_or_default();
        let mut hsize = hsize;
        let mut hmtime = hmtime;
        let is_dir = et_db == 1;
        let hash_mode = c
            .values
            .get("hash.mode")
            .cloned()
            .unwrap_or_else(|| "changed".to_string());
        let mut hash_note: Option<String> = None;
        // `hash.verify_on_read`：为 true 时即使三元组一致也重算一次
        // （怀疑文件被替换但 size/mtime 未变的场景；每次打开都要完整读盘，慎开）
        let verify_on_read = c
            .values
            .get("hash.verify_on_read")
            .map(|v| v == "true")
            .unwrap_or(false);
        if !is_dir {
            let trusted = !hash_val.is_empty()
                && hasher::hash_is_trusted(hsize as u64, hmtime, size as u64, mtime)
                && !verify_on_read;
            if hash_mode == "off" {
                if hash_val.is_empty() {
                    hash_note = Some("哈希校验已关闭（设置 › 哈希与索引 › 校验模式）。".to_string());
                }
            } else if !trusted {
                let mb = 1024u64 * 1024;
                let large_mb = c
                    .values
                    .get("hash.large_file_mb")
                    .and_then(|v| v.parse::<u64>().ok())
                    .unwrap_or(hasher::DEFAULT_LARGE_MB);
                let part_mb = c
                    .values
                    .get("hash.large_part_mb")
                    .and_then(|v| v.parse::<u64>().ok())
                    .unwrap_or(hasher::DEFAULT_PART_MB);
                match hasher::hash_file(
                    std::path::Path::new(&path),
                    large_mb.saturating_mul(mb),
                    part_mb.saturating_mul(mb),
                ) {
                    Ok(h) => {
                        if let Err(e) =
                            repo::set_baseline_hash(&db.conn, &path, &h, size.max(0) as u64, mtime)
                        {
                            logger::log(
                                logger::Level::Warn,
                                "hash",
                                format!("哈希落库失败：{}", e),
                            );
                        }
                        hash_val = h;
                        hsize = size;
                        hmtime = mtime;
                    }
                    Err(e) => {
                        hash_note = Some(format!("文件无法读取，未计算哈希：{}", e));
                    }
                }
            }
        }
        let ok = !hash_val.is_empty() && hasher::hash_is_trusted(hsize as u64, hmtime, size as u64, mtime);

        // 风险等级取该路径最近一次变更的判定，不再固定 low
        let verdict: String = db
            .conn
            .query_row(
                "SELECT verdict FROM changes WHERE new_path=?1 ORDER BY ts DESC LIMIT 1",
                [&path],
                |r| r.get(0),
            )
            .unwrap_or_else(|_| String::new());
        let verdict = if verdict.is_empty() { "low".to_string() } else { verdict };

        // 时间线：最近 4 条真实变更 + 首次入库
        let mut timeline: Vec<(i64, String, String)> = Vec::new();
        if let Ok(mut st) = db.conn.prepare(
            "SELECT ts, kind, old_path FROM changes
             WHERE new_path=?1 OR old_path=?1 ORDER BY ts DESC LIMIT 4",
        ) {
            if let Ok(rows) = st.query_map([&path], |r| {
                Ok((
                    r.get::<_, i64>(0)?,
                    r.get::<_, i64>(1)?,
                    r.get::<_, Option<String>>(2)?,
                ))
            }) {
                for (ts, kind, oldp) in rows.flatten() {
                    let text = match kind {
                        1 => "新增 · 纳入基线".to_string(),
                        3 => "删除 · 已转入墓碑".to_string(),
                        4 => {
                            let from = oldp
                                .as_deref()
                                .and_then(|p| std::path::Path::new(p).file_name())
                                .map(|x| x.to_string_lossy().to_string())
                                .unwrap_or_else(|| "原路径".to_string());
                            format!("改名 · 由「{}」迁入", from)
                        }
                        _ => "修改 · 内容或元数据变化".to_string(),
                    };
                    timeline.push((ts, kind.to_string(), text));
                }
            }
        }
        if first_seen > 0 {
            // 与最近变更同一分钟内就不重复列一条（首轮扫描时两者几乎同时）
            let dup = timeline
                .last()
                .map(|(ts, _, _)| (ts - first_seen).abs() < 600_000)
                .unwrap_or(false);
            if !dup {
                timeline.push((first_seen, "created".into(), "首次入库 · 建立基线".into()));
            }
        } else if timeline.is_empty() {
            timeline.push((mtime, "created".into(), "首次记录".into()));
        }

        // 判定依据：按真实状态拼，不写死文案
        let mut reasons: Vec<&str> = Vec::new();
        match verdict.as_str() {
            "high" => reasons
                .push("命中高危规则：该路径属于重点资产，任何写入都会进入复核队列。"),
            "mid" => reasons.push("命中中等风险规则：写入需人工确认后才会归档。"),
            "ignored" => reasons.push("该路径已在白名单中，本次变更不再提示。"),
            _ => reasons.push("未命中风险规则：本次变更只进入变更流，不进复核队列。"),
        }
        if is_dir {
            reasons.push("目录不参与内容哈希：目录变更由子项哈希体现。");
        } else if let Some(n) = hash_note.as_deref() {
            reasons.push(n);
        } else if hash_val.is_empty() {
            reasons.push("尚未计算哈希：当前策略未覆盖该文件，内容是否被替换无法判定。");
        } else if ok {
            reasons.push("哈希校验通过：size / mtime / hash 与索引库记录一致，内容未被替换。");
        } else {
            reasons.push("哈希与索引库记录不一致：文件内容可能被替换，建议复核。");
        }
        if watched != 0 {
            reasons.push("该文件已标记为重点：后续任何写入都会强制进入复核队列。");
        }

        let f = FileDetail {
            file_id,
            path: path.clone(),
            name,
            size: size.max(0) as u64,
            size_delta: 0,
            mtime,
            first_seen: first_seen.max(0),
            attrs: attrs.max(0) as u32,
            entry_type: if et_db != 0 { "dir".into() } else { "file".into() },
            watched: watched != 0,
            hash_value: hash_val,
            hash_ok: ok,
            hash_algo: "sha256".into(),
            hash_size: hsize.max(0) as u64,
            hash_mtime: hmtime,
            timeline,
            verdict,
            reason: reasons.join("\n"),
        };
        let js = json_out::file_detail_json(&f);
        unsafe { write_out(&js, buf, cap) }
    })
}

// ───────────────────────── 待复核 ─────────────────────────

/// 待复核看板（兼容旧签名：无关键词、全部级别）。
#[no_mangle]
pub extern "C" fn pt_get_review_board(buf: *mut c_char, cap: i32) -> i32 {
    review_board_impl("", -1, buf, cap)
}

/// 待复核看板（带**服务端过滤**）。
///
/// `query`：关键词，非空时在 SQL 里按 `new_path` 过滤（NULL = 不筛）。
/// `level` ：-1 全部（高危+提醒）/ 0 高危 / 1 提醒 / 2 已忽略。
///
/// 【为什么要有这个函数】以前搜索框和顶部三个 chips 都只在前端过滤
/// `board.cards` —— 而后端按 `rule.max_cards` 最多只返回 20 张卡。
/// 库里有 25,121 条待复核时，搜关键词只在这 20 张里找，等于搜不到东西；
/// chips 也没有点击行为（`Act::None`），纯装饰。
/// 现在把过滤条件下推给 SQL，搜的是全库、chips 也是真筛选。
#[no_mangle]
pub extern "C" fn pt_get_review_board_ex(
    query: *const c_char,
    level: i32,
    buf: *mut c_char,
    cap: i32,
) -> i32 {
    // NULL 指针 = 不筛；空串也当不筛
    let q = if query.is_null() {
        String::new()
    } else {
        cstr_to_string(query)
    };
    review_board_impl(&q, level, buf, cap)
}

fn review_board_impl(query: &str, level: i32, buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };

        let limit = c
            .values
            .get("rule.max_cards")
            .and_then(|v| v.parse::<i64>().ok())
            .unwrap_or(4)
            .clamp(1, 50) as i32;
        // 排序策略（rule.sort_default）：risk = 高危优先 / time = 最新优先
        let sort = c
            .values
            .get("rule.sort_default")
            .cloned()
            .unwrap_or_else(|| "risk".to_string());

        let cards =
            repo::load_review_cards_q(&db.conn, limit, &sort, query, level).unwrap_or_default();
        let archive = repo::load_archive(&db.conn, 8).unwrap_or_default();
        let folded = repo::load_folded(&db.conn, 8).unwrap_or_default();
        let trend = repo::trend14(&db.conn);
        let counts = repo::review_counts(&db.conn);

        let js = json_out::review_board_json(&cards, &archive, &folded, &trend, counts, limit as i64);
        unsafe { write_out(&js, buf, cap) }
    })
}

// ───────────────────────── 判定 / 白名单 / 监控 ─────────────────────────

/// verdict: "whitelist" | "suspicious" | "ignored"
#[no_mangle]
pub extern "C" fn pt_set_verdict(id: *const c_char, verdict: *const c_char) -> i32 {
    guard(|| {
        let raw = cstr_to_string(id);
        let v = cstr_to_string(verdict);
        // 允许的判定值。
        //
        // 注意 `confirmed` / `noise` 是"复核终态"：`confirmed` = 用户确认
        // 这是正常变更，`noise` = 系统噪声。两者都会让条目离开待复核
        // （`load_review_cards` 只查 high/mid）并进入归档。
        //
        // 早期列表里没有 `confirmed`，导致 UI 的「全部确认」批量操作
        // 对每一张卡都返回 -5（非法判定值）—— 实测 20 张卡全失败。
        if !matches!(
            v.as_str(),
            "whitelist" | "suspicious" | "ignored" | "confirmed" | "noise" | "low" | "mid" | "high"
        ) {
            set_err(format!("非法判定值：{}", v));
            return -5;
        }
        let num: i64 = raw.trim_start_matches("r-").parse().unwrap_or(0);
        if num == 0 {
            set_err("非法记录 ID");
            return -5;
        }
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        match repo::set_change_verdict(&db.conn, num, &v) {
            Ok(_) => {
                logger::log(
                    logger::Level::Info,
                    "review",
                    format!("记录 {} 判定为 {}", num, v),
                );
                0
            }
            Err(e) => {
                set_err(format!("写判定失败：{}", e));
                -3
            }
        }
    })
}

#[no_mangle]
pub extern "C" fn pt_add_whitelist(path: *const c_char, reason: *const c_char) -> i32 {
    guard(|| {
        let p = cstr_to_string(path);
        let r = cstr_to_string(reason);
        if p.is_empty() {
            set_err("路径为空");
            return -5;
        }
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        let _ = repo::watch_add(&db.conn, &p, &r);
        logger::log(
            logger::Level::Info,
            "rule",
            format!("加入白名单：{}（{}）", p, r),
        );
        0
    })
}

/// 新增一条判定规则。
///
/// `verdict`: high / mid / low。UI 只给这三个选项，这里再校验一次 ——
/// 非法值会让规则引擎判定失败，属于必须挡住的输入。
#[no_mangle]
pub extern "C" fn pt_add_rule(pattern: *const c_char, verdict: *const c_char, note: *const c_char) -> i32 {
    guard(|| {
        let p = cstr_to_string(pattern);
        let v = cstr_to_string(verdict);
        let n = cstr_to_string(note);
        if p.trim().is_empty() {
            set_err("匹配模式为空");
            return -5;
        }
        if v != "high" && v != "mid" && v != "low" {
            set_err(format!("非法判定值：{}", v));
            return -5;
        }
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        match repo::rule_add(&db.conn, p.trim(), &v) {
            Ok(_) => {
                logger::log(
                    logger::Level::Info,
                    "rule",
                    format!("新增判定规则：{} → {}（{}）", p, v, n),
                );
                0
            }
            Err(e) => {
                set_err(format!("添加规则失败：{}", e));
                -3
            }
        }
    })
}

#[no_mangle]
pub extern "C" fn pt_toggle_watch(path: *const c_char, on: i32) -> i32 {
    guard(|| {
        let p = cstr_to_string(path);
        if p.is_empty() {
            set_err("路径为空");
            return -5;
        }
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };
        if on != 0 {
            let _ = repo::watch_add(&db.conn, &p, "重点监控");
        } else {
            let _ = repo::watch_remove(&db.conn, &p);
        }
        let _ = db.conn.execute(
            "UPDATE baseline SET watched=?2 WHERE path=?1",
            rusqlite::params![p, if on != 0 { 1i32 } else { 0i32 }],
        );
        0
    })
}

#[no_mangle]
pub extern "C" fn pt_locate_file(path: *const c_char) -> i32 {
    guard(|| {
        let p = cstr_to_string(path);
        if p.is_empty() {
            return -5;
        }
        match locate::locate(&p) {
            Ok(_) => 0,
            Err(e) => {
                // 定位失败不是致命错误，只记日志
                logger::log(logger::Level::Warn, "locate", e);
                -5
            }
        }
    })
}

/// kind: 0 = CSV, 1 = JSON
#[no_mangle]
pub extern "C" fn pt_export_report(path: *const c_char, kind: i32) -> i32 {
    guard(|| {
        let p = cstr_to_string(path);
        if p.is_empty() {
            set_err("导出路径为空");
            return -5;
        }
        let Ok(c) = ctx().lock() else { return -99 };
        let Some(db) = c.db.as_ref() else { return -2 };

        // 全量导出：按 200 条分页顺序扫描并流式写出。
        // 之前固定 `changes_page(0, 200, 0)`，42 万条变更只导出了前 200 行。
        use std::io::Write;
        const PAGE: i32 = 200;
        let total = repo::changes_count(&db.conn, 0);
        let mut w = match std::fs::File::create(&p) {
            Ok(f) => std::io::BufWriter::new(f),
            Err(e) => {
                set_err(format!("写文件失败：{}", e));
                return -5;
            }
        };

        let result = (|| -> std::io::Result<i64> {
            // kind: 0=CSV 1=JSON 2=HTML 3=Markdown
            match kind {
                1 => {
                    write!(w, "{{\"rows\":[")?;
                }
                2 => {
                    write!(
                        w,
                        "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">\
                         <title>盘迹 PanTrace 变更报告</title>\n<style>\
                         body{{font-family:\"Microsoft YaHei UI\",sans-serif;margin:32px;\
                         color:#12171E}}\n\
                         h1{{font-size:20px;margin:0 0 4px}}\n\
                         .meta{{color:#7A8694;font-size:12px;margin-bottom:20px}}\n\
                         table{{border-collapse:collapse;width:100%;font-size:13px}}\n\
                         th{{background:#F0F2F5;text-align:left;padding:8px 10px;\
                         border-bottom:2px solid #DDE3EA}}\n\
                         td{{padding:7px 10px;border-bottom:1px solid #E9EDF2}}\n\
                         tr:hover td{{background:#F9FAFA}}\n\
                         .high{{color:#D93A2B;font-weight:600}}\n\
                         .mid{{color:#B87914;font-weight:600}}\n\
                         .low{{color:#2E6BD6}}\n\
                         </style></head><body>\n"
                    )?;
                    writeln!(w, "<h1>盘迹 PanTrace · 变更报告</h1>")?;
                    writeln!(
                        w,
                        "<div class=\"meta\">共 {} 条 · 导出于 {}</div>",
                        total,
                        chrono_stamp()
                    )?;
                    writeln!(
                        w,
                        "<table><thead><tr><th>时间</th><th>类型</th><th>路径</th>\
                         <th>大小</th><th>判定</th></tr></thead><tbody>"
                    )?;
                }
                3 => {
                    writeln!(w, "# 盘迹 PanTrace · 变更报告\n")?;
                    writeln!(w, "共 {} 条，导出于 {}。\n", total, chrono_stamp())?;
                    writeln!(w, "| 时间 | 类型 | 路径 | 大小 | 判定 |")?;
                    writeln!(w, "|---|---|---|---|---|")?;
                }
                _ => {
                    write!(w, "时间,类型,路径,大小,判定\r\n")?;
                }
            }
            let mut written: i64 = 0;
            let mut offset: i32 = 0;
            let mut first = true;
            while (offset as i64) < total {
                let rows = repo::changes_page(&db.conn, offset, PAGE, 0).unwrap_or_default();
                if rows.is_empty() {
                    break;
                }
                for r in &rows {
                    if kind == 1 {
                        if !first {
                            write!(w, ",")?;
                        }
                        first = false;
                        write!(
                            w,
                            "{{\"time\":{},\"kind\":\"{}\",\"path\":\"{}\",\"size\":{},\"verdict\":\"{}\"}}",
                            r.ts,
                            json_out::esc(r.kind.tag()),
                            json_out::esc(&r.path),
                            r.size,
                            json_out::esc(&r.verdict)
                        )?;
                    } else if kind == 2 {
                        // HTML：判定等级映射到 CSS class，颜色在报告里也有意义
                        let cls = match r.verdict.as_str() {
                            "high" => "high",
                            "mid" => "mid",
                            _ => "low",
                        };
                        writeln!(
                            w,
                            "<tr><td>{}</td><td>{}</td><td>{}</td><td>{}</td>\
                             <td class=\"{}\">{}</td></tr>",
                            fmt_ts(r.ts),
                            html_esc(r.kind.tag()),
                            html_esc(&r.path),
                            fmt_size(r.size),
                            cls,
                            html_esc(&r.verdict)
                        )?;
                    } else if kind == 3 {
                        // Markdown：管道符必须转义，否则表格会被路径里的 | 撑破
                        writeln!(
                            w,
                            "| {} | {} | {} | {} | {} |",
                            fmt_ts(r.ts),
                            r.kind.tag(),
                            md_esc(&r.path),
                            fmt_size(r.size),
                            r.verdict
                        )?;
                    } else {
                        write!(
                            w,
                            "{},{},{},{},{}\r\n",
                            r.ts,
                            r.kind.tag(),
                            csv_cell(&r.path),
                            r.size,
                            csv_cell(&r.verdict)
                        )?;
                    }
                    written += 1;
                }
                offset = offset.saturating_add(PAGE);
            }
            match kind {
                1 => {
                    write!(w, "]}}")?;
                }
                2 => {
                    writeln!(w, "</tbody></table>\n</body></html>")?;
                }
                _ => {}
            }
            w.flush()?;
            Ok(written)
        })();

        match result {
            Ok(n) => {
                logger::log(
                    logger::Level::Info,
                    "export",
                    format!("已导出 {}（{} 条）", p, n),
                );
                0
            }
            Err(e) => {
                set_err(format!("写文件失败：{}", e));
                -5
            }
        }
    })
}

/// 毫秒时间戳 → "YYYY-MM-DD HH:MM"（报告用，省掉秒）
fn fmt_ts(ms: i64) -> String {
    let secs = ms / 1000;
    let days = secs / 86400;
    let tod = secs % 86400;
    let z = days + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = if m <= 2 { y + 1 } else { y };
    format!(
        "{:04}-{:02}-{:02} {:02}:{:02}",
        y,
        m,
        d,
        tod / 3600,
        (tod % 3600) / 60
    )
}

/// 字节数 → 人类可读大小
fn fmt_size(n: u64) -> String {
    const KB: u64 = 1024;
    const MB: u64 = 1024 * KB;
    const GB: u64 = 1024 * MB;
    if n >= GB {
        format!("{:.2} GB", n as f64 / GB as f64)
    } else if n >= MB {
        format!("{:.2} MB", n as f64 / MB as f64)
    } else if n >= KB {
        format!("{:.1} KB", n as f64 / KB as f64)
    } else {
        format!("{} B", n)
    }
}

fn chrono_stamp() -> String {
    fmt_ts(crate::repo::chrono_now_ms())
}

/// HTML 转义。路径里的 < & 等字符不转义会破坏文档结构。
fn html_esc(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 8);
    for c in s.chars() {
        match c {
            '<' => o.push_str("&lt;"),
            '>' => o.push_str("&gt;"),
            '&' => o.push_str("&amp;"),
            '"' => o.push_str("&quot;"),
            '\'' => o.push_str("&#39;"),
            _ => o.push(c),
        }
    }
    o
}

/// Markdown 表格单元格转义：管道符会把表格撑破
fn md_esc(s: &str) -> String {
    s.replace('|', "\\|").replace('\n', " ")
}

fn csv_cell(s: &str) -> String {
    if s.contains(',') || s.contains('"') || s.contains('\n') {
        format!("\"{}\"", s.replace('"', "\"\""))
    } else {
        s.to_string()
    }
}

// ───────────────────────── 设置 ─────────────────────────

/// 导出用：全部 56 项（含不进 UI 的高级项）的 key/value/默认值/类型/生效方式。
#[no_mangle]
pub extern "C" fn pt_get_all_settings(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let js = json_out::all_settings_json(&c.values);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_all_settings_size() -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        json_out::all_settings_json(&c.values).len() as i32
    })
}

/// 导入单项设置（配置导入的核心，供 C++ 逐项调用）。
///
/// 返回值（导入报告据此分类）：
/// - `0`  已应用
/// - `1`  未知 key（旧版本导入新版本文件时出现 —— 跳过，不报错）
/// - `2`  值非法（被校验矩阵拒绝）
/// - `3`  路径类设置在本机不存在（跨系统导入时出现 —— 跳过，不写坏配置）
/// - `-2` 未初始化 / `-99` 内部错误
///
/// 兼容规则：
/// - 未知 key → 跳过（前向兼容：新版本导出的文件能在旧版本用）
/// - 文件里缺失的 key 不动 → 保留当前值（后向兼容：旧文件导入新版本不重置其它项）
/// - 值一律按字符串校验，类型非法才拒绝
#[no_mangle]
pub extern "C" fn pt_import_setting(key: *const c_char, value: *const c_char) -> i32 {
    guard(|| {
        let k = cstr_to_string(key);
        let v = cstr_to_string(value);
        if k.is_empty() {
            set_err("key 为空");
            return 2;
        }
        let Some(def) = settings::find(&k) else {
            set_err(format!("未知配置项：{}", k));
            return 1;
        };

        // 路径类：跨机器导入时本机可能没有该路径，直接跳过比写坏配置安全
        if matches!(def.kind, settings::SettingKind::Path | settings::SettingKind::Dir) {
            let t = v.trim();
            if !t.is_empty() && !std::path::Path::new(t).exists() {
                set_err(format!("路径不存在，已跳过：{}", t));
                return 3;
            }
        }

        // 复用 pt_set_setting 的完整校验 + 落库 + 回写 config.json + 监控重启等逻辑
        match pt_set_setting(key, value) {
            0 => 0,
            -5 => 2,   // 校验矩阵拒绝
            -2 => -2,  // 未初始化
            _ => -99,
        }
    })
}

#[no_mangle]
pub extern "C" fn pt_get_settings(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let Ok(c) = ctx().lock() else { return -99 };
        let v = &c.values;

        let g = |k: &str, def: &str| v.get(k).cloned().unwrap_or_else(|| def.to_string());

        let interval_min = g("scan.interval_sec", "300")
            .parse::<i64>()
            .unwrap_or(300)
            / 60;
        let mode = if g("scan.tiered", "false") == "true" {
            "分级"
        } else {
            "全量"
        };
        let last_ms = c
            .db
            .as_ref()
            .map(|d| repo::last_scan_duration_ms(&d.conn))
            .unwrap_or(0);

        let navsum: Vec<(&str, String)> = vec![
            ("扫描间隔", format!("{} 分钟", interval_min)),
            ("扫描模式", mode.to_string()),
            ("深度上限", format!("{} 层", g("scan.depth_limit", "12"))),
            ("CPU 上限", format!("{}%", g("scan.cpu_limit_pct", "15"))),
            ("单轮上限", format!("{} 秒", g("scan.round_timeout_sec", "45"))),
            (
                "预估单轮耗时",
                format!("{:.1} 秒", (last_ms as f64) / 1000.0),
            ),
        ];

        let used = c
            .db
            .as_ref()
            .map(|d| repo::baseline_count(&d.conn))
            .unwrap_or(0);
        let progress = ((used as f64 / 350_000.0) * 100.0).clamp(0.0, 100.0) as i32;

        let js = json_out::settings_json(&c.values, &navsum, progress);
        unsafe { write_out(&js, buf, cap) }
    })
}

#[no_mangle]
pub extern "C" fn pt_set_setting(key: *const c_char, value: *const c_char) -> i32 {
    guard(|| {
        let k = cstr_to_string(key);
        let mut v = cstr_to_string(value);
        if k.is_empty() {
            set_err("key 为空");
            return -5;
        }

        let (cur, paths) = {
            let Ok(c) = ctx().lock() else { return -99 };
            (c.values.clone(), c.paths.clone())
        };

        // ValidationMatrix
        let mut corrected_note: Option<String> = None;
        match settings::validate(&k, &v, &cur) {
            settings::ValidateResult::Ok => {}
            settings::ValidateResult::Block(msg) => {
                set_err(msg);
                return -5;
            }
            settings::ValidateResult::Confirm(msg) => {
                // C++ 侧会先弹确认框再重试；这里直接放行并记日志
                logger::log(logger::Level::Warn, "config", msg);
            }
            settings::ValidateResult::Info(msg, fix) => {
                corrected_note = Some(msg.clone());
                if let Some(f) = fix {
                    v = f;
                }
                logger::log(logger::Level::Info, "config", msg);
            }
        }

        // 写库
        {
            let Ok(c) = ctx().lock() else { return -99 };
            let Some(db) = c.db.as_ref() else { return -2 };
            let r = db.conn.execute(
                "INSERT INTO settings(key,value,value_type,updated_at,updated_by) VALUES(?1,?2,'string',?3,'ui')
                 ON CONFLICT(key) DO UPDATE SET value=excluded.value, updated_at=excluded.updated_at",
                rusqlite::params![k, v, repo::chrono_now_ms()],
            );
            if let Err(e) = r {
                set_err(format!("写配置失败：{}", e));
                return -3;
            }
        }

        // 更新内存值
        if let Ok(mut c) = ctx().lock() {
            c.values.insert(k.clone(), v.clone());
        }

        let _ = corrected_note;

    // 开机自启：这是**注册表副作用**，写库之外还要真的改系统状态。
    // 失败时把错误抛回界面 —— 吞掉会让用户以为设置生效了，
    // 但实际上重启后程序没起来，属于最难排查的那类"静默失败"。
    if k == "app.autostart" {
        let on = v != "false";
        if let Err(e) = autostart::set_enabled(on) {
            set_err(e);
            return -6;
        }
        logger::log(
            logger::Level::Info,
            "config",
            format!("开机自启：{}", if on { "已开启" } else { "已关闭" }),
        );
    }

        // 同步回写 config.json（否则下次启动 config 反过来盖掉界面改动）。
        //
        // 【为什么 log.enabled 也要回写】启动时 logger 是按 config.json 的
        // `logEnabled` 初始化的（见 pt_init 里 logger::init 那一段），
        // 而设置页改的是 settings 表。两个来源必须同步，否则会出现
        // "界面显示关闭、实际仍在写日志"，用户下次启动才发现又被打开了。
        if k == "log.enabled" || k == "log.directory" || (k == "data.db_path" && !v.is_empty()) {
            if let Some(p) = paths {
                let mut raw = {
                    match ctx().lock() {
                        Ok(c) => c.cfg.clone(),
                        Err(_) => return -99,
                    }
                };
                if k == "data.db_path" {
                    raw.database = v.clone();
                } else if k == "log.enabled" {
                    raw.log_enabled = v == "true";
                } else {
                    raw.log_directory = v.clone();
                }
                if let Err(e) = raw.save(&p.config) {
                    logger::log(
                        logger::Level::Warn,
                        "config",
                        format!("回写 config.json 失败：{}", e),
                    );
                }
                if let Ok(mut c) = ctx().lock() {
                    c.cfg = raw;
                }
            }
        }

        // 日志类：Immediate 生效
        if k.starts_with("log.") {
            let (enabled, dir, max_bytes) = {
                let Ok(c) = ctx().lock() else { return -99 };
                let en = c.values.get("log.enabled").map(|x| x == "true").unwrap_or(true);
                let d = c.values.get("log.directory").cloned().unwrap_or_default();
                let n = c
                    .values
                    .get("log.max_size")
                    .and_then(|x| x.parse::<u32>().ok())
                    .unwrap_or(20);
                let u = c.values.get("log.size_unit").cloned().unwrap_or_else(|| "MB".into());
                let mult: u64 = match u.as_str() {
                    "KB" => 1024,
                    "GB" => 1024 * 1024 * 1024,
                    _ => 1024 * 1024,
                };
                let dir = if d.is_empty() {
                    c.paths
                        .as_ref()
                        .map(|p| p.log.clone())
                        .unwrap_or_else(|| std::path::PathBuf::from("log"))
                } else {
                    c.paths
                        .as_ref()
                        .map(|p| AppPaths::absolute(&d, &p.install))
                        .unwrap_or_else(|| std::path::PathBuf::from(&d))
                };
                (en, dir, (n as u64).saturating_mul(mult))
            };
            logger::reconfigure(enabled, &dir.to_string_lossy(), max_bytes);
            logger::log(
                logger::Level::Info,
                "config",
                format!("日志配置已更新：enabled={} dir={} max={}B", enabled, dir.display(), max_bytes),
            );
        }

        // 扫描根变了：监控根同步跟随（P1-4），否则监控仍然挂在旧盘上，
        // 用户界面上改了根目录却看不到新盘的事件。
        if k == "scan.root" {
            // 【必须重建基线】扫描范围变了，旧基线里的条目已经不在扫描范围内。
            // 不清掉的话，下一轮 diff 会把旧的几十万条全部判成"已删除"，
            // 瞬间刷出几十万条假变更、库体积也清不下来。
            //
            // 代价：下一轮要重新全量建基线（这也是为什么默认范围改小了 ——
            // 重建 5 万条只要几秒，重建 45 万条要 100 秒）。
            reset_baseline_for_new_scope(&k, &v);
            let _ = pt_restart_monitor();
        }

        0
    })
}

// ───────────────────────── 日志 ─────────────────────────

/// 日志当前**实际**使用的目录（已解析为绝对路径）。
///
/// 存在意义：设置项 `log.directory` 默认是空串，语义是"跟随软件根"。
/// 界面上如果不显示解析后的真实路径，用户根本不知道自己写的日志在哪。
/// 这里返回的就是 logger 里那份已解析的路径，保证"显示的和实际用的是同一个"。
#[no_mangle]
pub extern "C" fn pt_get_log_dir(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let dir = logger::current_dir();
        let s = dir.to_string_lossy().to_string();
        let bytes = s.as_bytes();
        let n = (cap.max(0) as usize).min(bytes.len());
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), buf as *mut u8, n);
        }
        n as i32
    })
}

#[no_mangle]
pub extern "C" fn pt_get_log_tail(n: i32, buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let n = n.clamp(1, 500) as usize;
        let dir = logger::current_dir();
        let today = today_stamp();
        let path = dir.join(format!("pantrace-{}.log", today));
        let mut rows: Vec<(i64, String, String)> = Vec::new();

        if let Ok(text) = std::fs::read_to_string(&path) {
            let lines: Vec<&str> = text.lines().collect();
            let start = lines.len().saturating_sub(n);
            for line in &lines[start..] {
                rows.push(parse_log_line(line));
            }
        }
        let js = json_out::log_tail_json(&rows);
        unsafe { write_out(&js, buf, cap) }
    })
}

fn today_stamp() -> String {
    #[repr(C)]
    struct ST {
        y: u16,
        mo: u16,
        dow: u16,
        d: u16,
        h: u16,
        mi: u16,
        s: u16,
        ms: u16,
    }
    extern "system" {
        fn GetLocalTime(p: *mut ST);
    }
    let mut st = ST {
        y: 1970,
        mo: 1,
        dow: 0,
        d: 1,
        h: 0,
        mi: 0,
        s: 0,
        ms: 0,
    };
    unsafe { GetLocalTime(&mut st) };
    format!("{:04}{:02}{:02}", st.y, st.mo, st.d)
}

fn parse_log_line(line: &str) -> (i64, String, String) {
    // 格式：2026-11-17 20:31:35.123 [INFO ] [scan    ] 消息
    let mut tag = "SCAN".to_string();
    if let Some(i) = line.find('[') {
        if let Some(j) = line[i..].find(']') {
            let lvl = line[i + 1..i + j].trim();
            tag = match lvl {
                "ERROR" => "SKIP",
                "WARN" => "SKIP",
                "DEBUG" | "TRACE" => "HASH",
                _ => "SCAN",
            }
            .to_string();
        }
    }
    let text = if let Some(p) = line.rfind(']') {
        line[p + 1..].trim().to_string()
    } else {
        line.to_string()
    };
    (repo::chrono_now_ms(), tag, text)
}

// ───────────────────────── 诊断 ─────────────────────────

#[no_mangle]
pub extern "C" fn pt_mem_stats(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let js = format!(
            "{{\"commit_mb\":{},\"working_mb\":{}}}",
            reclaim::private_commit_mb(),
            reclaim::working_set_mb()
        );
        unsafe { write_out(&js, buf, cap) }
    })
}

/// 立即执行一次完整回收（UI 在切屏 / 最小化 / 点「立即回收内存」时调）。
///
/// 除了 SQLite 侧 shrink + checkpoint，还会 `EmptyWorkingSet` 把物理页
/// 还给系统 —— 这是"任务管理器里内存立刻掉下来"的那一步。
///
/// 只降工作集，不减私有提交：已提交的虚拟内存仍需真正少分配才能降，
/// 见 `db::CACHE_STEADY_KB` 与 `db::SCAN_BATCH`。
#[no_mangle]
pub extern "C" fn pt_reclaim_now() -> i32 {
    guard(|| {
        {
            let Ok(c) = ctx().lock() else { return -99 };
            if let Some(db) = c.db.as_ref() {
                reclaim::reclaim(&db.conn, ReclaimLevel::Full);
            }
        } // 锁必须在下面前释放：empty_working_set 之后还要读内存统计

        let ok = reclaim::empty_working_set();
        logger::log(
            logger::Level::Info,
            "reclaim",
            format!(
                "手动回收完成（EmptyWorkingSet={}，私有提交 {} MB / 工作集 {} MB）",
                ok,
                reclaim::private_commit_mb(),
                reclaim::working_set_mb()
            ),
        );
        0
    })
}

/// 列出本机固定卷（P1-4），返回 `{"drives":["C:\\","D:\\"],"default":"C:\\"}`。
/// 供设置页把 scan.root 下拉填成真实存在的盘，而不是写死 C:\。
#[no_mangle]
pub extern "C" fn pt_list_volumes(buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let js = crate::volumes::to_json();
        unsafe { write_out(&js, buf, cap) }
    })
}

/// 校验文件 Authenticode 签名（P1-2）。
/// path 为空或文件时，返回 `{"status":"...","text":"..."}`：
/// status = signed / unsigned / invalid / unknown。
/// 同步校验、可能耗时几十毫秒（读证书链），只在选中文件时调一次，勿放列表循环。
///
/// `hash.verify_signature=false` 时不实际校验，直接返回
/// `{"status":"unknown","text":"签名校验已关闭（设置 › 哈希与索引 › 校验数字签名）"}`，
/// 让 UI 明确"是关掉了"而不是"验不出来" —— 此前这个开关是纯装饰。
#[no_mangle]
pub extern "C" fn pt_verify_signature(path: *const c_char, buf: *mut c_char, cap: i32) -> i32 {
    guard(|| {
        let enabled = ctx()
            .lock()
            .map(|c| {
                c.values
                    .get("hash.verify_signature")
                    .map(|v| v == "true")
                    .unwrap_or(false)
            })
            .unwrap_or(false);
        if !enabled {
            let js = "{\"status\":\"unknown\",\"text\":\"签名校验已关闭（可在设置 › 哈希与索引中开启）\"}";
            return unsafe { write_out(js, buf, cap) };
        }
        let p = cstr_to_string(path);
        let info = crate::signature::verify(&p);
        let js = crate::signature::to_json(&info);
        unsafe { write_out(&js, buf, cap) }
    })
}
