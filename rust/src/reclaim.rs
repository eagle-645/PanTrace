//! 资源回收（《原生实现规格》§16）
//!
//! 五档触发点：
//! - T1 扫描结束 / 取消 / 失败 → 全套
//! - T2 批次边界 → 由 scan.rs 处理（shrink_memory）
//! - T3 切换页面 / 最小化 → 由 C++ 调 `Light`
//! - T4 空闲 30 s → 本模块的监视线程
//! - T5 系统内存吃紧 → Low Memory Notification，立即全套
//!
//! **先分清两个数**：
//! - 私有提交（PrivateMemorySize64）：只能靠释放还回去，验收看这个
//! - 工作集（WorkingSet）：系统可 trim，`EmptyWorkingSet` **不影响私有提交**，用于验收是自欺欺人

use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, AtomicI64, Ordering};
use std::sync::{Arc, Mutex};

use rusqlite::Connection;

use crate::win32::*;
use crate::{log_info, log_warn};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ReclaimLevel {
    /// T4：只降压（shrink_memory）
    Light,
    /// T1/T5：全套
    Full,
}

/// 后端侧回收。**顺序不能错**：
/// 事务已提交 → shrink → checkpoint → 释放缓冲
pub fn reclaim(conn: &Connection, level: ReclaimLevel) {
    // ① 页缓存降到最小
    let _ = conn.execute_batch("PRAGMA shrink_memory;");

    if level == ReclaimLevel::Light {
        // Light 只降压，不动工作集 —— 空闲 30s 就 trim 会让用户
        // 一回来操作就全体缺页，体感明显变卡。
        return;
    }

    // ② WAL 截断（最坏 500 ms，调用方应在后台线程做）
    let _ = conn.execute_batch("PRAGMA wal_checkpoint(TRUNCATE);");

    // ③ 扫描缓冲由 scan.rs 在事务提交后自行 drop，这里不越权
    // ④ Skia 缓存清理由 C++ 侧负责（SkGraphics::PurgeResourceCache / PurgeFontCache）
    log_info!("reclaim", "执行 Full 回收完成");
}

/// 空闲/低内存监视线程
pub struct ReclaimWatcher {
    pub stop: Arc<AtomicBool>,
    pub last_activity_ms: Arc<AtomicI64>,
}

impl ReclaimWatcher {
    pub fn new() -> Self {
        ReclaimWatcher {
            stop: Arc::new(AtomicBool::new(false)),
            last_activity_ms: Arc::new(AtomicI64::new(crate::repo::chrono_now_ms())),
        }
    }

    pub fn touch(&self) {
        self.last_activity_ms
            .store(crate::repo::chrono_now_ms(), Ordering::Relaxed);
    }

    pub fn stop_flag(&self) -> Arc<AtomicBool> {
        self.stop.clone()
    }

    /// 启动监视线程。
    ///
    /// - T5：`CreateMemoryResourceNotification(LowMemoryResourceNotification)`，
    ///   **电平触发** —— 压力未解除时会一直立即返回，必须加节流，否则死循环
    /// - T4：空闲 30 s 触发 Light
    pub fn spawn<F>(&self, idle_ms: i64, mut on_reclaim: F)
    where
        F: FnMut(ReclaimLevel) + Send + 'static,
    {
        let stop = self.stop.clone();
        let last = self.last_activity_ms.clone();
        std::thread::Builder::new()
            .name("pt-reclaim".into()).stack_size(256 * 1024)
            .spawn(move || {
                let h = unsafe { CreateMemoryResourceNotification(LowMemoryResourceNotification) };
                let mut last_full = 0i64;
                let mut lowmem_hold_until = 0i64;

                loop {
                    if stop.load(Ordering::Relaxed) {
                        break;
                    }

                    let now = crate::repo::chrono_now_ms();

                    // T5：低内存通知（有句柄才查）
                    let mut did_t5 = false;
                    if !h.is_null() {
                        let w = unsafe { WaitForSingleObject(h, 0) };
                        if w == WAIT_OBJECT_0 && now > lowmem_hold_until {
                            on_reclaim(ReclaimLevel::Full);
                            // 节流 5 秒，避免电平触发导致死循环
                            lowmem_hold_until = now + 5_000;
                            last_full = now;
                            did_t5 = true;
                        }
                    }

                    // T4：空闲 30 s
                    if !did_t5 {
                        let idle = now - last.load(Ordering::Relaxed);
                        if idle >= idle_ms && now - last_full > 10_000 {
                            on_reclaim(ReclaimLevel::Light);
                            last_full = now;
                        }
                    }

                    std::thread::sleep(std::time::Duration::from_millis(2000));
                }

                if !h.is_null() {
                    unsafe {
                        CloseHandle(h);
                    }
                }
                log_info!("reclaim", "监视线程退出");
            })
            .ok();
    }
}

impl Default for ReclaimWatcher {
    fn default() -> Self {
        Self::new()
    }
}

