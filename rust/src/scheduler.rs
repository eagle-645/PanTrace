//! 扫描调度器 + 监控事件驱动引擎
//!
//! 这个模块补上了此前两处「文档写完成、代码没有执行方」的缺口：
//!
//! ## 1. 定时扫描（`scan.interval_sec`）
//!
//! 此前 `scan.interval_sec` 只被两处**显示**消费（状态栏「下次扫描 N 分钟」、
//! 设置页「扫描间隔」文字），全项目没有任何定时器真正触发扫描 ——
//! 产品承诺的"每隔 N 分钟自动扫描"实际上不存在，只能用户手动点「立即扫描」。
//!
//! 现在由一个独立线程按秒级粒度推进倒计时，到点后回调上层发起扫描。
//!
//! ## 2. 监控事件 → 自动扫描（防抖）
//!
//! 此前 `monitor.rs` 收到的事件在 `ffi.rs` 里只被打印成日志（`_ => {}` 全部丢弃），
//! `Overflow` 也只是一条"建议重扫"的日志。结果是：**不手动扫描，界面永远不更新**。
//!
//! 现在监控事件会被喂进本模块：累积到阈值或静默一段时间后自动排一次扫描；
//! 缓冲区溢出（事件永久丢失）则**立即**排一次，不等静默窗口。
//!
//! ## 设计约束
//!
//! - 调度线程**不直接碰数据库**（SQLite 单连接由主上下文持有），
//!   它只置位"请求扫描"标志，由 `ffi::pt_scan_start` 的既有路径串行发起。
//! - 倒计时用单调时钟推算，不受系统时间跳变影响。
//! - 所有状态都是原子量，`pt_get_summary` 可无锁读取（避免扫描期抢锁）。

use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Instant;

use crate::log_info;

/// 监控事件防抖参数
///
/// 背景：一次 `npm install` / 浏览器缓存刷新会产生几千个事件。逐个触发扫描
/// 会让机器卡死，所以必须"攒一攒再扫"：
/// - `QUIET_MS`：最后一次事件之后安静这么久，才认为这一波结束了
/// - `MAX_DELAY_MS`：但也不能无限拖，从首次事件起最多等这么久
/// - `MIN_GAP_MS`：两次自动扫描之间的硬间隔，防止扫描本身写库又引发新事件
pub const EVENT_QUIET_MS: i64 = 3_000;
pub const EVENT_MAX_DELAY_MS: i64 = 20_000;
pub const EVENT_MIN_GAP_MS: i64 = 5_000;

/// 扫描结束后的**冷却期**（毫秒）。
///
/// ## 为什么必须有
///
/// 2026-11-21 用户报告"程序无限重启"，实测日志：
/// ```
/// 16:40:19  扫描完成：条目 158729，变更 198
/// 16:40:20  自动扫描开始（monitor）   ← 只隔 1 秒
/// ```
///
/// 已经排除了"写库触发自己"（自身目录已从监控排除），剩下的是：
/// **C 盘本身一直在变** —— Windows 更新缓存、浏览器缓存、各种临时文件，
/// 每秒都有新事件。`EVENT_MIN_GAP_MS = 5 秒` 完全挡不住这种持续背景噪音，
/// 于是一轮扫描刚结束、冷却都谈不上，下一轮就开始了，看起来像"无限重启"。
///
/// 冷却期的语义：**一轮扫描结束后的 N 秒内，即使有监控事件也不排新扫描**。
/// 期间产生的事件照常累计（不丢），冷却结束后的第一次 tick 会正常评估。
/// 这样既不会漏掉真实变更（事件还在队列里），也不会让扫描连成串。
///
/// 取 60 秒：对"改了文件想立刻看到"足够快，对"系统背景噪音"足够慢。
/// 定时扫描（`scan.interval_sec`）**不受**冷却期限制 —— 那是用户明确要求
/// 的固定节奏，不该被打断。
pub const SCAN_COOLDOWN_MS: i64 = 60_000;

/// 调度器共享状态（线程安全，全局单例由 `ffi` 持有）
pub struct Scheduler {
    /// 定时扫描是否启用（`scan.interval_sec > 0`）
    timer_enabled: AtomicBool,
    /// 定时间隔（秒）；0 = 关闭
    interval_sec: AtomicI64,
    /// 上一轮扫描结束时刻（单调基准，秒）。倒计时从此刻开始算
    last_scan_end_sec: AtomicI64,
    /// 进程启动时刻（秒，单调）
    started_sec: AtomicI64,
    /// 已请求扫描（尚未被消费）
    pending: AtomicBool,
    /// 请求来源："timer" / "monitor" / "overflow"
    reason: Mutex<String>,
    /// 累计被丢弃的监控事件数（诊断用）
    dropped_events: AtomicU64,
    /// 累计触发次数
    auto_scan_count: AtomicU64,
    /// 扫描结束后的冷却截止时刻（ms，单调时钟）。在此之前不因监控事件排新扫描。
    cooldown_until_ms: AtomicI64,

