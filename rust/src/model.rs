//! 核心数据结构

/// 扫描条目（内存中的一行）
#[derive(Debug, Clone)]
pub struct Entry {
    /// NTFS 文件索引（低 64 位 + 卷号折叠），SQLite 存 INTEGER
    pub file_id: i64,
    pub parent_id: i64,
    pub is_dir: bool,
    pub path: String,
    pub size: u64,
    pub mtime: i64, // Unix ms
    pub attrs: u32,
    pub state: EntryState,
    pub watched: bool,
    pub first_seen: i64,
    pub last_seen: i64,
    pub hash: Option<String>,
    pub hash_size: u64,
    pub hash_mtime: i64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EntryState {
    New,
    Stable,
    Changing,
    /// 扫描期间被修改，不参与本轮上报，但仍入库
    Unstable,
    /// 基线有、本轮无（墓碑保留 90 天）
    Missing,
}

impl EntryState {
    pub fn as_i32(self) -> i32 {
        match self {
            EntryState::New => 0,
            EntryState::Stable => 1,
            EntryState::Changing => 2,
            EntryState::Unstable => 3,
            EntryState::Missing => 4,
        }
    }
    pub fn from_i32(v: i32) -> Self {
        match v {
            0 => EntryState::New,
            2 => EntryState::Changing,
            3 => EntryState::Unstable,
            4 => EntryState::Missing,
            _ => EntryState::Stable,
        }
    }
}

/// 变更类型
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ChangeKind {
    Added,
    Modified,
    Deleted,
    Renamed,
}

impl ChangeKind {
    pub fn as_i32(self) -> i32 {
        match self {
            ChangeKind::Added => 1,
            ChangeKind::Modified => 2,
            ChangeKind::Deleted => 3,
            ChangeKind::Renamed => 4,
        }
    }
    pub fn from_i32(v: i32) -> Self {
        match v {
            1 => ChangeKind::Added,
            3 => ChangeKind::Deleted,
            4 => ChangeKind::Renamed,
            _ => ChangeKind::Modified,
        }
    }
    /// 渲染稿里的标签类名
    pub fn tag(self) -> &'static str {
        match self {
            ChangeKind::Added => "added",
            ChangeKind::Modified => "modified",
            ChangeKind::Deleted => "deleted",
            ChangeKind::Renamed => "renamed",
        }
    }
}

/// 一条变更记录（对应 `changes` 表）
#[derive(Debug, Clone)]
pub struct Change {
    pub id: i64,
    pub ts: i64,
    pub kind: ChangeKind,
    pub file_id: i64,
    pub path: String,
    pub old_path: Option<String>,
    pub size: u64,
    pub size_delta: Option<i64>,
    pub dir_key: i64,
    pub verdict: String,
    pub hash_ok: Option<bool>,
    pub rule_id: Option<i64>,
    pub source: String,
    /// 该行是否命中白名单（`watch_list`）。**仅内存字段，不落库**。
    ///
    /// 用途：控制台「白名单折叠」原本只有整批开关，用户想看被折叠的某一条
    /// 时必须整体关掉折叠。现在把 `hide_white=0` 拉全量时带上这个标记，
    /// 前端就能只放行用户点过的那些路径，其余照旧折叠。
    pub white_hit: bool,
    /// 变更**前**的内容 SHA-256（十六进制）。
    ///
    /// 差异预览靠它找回旧快照；为 None 表示没存（二进制文件、超大文件、
    /// 或快照功能关闭）。新增文件的 prev_hash 恒为 None。
    pub prev_hash: Option<String>,
}

/// 风险级别
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Risk {
    High,
    Mid,
    Low,
    Ignored,
}

impl Risk {
    pub fn as_str(self) -> &'static str {
        match self {
            Risk::High => "high",
            Risk::Mid => "mid",
            Risk::Low => "low",
            Risk::Ignored => "ignored",
        }
    }
}

/// 待复核卡片
#[derive(Debug, Clone)]
pub struct ReviewCard {
    pub id: String,
    pub risk: Risk,
    pub title: String,
    pub ts: i64,
    pub path: String,
    pub size: u64,
    pub entry_type: String,
    pub source: String,
    pub signed: bool,
    pub verdict: String,
}

