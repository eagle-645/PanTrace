//! 日志（《开发指引》规范 4）
//!
//! - 目录 `<软件根>\log`，文件名 `pantrace-yyyyMMdd.log`，按天滚动
//! - UTF-8 无 BOM
//! - 格式：`2026-11-17 20:31:35.123 [INFO ] [scan    ] 消息`
//! - **容量上限是目录总量**，超限按日期删最旧文件，当天文件永不删
//! - 1024 进制（1M = 1024K = 1048576 B）
//! - 异步写（独立线程 + 有界队列），**绝不在扫描线程同步 fsync**

use std::fs::{File, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{sync_channel, Receiver, SyncSender, TrySendError};
use std::sync::{Mutex, OnceLock};
use std::time::Duration;

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    Error = 0,
    Warn = 1,
    Info = 2,
    Debug = 3,
    Trace = 4,
}

impl Level {
    fn tag(self) -> &'static str {
        match self {
            Level::Error => "ERROR",
            Level::Warn => "WARN ",
            Level::Info => "INFO ",
            Level::Debug => "DEBUG",
            Level::Trace => "TRACE",
        }
    }
    pub fn parse(s: &str) -> Level {
        match s.trim().to_uppercase().as_str() {
            "ERROR" => Level::Error,
            "WARN" | "WARNING" => Level::Warn,
            "DEBUG" => Level::Debug,
            "TRACE" => Level::Trace,
            _ => Level::Info,
        }
    }
}

struct Record {
    level: Level,
    module: &'static str,
    msg: String,
}

struct Config {
    enabled: bool,
    dir: PathBuf,
    max_bytes: u64,
}

struct Inner {
    cfg: Mutex<Config>,
    tx: SyncSender<Record>,
    /// 当前写入的文件日期（yyyymmdd）
    cur_date: AtomicU64,
    /// 目录总字节数（近似，定期校正）
    total_bytes: AtomicU64,
    /// 因队列满丢弃的低级别条数
    dropped: AtomicU64,
    /// 达到多少个 Error 后强制落盘
    hard: AtomicBool,
}

static LOGGER: OnceLock<Inner> = OnceLock::new();

/// 初始化日志系统。重复调用安全（只生效第一次）。
pub fn init(dir: &Path, enabled: bool, max_bytes: u64) {
    let _ = std::fs::create_dir_all(dir);
    let total = dir_size(dir);
    // channel 容量从 2000 降到 256：每条 Record 约 200 B，2000 条预分配约 400 KB
    // （sync_channel 会一次性分配全部槽位）。256 条约 50 KB，仍远大于
    // "写入线程跟不上"时需要的缓冲深度 —— 真正积压时是 try_send 失败即丢弃
    // （见 log() 的 TrySendError::Full 分支），不会阻塞调用方。
    let (tx, rx) = sync_channel::<Record>(256);

    let inner = Inner {
        cfg: Mutex::new(Config {
            enabled,
            dir: dir.to_path_buf(),
            max_bytes,
        }),
        tx,
        cur_date: AtomicU64::new(0),
        total_bytes: AtomicU64::new(total),
        dropped: AtomicU64::new(0),
        hard: AtomicBool::new(false),
    };
    if LOGGER.set(inner).is_err() {
        return;
    }
    // 写线程
    std::thread::Builder::new()
        .name("pt-log".into()).stack_size(256 * 1024)
        .spawn(move || writer_loop(rx))
        .ok();
}

/// 动态改配置（设置页 Immediate 生效）
pub fn reconfigure(enabled: bool, dir: &str, max_bytes: u64) {
    if let Some(l) = LOGGER.get() {
        if let Ok(mut c) = l.cfg.lock() {
            if c.dir != Path::new(dir) {
                let _ = std::fs::create_dir_all(dir);
                l.total_bytes.store(dir_size(Path::new(dir)), Ordering::Relaxed);
                l.cur_date.store(0, Ordering::Relaxed); // 强制换文件句柄
            }
            c.enabled = enabled;
            c.dir = PathBuf::from(dir);
            c.max_bytes = max_bytes;
        }
    }
}