    // ── 监控事件防抖状态（只在 monitor 回调线程里读写，用 Mutex 保护） ──
    ev: Mutex<EventDebounce>,
}

#[derive(Debug, Default)]
struct EventDebounce {
    /// 本波事件的第一个时刻（ms）
    first_ms: i64,
    /// 最近一个事件的时刻（ms）
    last_ms: i64,
    /// 本波累计事件数
    count: u64,
    /// 上一次自动扫描被排入的时刻（ms）
    last_fire_ms: i64,
    /// 本波是否有溢出（溢出必须立即重扫，不受窗口限制）
    overflow: bool,
}

impl Scheduler {
    pub fn new() -> Arc<Self> {
        let s = Arc::new(Scheduler {
            timer_enabled: AtomicBool::new(false),
            interval_sec: AtomicI64::new(0),
            last_scan_end_sec: AtomicI64::new(0),
            started_sec: AtomicI64::new(0),
            pending: AtomicBool::new(false),
            reason: Mutex::new(String::new()),
            dropped_events: AtomicU64::new(0),
            auto_scan_count: AtomicU64::new(0),
            cooldown_until_ms: AtomicI64::new(0),
            ev: Mutex::new(EventDebounce::default()),
        });
        // 倒计时基准 = 进程启动时刻（此刻）
        s.started_sec.store(Self::now_sec(), Ordering::Relaxed);
        s.last_scan_end_sec
            .store(Self::now_sec(), Ordering::Relaxed);
        s
    }

    /// 单调时钟基准。`now_sec` / `now_ms` 共用**同一个**基准，
    /// 否则两处 OnceLock 各自初始化的时刻不同，倒计时会差出几毫秒。
    fn base() -> Instant {
        static BASE: std::sync::OnceLock<Instant> = std::sync::OnceLock::new();
        *BASE.get_or_init(Instant::now)
    }

    /// 当前单调秒数（相对进程内固定基准）
    fn now_sec() -> i64 {
        Self::base().elapsed().as_secs() as i64
    }

    fn now_ms() -> i64 {
        Self::base().elapsed().as_millis() as i64
    }

    /// 应用 `scan.interval_sec`。`sec == 0` 表示关闭定时扫描。
    pub fn set_interval(&self, sec: i64) {
        let sec = sec.max(0);
        self.interval_sec.store(sec, Ordering::Relaxed);
        self.timer_enabled.store(sec > 0, Ordering::Relaxed);
    }

    pub fn interval_sec(&self) -> i64 {
        self.interval_sec.load(Ordering::Relaxed)
    }

    /// 距下一次定时扫描还剩多少秒。
    ///
    /// 返回 `None` = 定时扫描已关闭。返回值可正可负：
    /// 负数表示"已到期但还没开始扫"（例如上一次扫描还没结束）。
    pub fn seconds_until_next(&self) -> Option<i64> {
        let interval = self.interval_sec.load(Ordering::Relaxed);
        if interval <= 0 {
            return None;
        }
        let elapsed = Self::now_sec() - self.last_scan_end_sec.load(Ordering::Relaxed);
        Some(interval - elapsed)
    }

    /// 一次扫描结束后调用：重置倒计时基准，并开始冷却期。
    ///
    /// 冷却期内不因监控事件排新扫描（见 `SCAN_COOLDOWN_MS` 的说明）。
    /// 定时扫描不受影响。
    ///
    /// ## 为什么要在这里丢掉 `pending`
    ///
    /// 扫描**进行中**监控事件照常累计，很容易就把 `pending` 置位了
    /// （实测：扫描第 5 秒就 `已排入一次自动扫描（monitor）`）。
    /// 等扫描一结束，`tick` 立刻取走这个 pending 就开跑下一轮 ——
    /// 冷却期只挡住了"新事件"，挡不住"早就排好队的请求"。
    ///
    /// 所以扫描结束时必须把**监控产生的** pending 作废（定时的不动，
    /// 那是用户配置的节奏）。丢掉它不会漏掉变更：那些文件已经在本轮
    /// 扫描里被看到了，真正的新变化会在冷却结束后重新累积。
    pub fn mark_scan_finished(&self) {
        self.bump_timer_baseline();
        self.cooldown_until_ms
            .store(Self::now_ms() + SCAN_COOLDOWN_MS, Ordering::Relaxed);
        self.clear_monitor_pending();
    }