/// 归档 / 折叠区的一行
#[derive(Debug, Clone)]
pub struct ArchiveRow {
    /// cyan / blue / line3
    pub dot: String,
    pub text: String,
    pub verdict: String,
    pub ts: i64,
}

/// 扫描统计（供 UI 显示）
#[derive(Debug, Clone, Default)]
pub struct ScanStats {
    pub entries: u64,
    pub unstable: u64,
    pub skipped: u64,
    pub hashed: u64,
    pub pct: i32,
    pub state: i32, // 0 idle / 1 running / 2 paused / 3 cancelled
    pub current_path: String,
    pub step_now: i32,
    pub step_total: i32,
    pub elapsed_ms: i64,
}

/// 通用列表行（监控名单 / 判定规则 / 归档 共用一套渲染）
#[derive(Debug, Clone, Default)]
pub struct ListRow {
    /// 行 id：名单/规则是数据库主键，归档是 changes.id
    pub id: i64,
    /// 主文本：名单=target，规则=pattern，归档=path
    pub a: String,
    /// 次文本：名单=reason，规则=verdict，归档=verdict
    pub b: String,
    /// 第三列：名单=created_at，规则=layer，归档=ts（字符串或时间戳）
    pub c: String,
    /// 启用状态：-1 = 不适用；0/1 = 规则开关
    pub enabled: i32,
}

/// 侧栏计数
#[derive(Debug, Clone, Default)]
pub struct NavCounts {
    pub review: i64,
    pub watchlist: i64,
    pub rules: i64,
    pub index_mb: i64,
    pub timeline: i64,
    /// 白名单条目数（`watch_list` 表真实行数，**不是**基线条目数）
    pub whitelist: i64,
    /// 近 7 天变更数（侧栏「统计报表」角标用）
    pub recent: i64,
}

/// 概览统计（9 时段序列）
#[derive(Debug, Clone, Default)]
pub struct Summary {
    pub add_series: [i32; 9],
    pub mod_series: [i32; 9],
    pub del_series: [i32; 9],
    pub prev_add: i64,
    pub prev_mod: i64,
    pub prev_del: i64,
    pub renamed: i64,
    pub review_total: i64,
    pub review_high: i64,
    pub review_mid: i64,
    pub status_baseline: i64,
    pub status_last_scan_ms: i64,
    pub status_last_scan_ts: i64,
    pub status_skipped_rounds: i64,
    pub status_next_scan_min: i64,
    /// 距下次定时扫描剩余秒数。`-1` = 定时扫描已关闭。
    ///
    /// 这是 UI 状态栏"下次扫描 mm:ss"的数据源 ——
    /// 此前 C++ 侧是写死的字符串（`"下次扫描 02:41"`），不是真实倒计时。
    pub status_next_scan_sec: i64,
    /// 调度器累计自动触发的扫描次数（诊断用）
    pub status_auto_scan_count: i64,
    /// 调度器里还没被消费的监控事件数（诊断用）
    pub status_pending_events: i64,
    /// 哈希库：已计算哈希的条目数（真实查询 `baseline.hash`）
    pub status_hash_count: i64,
    /// 哈希库：已计算哈希的文件字节总量
    pub status_hash_bytes: i64,
    /// 白名单条目数（`watch_list` 真实行数）
    pub status_whitelist: i64,
}

/// 文件详情（屏 01 检查器）
#[derive(Debug, Clone)]
pub struct FileDetail {
    pub file_id: i64,
    pub path: String,
    pub name: String,
    pub size: u64,
    pub size_delta: i64,
    pub mtime: i64,
    /// 首次纳入基线的时间（Unix ms）；0 = 未知
    pub first_seen: i64,
    pub attrs: u32,
    pub entry_type: String,
    pub watched: bool,
    pub hash_value: String,
    pub hash_ok: bool,
    pub hash_algo: String,
    pub hash_size: u64,
    pub hash_mtime: i64,
    pub timeline: Vec<(i64, String, String)>,
    pub verdict: String,
    pub reason: String,
}