pub fn enabled() -> bool {
    LOGGER
        .get()
        .and_then(|l| l.cfg.lock().ok().map(|c| c.enabled))
        .unwrap_or(false)
}

/// 记录一条日志（非阻塞）
pub fn log(level: Level, module: &'static str, msg: impl Into<String>) {
    let Some(l) = LOGGER.get() else { return };
    // 关闭日志时**仍然放行 Error**：
    // 用户关掉日志是为了减少无谓写入（正常运行时 INFO 量很大），
    // 但真出故障了没有任何线索反而更难排查。所以"关"= 只记错误，
    // 不是"完全静默"。Warn 及以下一律丢弃。
    if !enabled() && level != Level::Error {
        return;
    }
    let rec = Record {
        level,
        module,
        msg: msg.into(),
    };
    match l.tx.try_send(rec) {
        Ok(_) => {}
        Err(TrySendError::Full(rec)) => {
            // 队列满：只保 Error/Warn，其余丢弃
            if rec.level <= Level::Warn {
                let _ = l.tx.send(rec);
            } else {
                l.dropped.fetch_add(1, Ordering::Relaxed);
            }
        }
        Err(TrySendError::Disconnected(_)) => {}
    }
}

macro_rules! log_info {
    ($m:expr, $($arg:tt)*) => { $crate::logger::log($crate::logger::Level::Info, $m, format!($($arg)*)) };
}
macro_rules! log_warn {
    ($m:expr, $($arg:tt)*) => { $crate::logger::log($crate::logger::Level::Warn, $m, format!($($arg)*)) };
}
macro_rules! log_error {
    ($m:expr, $($arg:tt)*) => { $crate::logger::log($crate::logger::Level::Error, $m, format!($($arg)*)) };
}
pub(crate) use {log_error, log_info, log_warn};

/// 退出前刷盘（超时 2 秒放弃）
pub fn flush_and_stop() {
    if let Some(l) = LOGGER.get() {
        // 发送一个哨兵式的空记录不可靠，直接给一小段等待让队列排空
        for _ in 0..20 {
            if l.tx.try_send(Record {
                level: Level::Trace,
                module: "log",
                msg: String::new(),
            }).is_err() {
                break;
            }
            std::thread::sleep(Duration::from_millis(50));
        }
    }
}

fn writer_loop(rx: Receiver<Record>) {
    let mut file: Option<File> = None;
    let mut cur_date: u64 = 0;
    let mut buf = String::with_capacity(8192);
    let mut since_audit = 0u32;

    loop {
        match rx.recv_timeout(Duration::from_millis(1000)) {
            Ok(rec) => {
                if rec.msg.is_empty() {
                    // flush 信号
                    if let Some(f) = file.as_mut() {
                        let _ = f.flush();
                    }
                    continue;
                }
                append_line(&mut buf, rec);
                // 64 条或 1 秒 flush
                if buf.len() >= 4096 {
                    commit(&mut file, &mut cur_date, &mut buf, &mut since_audit);
                }
            }
            Err(std::sync::mpsc::RecvTimeoutError::Timeout) => {
                commit(&mut file, &mut cur_date, &mut buf, &mut since_audit);
            }
            Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => {
                commit(&mut file, &mut cur_date, &mut buf, &mut since_audit);
                break;
            }
        }
    }
}

fn commit(file: &mut Option<File>, cur_date: &mut u64, buf: &mut String, since_audit: &mut u32) {
    if buf.is_empty() {
        return;
    }
    let Some(l) = LOGGER.get() else { return };
    let (dir, max_bytes) = match l.cfg.lock() {
        Ok(c) => (c.dir.clone(), c.max_bytes),
        Err(_) => return,
    };

    let today = today_key();
    if *cur_date != today || file.is_none() {
        *file = open_today(&dir, today);
        *cur_date = today;
    }
    if let Some(f) = file.as_mut() {
        if f.write_all(buf.as_bytes()).is_ok() {
            let _ = f.flush();
            l.total_bytes
                .fetch_add(buf.len() as u64, Ordering::Relaxed);
        }
    }
    buf.clear();

    *since_audit += 1;
    // 每 100 次校正一次 + 检查容量
    if *since_audit % 100 == 0 || l.total_bytes.load(Ordering::Relaxed) > max_bytes {
        let real = dir_size(&dir);
        l.total_bytes.store(real, Ordering::Relaxed);
        if real > max_bytes {
            enforce_limit(&dir, max_bytes, today);
            let after = dir_size(&dir);
            l.total_bytes.store(after, Ordering::Relaxed);
        }
    }
}

