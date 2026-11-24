//! 文件监控（ReadDirectoryChangesW）
//!
//! 三个必须处理的坑（《Rust后端开发指引》§3.4.2）：
//! 1. **缓冲区溢出 → 事件永久丢失**：必须触发一次全量重扫，不能假装没发生
//! 2. **重命名是两条记录**：150 ms 窗口配对，超时退化成「删除 + 新增」
//! 3. **根目录被删/卷卸载**：区分可恢复与不可恢复，**绝不 spin 重试**

use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use crate::win32::*;
use crate::{log_info, log_warn};

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum EventKind {
    Added,
    Modified,
    Removed,
    Renamed,
    /// 缓冲区溢出，调用方应安排全量重扫
    Overflow,
    /// 不可恢复错误，监控已停止
    Fatal,
}

#[derive(Debug, Clone)]
pub struct MonitorEvent {
    pub kind: EventKind,
    pub path: String,
    pub old_path: Option<String>,
    pub ts: i64,
}

fn now_ms() -> i64 {
    #[link(name = "kernel32")]
    extern "system" {
        fn GetSystemTimeAsFileTime(lpSystemTimeAsFileTime: *mut u64);
    }
    let mut ft: u64 = 0;
    unsafe { GetSystemTimeAsFileTime(&mut ft) };
    const EPOCH_DIFF: u64 = 116_444_736_000_000_000;
    if ft < EPOCH_DIFF {
        0
    } else {
        ((ft - EPOCH_DIFF) / 10_000) as i64
    }
}

/// 监控句柄包装，供 `CancelIoEx` 打断阻塞读
pub struct DirWatcher {
    handle: HANDLE,
}

// HANDLE 是裸指针，跨线程传递需要显式声明安全
unsafe impl Send for DirWatcher {}
unsafe impl Sync for DirWatcher {}

impl DirWatcher {
    /// 打开目录用于监控。必须带 `FILE_FLAG_BACKUP_SEMANTICS`，否则开目录直接 ACCESS_DENIED。
    pub fn open(root: &str) -> Result<Self, String> {
        let w = wide(&extended_path(root));
        let h = unsafe {
            CreateFileW(
                w.as_ptr(),
                FILE_LIST_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                std::ptr::null_mut(),
                OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
                std::ptr::null_mut(),
            )
        };
        if h.is_null() || h == INVALID_HANDLE_VALUE {
            return Err(format!("无法监控目录 {}（可能无权限）", root));
        }
        Ok(DirWatcher { handle: h })
    }

    /// 打断阻塞中的 `ReadDirectoryChangesW`。
    /// **`pt_shutdown` 必须先调这个，否则关不掉**（这是这类程序最常见的退出 bug）。
    pub fn cancel(&self) {
        unsafe {
            CancelIoEx(self.handle, std::ptr::null_mut());
        }
    }