    /// 丢掉"监控驱动"的待扫描请求（保留定时扫描的）。
    fn clear_monitor_pending(&self) {
        let is_timer = self
            .reason
            .lock()
            .map(|s| s.as_str() == "timer")
            .unwrap_or(false);
        if is_timer {
            return; // 定时扫描的请求不丢
        }
        if self.pending.swap(false, Ordering::Relaxed) {
            log_info!("sched", "扫描结束，丢弃扫描期间累积的监控触发请求（进入冷却）");
        }
        // 同时清空事件计数：这些事件对应的内容已经被本轮扫描覆盖
        if let Ok(mut d) = self.ev.lock() {
            d.count = 0;
            d.first_ms = 0;
            d.overflow = false;
            d.last_fire_ms = Self::now_ms();
        }
    }

    /// 只把定时扫描的倒计时基准前移，**不**进入冷却期。
    ///
    /// 用在"定时器决定发起扫描"的那一刻：防止同一个到期点被反复触发，
    /// 但此时扫描还没跑，不该提前把监控事件按住 60 秒。
    pub fn bump_timer_baseline(&self) {
        self.last_scan_end_sec.store(Self::now_sec(), Ordering::Relaxed);
    }

    /// 是否处于"扫描刚结束"的冷却期。
    pub fn in_cooldown(&self) -> bool {
        Self::now_ms() < self.cooldown_until_ms.load(Ordering::Relaxed)
    }

    /// 冷却期剩余秒数（0 = 不在冷却）。
    pub fn cooldown_left_sec(&self) -> i64 {
        let left = self.cooldown_until_ms.load(Ordering::Relaxed) - Self::now_ms();
        if left > 0 {
            (left + 999) / 1000
        } else {
            0
        }
    }

    /// 取出并清除"待扫描"请求。返回 `Some(reason)` 表示该扫了。
    pub fn take_pending(&self) -> Option<String> {
        if !self.pending.swap(false, Ordering::Relaxed) {
            return None;
        }
        self.auto_scan_count.fetch_add(1, Ordering::Relaxed);
        let r = self
            .reason
            .lock()
            .map(|s| s.clone())
            .unwrap_or_else(|_| String::from("auto"));
        Some(r)
    }

    pub fn has_pending(&self) -> bool {
        self.pending.load(Ordering::Relaxed)
    }

    /// 置位"需要扫描"。`reason` 只用于日志与诊断。
    fn request(&self, reason: &str) {
        if let Ok(mut r) = self.reason.lock() {
            *r = reason.to_string();
        }
        // 已经有请求在排队时不再重复置位（但要保留更强的原因：overflow 优先）
        let prev = self.pending.swap(true, Ordering::Relaxed);
        if !prev {
            log_info!("sched", "已排入一次自动扫描（{}）", reason);
        }
    }

    /// 监控事件入口。
    ///
    /// 由 `monitor` 线程的 `on_event` 回调调用，必须**极快返回**
    /// （不能在这里做 SQL、不能阻塞，否则监控缓冲区会溢出）。
    pub fn on_monitor_event(&self, overflow: bool) {
        let now = Self::now_ms();
        let fire = {
            let Ok(mut d) = self.ev.lock() else { return };
            if overflow {
                d.overflow = true;
            }
            if d.count == 0 {
                d.first_ms = now;
            }
            d.last_ms = now;
            d.count = d.count.saturating_add(1);

            // 【冷却期】扫描刚结束的这段时间内，监控事件只累计、不触发。
            // 原因见 `SCAN_COOLDOWN_MS`：C 盘背景噪音（更新缓存、浏览器缓存）
            // 会让扫描连成串，表现为"程序无限重启"。
            // 注意 overflow（事件永久丢失）也一并推迟 —— 它同样会在冷却
            // 结束后的第一次 tick 被处理，不会丢。
            if self.in_cooldown() {
                return;
            }

            // 距上一次自动扫描太近：抑制（但溢出例外，见下）
            // `last_fire_ms == 0` 表示进程启动后还没触发过 —— 不能按"很久以前"算，
            // 否则 `now - 0` 可能小于 MIN_GAP，把首批事件误判成"刚扫过"。
            let gap_ok = d.last_fire_ms == 0 || now - d.last_fire_ms >= EVENT_MIN_GAP_MS;

            if d.overflow {
                // 缓冲区溢出 = 事件永久丢失，不能等静默窗口，立即重扫。
                // 仍受 MIN_GAP 保护，避免溢出风暴把扫描拖成常驻。
                if gap_ok {
                    d.overflow = false;
                    d.count = 0;
                    d.first_ms = 0;
                    d.last_fire_ms = now;
                    self.dropped_events.fetch_add(1, Ordering::Relaxed);
                    true
                } else {
                    false
                }
            } else if d.count >= 200 {
                // 事件量很大：不必等安静，直接排（HIGH_WATER）
                if gap_ok {
                    d.count = 0;
                    d.first_ms = 0;
                    d.last_fire_ms = now;
                    true
                } else {
                    false
                }
            } else {
                false
            }
        };

        if fire {
            self.request("monitor");
        }
        // 溢出但被 MIN_GAP 抑制时，仍然记录，交给 tick 的静默判定兜底
        if overflow && !fire {
            self.request("overflow");
        }
    }