/// 硬上限兜底：Job Object `ProcessMemoryLimit`
///
/// **重要：撞上限不是"分配失败返回 null"**
/// Job Object 的 `JOB_OBJECT_LIMIT_PROCESS_MEMORY` 是**内核级硬熔断**：
/// 触及后进程被 `FAST_FAIL` 直接终止，Windows 事件日志报
/// `0xC0000409` + `P9=7`（FAST_FAIL_FATAL_APP_EXIT）。
/// Rust 的分配失败钩子、`catch_unwind`、崩溃过滤器**全部拦不住**，
/// 用户只会看到"程序没了"，连 `log\diag.log` 都不会多一行。
///
/// 因此这个值必须显著高于正常运行峰值，**不能当软阈值用**。
/// 实测：375k 条基线的全量扫描峰值约 240 MB（两份快照各约 119 MB），
/// 加 SQLite 页缓存、Skia 缓存和 UI 位图，稳态上限给到 1.5 GB 才安全。
/// 真正该做的是把峰值降下来（见 `diff_snapshots`），而不是把绳子勒紧。
pub fn set_job_memory_limit(limit_mb: u64) -> bool {
    unsafe {
        let job = CreateJobObjectW(std::ptr::null_mut(), std::ptr::null());
        if job.is_null() {
            log_warn!("reclaim", "CreateJobObject 失败，未设置内存硬上限");
            return false;
        }

        let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
        info.ProcessMemoryLimit = (limit_mb as usize) * 1024 * 1024;
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;

        // 先在本 Job 上生效，再把当前进程塞进去。
        // 注意：如果进程已经在别的 Job（比如某些启动器/沙盒），
        // AssignProcessToJobObject 会失败 —— 那种情况下干脆不设限，
        // 总比设了个够不到的值然后崩掉好。
        let ok = SetInformationJobObject(
            job,
            JobObjectExtendedLimitInformation,
            &mut info as *mut _ as *mut c_void,
            std::mem::size_of::<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>() as u32,
        );
        if ok == 0 {
            log_warn!("reclaim", "SetInformationJobObject 失败，未设置内存硬上限");
            CloseHandle(job);
            return false;
        }
        let ok2 = AssignProcessToJobObject(job, GetCurrentProcess());
        if ok2 == 0 {
            let err = GetLastError();
            log_warn!(
                "reclaim",
                "AssignProcessToJobObject 失败（err={}，进程可能已在别的 Job 里），未设内存硬上限",
                err
            );
            CloseHandle(job);
            return false;
        }
        log_info!("reclaim", "已设置进程内存硬上限 {} MB", limit_mb);
        true
    }
}

/// 取私有提交（MB）—— **验收指标**
pub fn private_commit_mb() -> u64 {
    mem_info().0
}

/// 主动清空工作集（`EmptyWorkingSet`）。
///
/// ## 它做什么 / 不做什么
///
/// 把本进程的物理页全部从工作集里剔除，还给系统的可用内存池。
/// **不减少私有提交**（Private Bytes）——已提交的虚拟内存仍是已提交的。
/// 所以要分清楚：
/// - 想让"任务管理器内存列"立刻掉下来 → 用这个
/// - 想真正少占内存 → 只能少分配（页缓存 / 缓冲），见 `cache_size` 与 `SCAN_BATCH`
///
/// ## 什么时候调
///
/// 扫描结束后调一次最有价值：那一轮会触碰几十万个文件路径、把大量页拉进
/// 工作集，而扫描完到用户下一次操作之间通常有长空闲，这时候把页还回去，
/// 既不损失性能（下次访问会重新缺页载入），又能让峰值读数立刻回落。
///
/// 不要在热路径里调：每次调用会让后续访问全部缺页，性能会掉得明显。
pub fn empty_working_set() -> bool {
    #[link(name = "psapi")]
    extern "system" {
        fn EmptyWorkingSet(hProcess: HANDLE) -> BOOL;
    }
    let ok = unsafe { EmptyWorkingSet(GetCurrentProcess()) };
    ok != 0
}

/// 取工作集（MB）—— 仅参考，不作验收
pub fn working_set_mb() -> u64 {
    mem_info().1
}

fn mem_info() -> (u64, u64) {
    #[repr(C)]
    struct PMC {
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
        fn K32GetProcessMemoryInfo(h: HANDLE, p: *mut PMC, cb: u32) -> BOOL;
    }
    let mut c = PMC {
        cb: std::mem::size_of::<PMC>() as u32,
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
        return (0, 0);
    }
    (
        (c.PagefileUsage / (1024 * 1024)) as u64,
        (c.WorkingSetSize / (1024 * 1024)) as u64,
    )
}

/// 全局回收器（FFI 层持有）
pub struct Reclaimer {
    pub watcher: ReclaimWatcher,
    pub db: Arc<Mutex<Option<Connection>>>,
}

impl Reclaimer {
    pub fn new() -> Self {
        Reclaimer {
            watcher: ReclaimWatcher::new(),
            db: Arc::new(Mutex::new(None)),
        }
    }
}
impl Default for Reclaimer {
    fn default() -> Self {
        Self::new()
    }
}