    /// 阻塞等待一批事件（约 64 KB / 200 条）
    pub fn read_batch(&self, base_dir: &str) -> Result<Vec<MonitorEvent>, String> {
        const BUF: usize = 64 * 1024;
        let mut buf = vec![0u8; BUF];
        let mut returned: u32 = 0;

        let ok = unsafe {
            ReadDirectoryChangesW(
                self.handle,
                buf.as_mut_ptr() as *mut c_void,
                BUF as u32,
                1, // 递归
                FILE_NOTIFY_CHANGE_FILE_NAME
                    | FILE_NOTIFY_CHANGE_DIR_NAME
                    | FILE_NOTIFY_CHANGE_SIZE
                    | FILE_NOTIFY_CHANGE_LAST_WRITE
                    | FILE_NOTIFY_CHANGE_CREATION,
                &mut returned,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        };

        if ok == 0 {
            // 被打断（cancel）或不可恢复错误
            return Err("monitor_stopped".into());
        }
        if returned == 0 {
            // 成功但无数据 = **缓冲区溢出，中间事件永久丢失**
            return Ok(vec![MonitorEvent {
                kind: EventKind::Overflow,
                path: base_dir.to_string(),
                old_path: None,
                ts: now_ms(),
            }]);
        }

        let mut out = Vec::new();
        let mut off = 0usize;
        loop {
            if off + 12 > returned as usize {
                break;
            }
            let base = unsafe { buf.as_ptr().add(off) };
            let next = unsafe { *(base as *const u32) } as usize;
            let action = unsafe { *(base.add(4) as *const u32) };
            let name_len = unsafe { *(base.add(8) as *const u32) } as usize;
            let nptr = unsafe { base.add(12) as *const u16 };
            let name = unsafe { utf16_ptr_to_string(nptr, name_len as u32) };
            let full = if base_dir.ends_with('\\') {
                format!("{}{}", base_dir, name)
            } else {
                format!("{}\\{}", base_dir, name)
            };
            let ts = now_ms();

            let kind = match action {
                FILE_ACTION_ADDED => Some(EventKind::Added),
                FILE_ACTION_REMOVED => Some(EventKind::Removed),
                FILE_ACTION_MODIFIED => Some(EventKind::Modified),
                _ => None,
            };
            if let Some(k) = kind {
                out.push(MonitorEvent {
                    kind: k,
                    path: full,
                    old_path: None,
                    ts,
                });
            } else if action == FILE_ACTION_RENAMED_OLD_NAME || action == FILE_ACTION_RENAMED_NEW_NAME
            {
                out.push(MonitorEvent {
                    kind: EventKind::Renamed,
                    path: full,
                    // 用 old_path 承载"旧/新"标记，配对在 pair_renames 里做
                    old_path: Some(if action == FILE_ACTION_RENAMED_OLD_NAME {
                        "OLD".into()
                    } else {
                        "NEW".into()
                    }),
                    ts,
                });
            }

            if next == 0 {
                break;
            }
            off += next;
        }
        Ok(out)
    }
}

impl Drop for DirWatcher {
    fn drop(&mut self) {
        unsafe {
            if !self.handle.is_null() && self.handle != INVALID_HANDLE_VALUE {
                CloseHandle(self.handle);
            }
        }
    }
}

/// 重命名配对缓冲（跨批次保留，150 ms 窗口）
pub struct RenamePairer {
    pending: Option<(i64, String)>, // (ts, old_path)
}

impl RenamePairer {
    pub fn new() -> Self {
        RenamePairer { pending: None }
    }

    /// 输入原始事件流，输出配对后的事件流
    pub fn feed(&mut self, events: Vec<MonitorEvent>) -> Vec<MonitorEvent> {
        const WINDOW_MS: i64 = 150;
        let mut out = Vec::with_capacity(events.len());
        for ev in events {
            match (&ev.kind, ev.old_path.as_deref()) {
                (EventKind::Renamed, Some("OLD")) => {
                    // 上一个 pending 超时就吐成删除
                    if let Some((ts, p)) = self.pending.take() {
                        if ev.ts - ts > WINDOW_MS {
                            out.push(MonitorEvent {
                                kind: EventKind::Removed,
                                path: p,
                                old_path: None,
                                ts,
                            });
                        }
                    }
                    self.pending = Some((ev.ts, ev.path.clone()));
                }
                (EventKind::Renamed, Some("NEW")) => {
                    if let Some((ts, old)) = self.pending.take() {
                        if ev.ts - ts <= WINDOW_MS {
                            out.push(MonitorEvent {
                                kind: EventKind::Renamed,
                                path: ev.path.clone(),
                                old_path: Some(old),
                                ts: ev.ts,
                            });
                        } else {
                            // 超时：旧名删除 + 新名新增
                            out.push(MonitorEvent {
                                kind: EventKind::Removed,
                                path: old,
                                old_path: None,
                                ts,
                            });
                            out.push(MonitorEvent {
                                kind: EventKind::Added,
                                path: ev.path.clone(),
                                old_path: None,
                                ts: ev.ts,
                            });
                        }
                    } else {
                        out.push(MonitorEvent {
                            kind: EventKind::Added,
                            path: ev.path.clone(),
                            old_path: None,
                            ts: ev.ts,
                        });
                    }
                }
                _ => out.push(ev),
            }
        }
        out
    }