    /// 周期性推进（由调度线程每 ~500 ms 调一次）。
    ///
    /// 返回 `true` 表示"现在该扫了"，调用方负责真正发起扫描。
    pub fn tick(&self) -> bool {
        let now = Self::now_ms();

        // ① 监控事件的"静默窗口"判定
        //
        // 【冷却期】期间不做这个判定：事件照常累计在 `d.count` 里，
        // 冷却结束后的第一次 tick 会把堆积的事件一次性评估掉。
        // 这样既不会连扫，也不会丢事件。
        let fire_from_events = if self.in_cooldown() {
            false
        } else {
            let Ok(mut d) = self.ev.lock() else { return false };
            if d.count == 0 {
                false
            } else {
                let quiet = now - d.last_ms >= EVENT_QUIET_MS;
                let too_long = d.first_ms > 0 && now - d.first_ms >= EVENT_MAX_DELAY_MS;
                let gap_ok = d.last_fire_ms == 0 || now - d.last_fire_ms >= EVENT_MIN_GAP_MS;
                if (quiet || too_long) && gap_ok {
                    d.count = 0;
                    d.first_ms = 0;
                    d.overflow = false;
                    d.last_fire_ms = now;
                    true
                } else {
                    false
                }
            }
        };
        if fire_from_events {
            self.request("monitor");
        }

        // ② 定时扫描到期判定
        //
        // 定时扫描**不受冷却期限制**：那是用户明确配置的固定节奏
        // （"每 N 分钟扫一次"），不该因为刚好有扫描结束就被推迟。
        if self.timer_enabled.load(Ordering::Relaxed) {
            if let Some(left) = self.seconds_until_next() {
                if left <= 0 && !self.has_pending() {
                    self.last_scan_end_sec.store(Self::now_sec(), Ordering::Relaxed);
                    self.request("timer");
                }
            }
        }

        self.has_pending()
    }

    /// 诊断快照：(倒计时秒, 待处理事件数, 自动扫描次数, 被抑制事件数)
    pub fn diag(&self) -> (Option<i64>, u64, u64, u64) {
        let ev_pending = self.ev.lock().map(|d| d.count).unwrap_or(0);
        (
            self.seconds_until_next(),
            ev_pending,
            self.auto_scan_count.load(Ordering::Relaxed),
            self.dropped_events.load(Ordering::Relaxed),
        )
    }

    /// 诊断：冷却期剩余秒（0 = 不在冷却）
    pub fn diag_cooldown(&self) -> i64 {
        self.cooldown_left_sec()
    }
}

impl Default for Scheduler {
    fn default() -> Self {
        // Scheduler::new 返回 Arc，这里给一个独立实例仅供测试
        let s = Scheduler {
            timer_enabled: AtomicBool::new(false),
            interval_sec: AtomicI64::new(0),
            last_scan_end_sec: AtomicI64::new(0),
            started_sec: AtomicI64::new(0),
            pending: AtomicBool::new(false),
            reason: Mutex::new(String::new()),
            dropped_events: AtomicU64::new(0),
            auto_scan_count: AtomicU64::new(0),
            cooldown_until_ms: AtomicI64::new(0),
            ev: Mutex::new(EventDebounce::default()),
        };
        s.last_scan_end_sec
            .store(Scheduler::now_sec(), Ordering::Relaxed);
        s
    }
}