fn open_today(dir: &Path, date: u64) -> Option<File> {
    let name = format!("pantrace-{}.log", date);
    let path = dir.join(name);
    OpenOptions::new().create(true).append(true).open(path).ok()
}

/// 超限策略：按日期升序删最旧，删到 < 上限 90%，当天永不删
fn enforce_limit(dir: &Path, max_bytes: u64, today: u64) {
    let mut files: Vec<(u64, PathBuf, u64)> = Vec::new();
    let Ok(rd) = std::fs::read_dir(dir) else { return };
    for e in rd.flatten() {
        let p = e.path();
        let Some(name) = p.file_name().and_then(|s| s.to_str()) else { continue };
        if !name.starts_with("pantrace-") || !name.ends_with(".log") {
            continue;
        }
        let date: u64 = name
            .trim_start_matches("pantrace-")
            .trim_end_matches(".log")
            .parse()
            .unwrap_or(0);
        if date == today {
            continue; // 当天绝不删
        }
        let len = e.metadata().map(|m| m.len()).unwrap_or(0);
        files.push((date, p, len));
    }
    files.sort_by_key(|x| x.0); // 最旧在前
    let mut total: u64 = files.iter().map(|x| x.2).sum();
    let target = max_bytes / 10 * 9;
    for (_, p, len) in files {
        if total <= target {
            break;
        }
        if std::fs::remove_file(&p).is_ok() {
            total = total.saturating_sub(len);
        }
    }
}

fn dir_size(dir: &Path) -> u64 {
    let Ok(rd) = std::fs::read_dir(dir) else { return 0 };
    rd.flatten()
        .filter_map(|e| e.metadata().ok())
        .filter(|m| m.is_file())
        .map(|m| m.len())
        .sum()
}

fn append_line(buf: &mut String, rec: Record) {
    let (y, mo, d, h, mi, s, ms) = local_time_parts();
    buf.push_str(&format!(
        "{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03} [{}] [{:<8}] {}\r\n",
        y, mo, d, h, mi, s, ms, rec.level.tag(), rec.module, rec.msg
    ));
}

fn today_key() -> u64 {
    let (y, m, d, _, _, _, _) = local_time_parts();
    (y as u64) * 10000 + (m as u64) * 100 + d as u64
}

#[repr(C)]
struct SYSTEMTIME {
    wYear: u16,
    wMonth: u16,
    wDayOfWeek: u16,
    wDay: u16,
    wHour: u16,
    wMinute: u16,
    wSecond: u16,
    wMilliseconds: u16,
}

extern "system" {
    fn GetLocalTime(lpSystemTime: *mut SYSTEMTIME);
}

fn local_time_parts() -> (u16, u16, u16, u16, u16, u16, u16) {
    let mut st = SYSTEMTIME {
        wYear: 1970,
        wMonth: 1,
        wDayOfWeek: 0,
        wDay: 1,
        wHour: 0,
        wMinute: 0,
        wSecond: 0,
        wMilliseconds: 0,
    };
    unsafe { GetLocalTime(&mut st) };
    (
        st.wYear,
        st.wMonth,
        st.wDay,
        st.wHour,
        st.wMinute,
        st.wSecond,
        st.wMilliseconds,
    )
}

/// 供 FFI：当前日志目录
pub fn current_dir() -> PathBuf {
    LOGGER
        .get()
        .and_then(|l| l.cfg.lock().ok().map(|c| c.dir.clone()))
        .unwrap_or_default()
}

/// 供 FFI：当前目录总字节
pub fn current_usage() -> u64 {
    let dir = current_dir();
    dir_size(&dir)
}