    /// 超时冲刷（主循环每 200 ms 调一次）
    pub fn flush_stale(&mut self, now: i64) -> Option<MonitorEvent> {
        const WINDOW_MS: i64 = 150;
        // 先判断是否超时，再 take，避免同时不可变与可变借用
        let stale = match self.pending.as_ref() {
            Some((ts, _)) => now - *ts > WINDOW_MS,
            None => return None,
        };
        if !stale {
            return None;
        }
        let (ts0, path) = self.pending.take()?;
        Some(MonitorEvent {
            kind: EventKind::Removed,
            path,
            old_path: None,
            ts: ts0,
        })
    }
}

impl Default for RenamePairer {
    fn default() -> Self {
        Self::new()
    }
}

/// 后台监控循环。事件通过 `on_event` 回调交给上层。
///
/// `roots` 支持**多个目录**（每个都独立挂一个 `ReadDirectoryChangesW`），
/// 与 `scan.root` 的多路径语义保持一致。任一目录挂载失败只记 WARN 并跳过，
/// 不会让整个监控停掉 —— 用户配的某个目录不存在时，其它目录仍要能监控。
///
/// 返回后表示监控已停止（`stop` 被置位或所有 watcher 都挂了）。
pub fn run_monitor<F>(roots: &str, stop: Arc<AtomicBool>, mut on_event: F)
where
    F: FnMut(MonitorEvent) + Send + 'static,
{
    // 拆多路径（换行分隔），与 scan.rs 的解析保持一致
    let dirs: Vec<String> = roots
        .lines()
        .map(|s| s.trim().replace('/', "\\"))
        .filter(|s| !s.is_empty())
        .collect();
    let dirs = if dirs.is_empty() {
        vec!["C:\\".to_string()]
    } else {
        dirs
    };

    // 逐个挂监控，失败的跳过（不中断其它目录）
    let mut watchers: Vec<(String, DirWatcher, usize, Arc<AtomicBool>)> = Vec::new();
    for d in &dirs {
        match DirWatcher::open(d) {
            Ok(w) => {
                let raw = w.handle as usize;
                let ct = Arc::new(AtomicBool::new(false));
                log_info!("monitor", "开始监控 {}", d);
                watchers.push((d.clone(), w, raw, ct));
            }
            Err(e) => {
                log_warn!("monitor", "{}（该目录不监控，其它继续）", e);
            }
        }
    }
    if watchers.is_empty() {
        on_event(MonitorEvent {
            kind: EventKind::Fatal,
            path: dirs.first().cloned().unwrap_or_default(),
            old_path: None,
            ts: now_ms(),
        });
        return;
    }
    let multi = watchers.len() > 1;

    // 每个 watcher 配一个"收到 stop 就 CancelIoEx"的守卫线程，
    // 否则 read_batch 会永远阻塞在 ReadDirectoryChangesW 上。
    for (_, _, raw_handle, ct) in &watchers {
        let stop_for_cancel = stop.clone();
        let ct = ct.clone();
        let raw = *raw_handle;
        std::thread::Builder::new()
            .name("pt-mon-cancel".into())
            .spawn(move || loop {
                if stop_for_cancel.load(Ordering::Relaxed) || ct.load(Ordering::Relaxed) {
                    unsafe {
                        CancelIoEx(raw as HANDLE, std::ptr::null_mut());
                    }
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(100));
            })
            .ok();
    }

    // 每个目录一个读线程：ReadDirectoryChangesW 是阻塞的，
    // 单线程轮流读会让其它目录的事件延迟到当前目录超时后才被看到。
    //
    // 回调要跨线程共享，用 Arc<Mutex<F>> 包一层（回调本身很短，
    // 只在往调度器的原子量里写一下，锁竞争可以忽略）。
    let cb = Arc::new(std::sync::Mutex::new(on_event));
    let mut handles = Vec::new();
    for (root, watcher, _, _ct) in watchers {
        let stop2 = stop.clone();
        let cb2 = cb.clone();
        let h = std::thread::Builder::new()
            .name("pt-mon-read".into())
            .spawn(move || {
                let mut pairer = RenamePairer::new();
                let watcher = watcher;
                // 统一的回调入口：拿锁 → 调一次
                macro_rules! emit {
                    ($ev:expr) => {{
                        if let Ok(mut f) = cb2.lock() {
                            (*f)($ev);
                        }
                    }};
                }
                loop {
                    if stop2.load(Ordering::Relaxed) {
                        break;
                    }
                    match watcher.read_batch(&root) {
                        Ok(raw) => {
                            let paired = pairer.feed(raw);
                            for ev in paired {
                                if ev.kind == EventKind::Overflow {
                                    log_warn!("monitor", "缓冲区溢出，事件可能丢失，将触发重扫");
                                }
                                emit!(ev);
                            }
                            if let Some(ev) = pairer.flush_stale(now_ms()) {
                                emit!(ev);
                            }
                        }
                        Err(e) => {
                            if stop2.load(Ordering::Relaxed) {
                                break;
                            }
                            log_warn!("monitor", "读取失败（{}）：{}", root, e);
                            emit!(MonitorEvent {
                                kind: EventKind::Fatal,
                                path: root.clone(),
                                old_path: None,
                                ts: now_ms(),
                            });
                            break;
                        }
                    }
                }
            })
            .ok();
        if let Some(h) = h {
            handles.push(h);
        }
    }

    // 等所有读线程退出（stop 被置位后会各自 CancelIoEx 并返回）
    for h in handles {
        let _ = h.join();
    }
    log_info!(
        "monitor",
        "监控已停止{}",
        if multi { "（多目录）" } else { "" }
    );
}

/// 单目录监控循环（保留给需要精确控制单个目录的场景）。
///
/// 这是旧实现的完整保留版本，`run_monitor` 现在走多目录路径。
/// 单目录语义下它与 `run_monitor` 行为一致。
#[allow(dead_code)]
pub fn run_monitor_single<F>(root: &str, stop: Arc<AtomicBool>, mut on_event: F)
where
    F: FnMut(MonitorEvent),
{
    let watcher = match DirWatcher::open(root) {
        Ok(w) => w,
        Err(e) => {
            log_warn!("monitor", "{}", e);
            on_event(MonitorEvent {
                kind: EventKind::Fatal,
                path: root.to_string(),
                old_path: None,
                ts: now_ms(),
            });
            return;
        }
    };

    // 独立线程负责"收到 stop 就 CancelIoEx"，否则这里会永远阻塞
    let cancel_target = Arc::new(AtomicBool::new(false));
    let ct = cancel_target.clone();

    log_info!("monitor", "开始监控 {}", root);
    let mut pairer = RenamePairer::new();
    // 裸指针不能跨线程，转成 usize 传递（句柄值本身是进程内唯一地址）
    let raw_handle = watcher.handle as usize;

    // 用一个守卫线程轮询 stop，然后打断 IO
    let stop_for_cancel = stop.clone();
    std::thread::Builder::new()
        .name("pt-mon-cancel".into()).stack_size(256 * 1024)
        .spawn(move || loop {
            if stop_for_cancel.load(Ordering::Relaxed) || ct.load(Ordering::Relaxed) {
                let h = raw_handle as HANDLE;
                unsafe {
                    CancelIoEx(h, std::ptr::null_mut());
                }
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(100));
        })
        .ok();

    loop {
        if stop.load(Ordering::Relaxed) {
            break;
        }
        match watcher.read_batch(root) {
            Ok(raw) => {
                let paired = pairer.feed(raw);
                for ev in paired {
                    if ev.kind == EventKind::Overflow {
                        log_warn!("monitor", "缓冲区溢出，事件可能丢失，将触发重扫");
                    }
                    on_event(ev);
                }
                if let Some(ev) = pairer.flush_stale(now_ms()) {
                    on_event(ev);
                }
            }
            Err(e) => {
                if stop.load(Ordering::Relaxed) {
                    break;
                }
                log_warn!("monitor", "读取失败：{}", e);
                on_event(MonitorEvent {
                    kind: EventKind::Fatal,
                    path: root.to_string(),
                    old_path: None,
                    ts: now_ms(),
                });
                break;
            }
        }
    }
    cancel_target.store(true, Ordering::Relaxed);
    log_info!("monitor", "监控已停止 {}", root);
}