/// 把所有待处理的事件状态清空（`pt_scan_cancel` / 关闭定时器时用）
impl Scheduler {
    pub fn reset_pending(&self) {
        self.pending.store(false, Ordering::Relaxed);
        if let Ok(mut d) = self.ev.lock() {
            *d = EventDebounce {
                last_fire_ms: d.last_fire_ms,
                ..Default::default()
            };
        }
    }
}

/// 便捷：把 interval_sec 语义讲清楚，供设置页提示与日志复用
pub fn describe_interval(sec: i64) -> String {
    if sec <= 0 {
        "已关闭定时扫描（仅手动 / 监控触发）".to_string()
    } else if sec < 60 {
        format!("每 {} 秒自动扫描一次", sec)
    } else {
        format!("每 {:.0} 分钟自动扫描一次", sec as f64 / 60.0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn interval_zero_disables_timer() {
        let s = Scheduler::default();
        s.set_interval(0);
        assert_eq!(s.seconds_until_next(), None);
        assert_eq!(describe_interval(0), "已关闭定时扫描（仅手动 / 监控触发）");
    }

    #[test]
    fn countdown_counts_down_then_expires() {
        let s = Scheduler::default();
        s.set_interval(2);
        let left = s.seconds_until_next().expect("timer on");
        assert!(left <= 2 && left >= 1, "left={left}");
        s.mark_scan_finished();
        assert!(s.seconds_until_next().unwrap() >= 1);
    }

    #[test]
    fn timer_tick_requests_scan_when_expired() {
        let s = Scheduler::default();
        s.set_interval(1);
        // 把基准拨到很久以前，模拟已到期
        s.last_scan_end_sec
            .store(Scheduler::now_sec() - 10, Ordering::Relaxed);
        assert!(s.tick());
        let r = s.take_pending().unwrap();
        assert_eq!(r, "timer");
        // 取走后不再重复
        assert!(s.take_pending().is_none());
    }

    #[test]
    fn overflow_fires_even_when_small_count() {
        let s = Scheduler::default();
        s.on_monitor_event(true);
        // 首次溢出不受 MIN_GAP 抑制（last_fire_ms == 0）
        assert!(s.has_pending());
        assert_eq!(s.take_pending().unwrap(), "monitor");
    }

    #[test]
    fn burst_events_do_not_fire_immediately() {
        let s = Scheduler::default();
        for _ in 0..10 {
            s.on_monitor_event(false);
        }
        // 只有 10 个事件、还没静默够 → 不该立刻排
        assert!(!s.has_pending());
    }

    #[test]
    fn high_water_burst_triggers() {
        let s = Scheduler::default();
        for _ in 0..250 {
            s.on_monitor_event(false);
        }
        assert!(s.has_pending());
    }

    #[test]
    fn min_gap_suppresses_overflow_storm() {
        let s = Scheduler::default();
        s.on_monitor_event(true); // 第一次触发
        let _ = s.take_pending();
        // 紧接着又来一次溢出：应被 MIN_GAP 抑制成排队而非立即
        s.on_monitor_event(true);
        assert!(s.has_pending());
    }

    #[test]
    fn describe_interval_reads_naturally() {
        assert_eq!(describe_interval(300), "每 5 分钟自动扫描一次");
        assert_eq!(describe_interval(30), "每 30 秒自动扫描一次");
    }

    /// 冷却期：扫描刚结束后，监控事件**不能**立刻触发新一轮扫描。
    ///
    /// 这条是 2026-11-21「程序无限重启」的直接回归测试：
    /// 当时的现象是 `扫描完成` 后 1 秒就 `自动扫描开始（monitor）`。
    #[test]
    fn cooldown_blocks_monitor_trigger_right_after_scan() {
        let s = Scheduler::default();
        // 模拟一轮扫描结束 → 进入冷却期
        s.mark_scan_finished();
        assert!(s.in_cooldown(), "mark_scan_finished 后必须处于冷却期");
        assert!(s.cooldown_left_sec() > 0);

        // 冷却期内灌入大量事件（含高水位、含溢出）都不该触发
        for _ in 0..300 {
            s.on_monitor_event(false);
        }
        s.on_monitor_event(true);
        assert!(
            !s.has_pending(),
            "冷却期内监控事件不得触发自动扫描（否则就是无限重启）"
        );

        // tick 也不该在冷却期内因事件而 fire
        assert!(!s.tick());
    }

    /// 冷却期不会丢事件：结束后第一次 tick 能正常评估。
    #[test]
    fn cooldown_keeps_events_then_fires_after_expiry() {
        let s = Scheduler::default();
        s.mark_scan_finished();
        for _ in 0..300 {
            s.on_monitor_event(false);
        }
        assert!(!s.has_pending());

        // 手动把冷却期拨到过去，模拟冷却结束。
        // 同时把 last_fire_ms 拨远：高水位分支受 EVENT_MIN_GAP_MS 保护，
        // 不拨的话测试是否通过取决于机器跑得够不够慢（CI 上会 flaky）。
        s.cooldown_until_ms.store(0, Ordering::Relaxed);
        if let Ok(mut d) = s.ev.lock() {
            d.last_fire_ms = Scheduler::now_ms() - EVENT_MIN_GAP_MS - 1000;
        }
        assert!(!s.in_cooldown());

        // 冷却结束后，高水位事件应能正常触发
        s.on_monitor_event(false);
        assert!(s.has_pending(), "冷却结束后事件应能触发扫描（事件没丢）");
    }

    /// 定时扫描不受冷却期影响：用户配置的固定节奏不该被冷却推迟。
    #[test]
    fn timer_ignores_cooldown() {
        let s = Scheduler::default();
        s.set_interval(1);
        s.mark_scan_finished(); // 进入冷却
        // 把倒计时基准拨到很久以前，模拟定时已到期
        s.last_scan_end_sec
            .store(Scheduler::now_sec() - 10, Ordering::Relaxed);

        assert!(s.in_cooldown());
        assert!(s.tick(), "定时到期必须在冷却期内也能触发");
        assert_eq!(s.take_pending().unwrap(), "timer");
    }

    /// 扫描结束时必须丢掉"扫描期间累积的监控 pending"。
    ///
    /// 这是 2026-11-22 实测发现的第二个循环成因：
    /// 扫描进行中监控事件把 pending 置位了，扫描一结束 tick 立刻取走，
    /// 于是 `扫描完成` 后 1 秒又 `自动扫描开始`。
    #[test]
    fn scan_finish_clears_monitor_pending() {
        let s = Scheduler::default();
        // 模拟：扫描进行中，监控事件把 pending 置位
        for _ in 0..300 {
            s.on_monitor_event(false);
        }
        assert!(s.has_pending(), "扫描期间事件应已排入");

        // 扫描结束
        s.mark_scan_finished();

        assert!(
            !s.has_pending(),
            "扫描结束后必须清掉监控 pending，否则 1 秒后又开一轮"
        );
        assert!(s.in_cooldown());
    }

    /// 但定时扫描的 pending 不能在扫描结束时被丢掉。
    #[test]
    fn scan_finish_keeps_timer_pending() {
        let s = Scheduler::default();
        s.set_interval(1);
        s.last_scan_end_sec
            .store(Scheduler::now_sec() - 10, Ordering::Relaxed);
        assert!(s.tick());
        assert!(s.has_pending());

        s.mark_scan_finished();
        assert!(
            s.has_pending(),
            "定时触发的请求不该被 mark_scan_finished 丢掉"
        );
        assert_eq!(s.take_pending().unwrap(), "timer");
    }

    /// 冷却期结束后，监控事件能重新正常触发（不是永久静音）。
    #[test]
    fn monitor_works_again_after_cooldown() {
        let s = Scheduler::default();
        s.mark_scan_finished();
        assert!(s.in_cooldown());
        // 冷却期内不触发
        s.on_monitor_event(false);
        assert!(!s.has_pending());

        // 拨过冷却期，并把上次触发时间也拨到过去。
        //
        // 两个字段都要显式设置：只拨 cooldown 的话，`last_fire_ms`
        // 仍是刚才 mark_scan_finished 时写下的当前时间，而高水位分支
        // 受 `EVENT_MIN_GAP_MS=5s` 保护 —— 250 次循环在快机器上可能
        // 5 秒内跑完，事件就一直不触发，断言随机失败（CI 上就踩到了）。
        // 这是测试依赖墙钟时间的典型 flaky，必须把时间显式拨过去。
        s.cooldown_until_ms.store(0, Ordering::Relaxed);
        if let Ok(mut d) = s.ev.lock() {
            d.last_fire_ms = Scheduler::now_ms() - EVENT_MIN_GAP_MS - 1000;
        }
        // 灌满高水位，应能触发
        for _ in 0..250 {
            s.on_monitor_event(false);
        }
        assert!(s.has_pending(), "冷却结束后必须恢复监控驱动");
    }
}
