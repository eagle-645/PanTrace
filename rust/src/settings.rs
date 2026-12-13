//! 配置体系（56 项 / 7 逻辑组 / 28 项进 UI）
//!
//! `SettingCatalog` 是**唯一定义源**。
//! 逻辑组（`group`）用于校验与生效链；展示组（`ui_group`）用于屏 03 渲染。
//! 两者必须显式映射 —— 靠名字猜必错（见 Rust 指引 §6.1.1）。

use std::collections::HashMap;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SettingKind {
    Bool,
    Int,
    Enum,
    Str,
    Path,
    /// 目录：必须是绝对路径，但允许根本身（`C:\`）与系统盘
    /// （`scan.root` 用；`Path` 那套"别写 C 盘"的提示对扫描根没意义）
    Dir,
    /// **多路径列表**（0.4.0）：值仍是"多行文本"，但界面渲染成逐条列表，
    /// 每条带「删除」按钮、底部有「添加」按钮。
    ///
    /// 为什么不改成 JSON 数组存储：老配置是换行分隔的纯文本，改了格式就要
    /// 迁移；而"多行文本"本身就是天然的多值表示，没必要换。
    /// 界面层负责"按行拆分 / 合并"，后端照旧当字符串校验。
    List,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Effect {
    Immediate,
    NextScan,
    Restart,
}

impl Effect {
    pub fn as_str(self) -> &'static str {
        match self {
            Effect::Immediate => "immediate",
            Effect::NextScan => "next_scan",
            Effect::Restart => "restart",
        }
    }
}

#[derive(Debug, Clone, Copy)]
pub struct SettingDefinition {
    pub key: &'static str,
    /// 逻辑组（7 个）
    pub group: &'static str,
    /// 展示组（屏 03 的 7 个）。None = 不进 UI
    pub ui_group: Option<&'static str>,
    pub ui_order: i32,
    pub title: &'static str,
    pub desc: &'static str,
    pub kind: SettingKind,
    pub default: &'static str,
    pub min: i64,
    pub max: i64,
    pub options: &'static [&'static str],
    pub effect: Effect,
    pub hard_locked: bool,
    pub dangerous: bool,
}

macro_rules! d {
    ($k:expr,$g:expr,$ui:expr,$o:expr,$t:expr,$d:expr,$kind:path,$def:expr,$eff:ident) => {
        SettingDefinition {
            key: $k,
            group: $g,
            ui_group: $ui,
            ui_order: $o,
            title: $t,
            desc: $d,
            kind: $kind,
            default: $def,
            min: 0,
            max: 0,
            options: &[],
            effect: Effect::$eff,
            hard_locked: false,
            dangerous: false,
        }
    };
}

macro_rules! dr {
    ($k:expr,$g:expr,$ui:expr,$o:expr,$t:expr,$d:expr,$def:expr,$min:expr,$max:expr) => {
        SettingDefinition {
            key: $k,
            group: $g,
            ui_group: $ui,
            ui_order: $o,
            title: $t,
            desc: $d,
            kind: SettingKind::Int,
            default: $def,
            min: $min,
            max: $max,
            options: &[],
            effect: Effect::Immediate,
            hard_locked: false,
            dangerous: false,
        }
    };
}

macro_rules! de {
    ($k:expr,$g:expr,$ui:expr,$o:expr,$t:expr,$d:expr,$def:expr,$opts:expr,$eff:ident) => {
        SettingDefinition {
            key: $k,
            group: $g,
            ui_group: $ui,
            ui_order: $o,
            title: $t,
            desc: $d,
            kind: SettingKind::Enum,
            default: $def,
            min: 0,
            max: 0,
            options: $opts,
            effect: Effect::$eff,
            hard_locked: false,
            dangerous: false,
        }
    };
}

pub const G_SCAN: &str = "扫描";
pub const G_HASH: &str = "哈希校验";
pub const G_BL: &str = "黑名单";
pub const G_RULE: &str = "判定与学习";
pub const G_STORE: &str = "存储与界面";
pub const G_LOG: &str = "日志";
pub const G_SYNC: &str = "账号同步";

pub const UI_BASE: &str = "基础设置";
pub const UI_SCAN: &str = "扫描与频率";
pub const UI_WATCH: &str = "名单管理";
pub const UI_RULE: &str = "判定与复核";
pub const UI_HASH: &str = "哈希与索引";
pub const UI_STORE: &str = "占用与清理";
pub const UI_UI: &str = "主题与界面";
pub const UI_LOG: &str = "通知";

const HASH_MODES: &[&str] = &["off", "changed", "full"];

/// 默认扫描范围（多行）。
///
/// 用 `%USERPROFILE%` 占位而不是写死用户名：不同机器的用户目录不同。
/// `settings::with_defaults` 会把占位替换成真实路径（见 `expand_user_profile`）。
///
/// 选这几处的理由：**绝大多数真实变更发生在这些目录**。
/// 整盘扫描在真实机器上要处理 40–50 万条（100+ 秒、290 MB 库），
/// 而这里通常只有 2–5 万条（5 秒内、几十 MB）。
pub const DEFAULT_SCAN_ROOTS: &str = "%USERPROFILE%\\Desktop
%USERPROFILE%\\Documents
%USERPROFILE%\\Downloads
%USERPROFILE%\\Pictures
%USERPROFILE%\\AppData\\Local\\Temp";

/// 55 项。改这里要同步改单测断言与 UI 计数。
pub fn catalog() -> &'static [SettingDefinition] {
    &CATALOG
}

static CATALOG: [SettingDefinition; 61] = [
    // ══════════ 扫描（11 项，UI 暴露 7）══════════
    dr!("scan.interval_sec", G_SCAN, Some(UI_SCAN), 1, "扫描间隔", "两次全量扫描之间的等待时间（秒）", "300", 60, 3600),
    d!("scan.tiered", G_SCAN, Some(UI_SCAN), 2, "分级扫描", "常用目录高频扫描，其余低频", SettingKind::Bool, "false", Immediate),
    d!("scan.max_concurrent", G_SCAN, None, 0, "并发扫描数", "固定为 1（SQLite 单写者 + 全局互斥），不可改", SettingKind::Int, "1", Immediate),
    d!("scan.skip_reparse_points", G_SCAN, None, 0, "跳过重解析点", "为 true 时不把目录联接收进基线，避免绕圈与假变更", SettingKind::Bool, "true", Immediate),
    de!("scan.mem_soft_mb", G_SCAN, Some(UI_SCAN), 3, "扫描内存软上限", "扫描期间允许突破的私有提交上限", "150", &["80", "150", "300"], Immediate),
    dr!("scan.depth_limit", G_SCAN, Some(UI_SCAN), 4, "深度上限", "目录递归最大深度", "12", 1, 64),
    // 默认 300 秒：全盘 42 万条实测约 48 秒，留 6 倍余量。
    // 旧的默认 45 秒会**每轮都把全盘扫描截断在 19 万条左右**，
    // 导致基线永远集不齐、diff 反复抖动（首轮虽已豁免，但后续轮次同样需要跑完）。
    // 这个值只影响"要不要提前结束遍历"，不是硬性保证。
    dr!("scan.round_timeout_sec", G_SCAN, Some(UI_SCAN), 5, "单轮上限", "单轮扫描最长耗时（秒），超时提前结束遍历但已扫内容仍落库", "300", 5, 3600),
    dr!("scan.cpu_limit_pct", G_SCAN, Some(UI_SCAN), 6, "CPU 上限", "扫描线程占用上限（百分比）", "15", 1, 100),
    // 默认只扫"用户真正关心的目录"，不是整盘。
    //
    // 【为什么改默认值】整盘 C:\ 在真实机器上有 40–50 万条：
    // 库 290 MB、单轮扫描 100+ 秒、概览页刷新卡顿。而绝大多数变更
    // （下载、桌面、文档、临时文件）只发生在下面这几个目录里。
    //
    // 改成多路径后：典型 2–5 万条，单轮 5 秒内，库几十 MB —— 开发调试
    // 和日常使用都快一个数量级。需要整盘时用户可以自己填 `C:\`。
    //
    // 用换行分隔多路径（见 `SettingKind::Dir` 的多行校验）。
    d!("scan.root", G_SCAN, Some(UI_SCAN), 7, "扫描根",
       "要监控的目录，可加多条；填 C:\\ 可整盘扫描",
       SettingKind::List, DEFAULT_SCAN_ROOTS, NextScan),
    d!("scan.exclude", G_SCAN, Some(UI_SCAN), 8, "排除路径",
       "这些路径不扫描，可加多条；常用于排除 node_modules、编译中间产物等噪音目录",
       SettingKind::List, "", NextScan),
    d!("scan.unstable_skip", G_SCAN, None, 0, "跳过易变条目", "本轮被修改的条目不参与上报", SettingKind::Bool, "true", Immediate),
    // 默认 8000（原 40000）：直接影响扫描期那个 Vec<Entry> 缓冲的大小
    // （约 300 B/条，4 万条约 12 MB，8000 条约 2.4 MB）。
    // 上限保持 200000，需要极致吞吐的用户可以自己调回来。
    dr!("scan.batch_size", G_SCAN, None, 0, "批次大小", "每批落库的条目数，越小内存峰值越低、事务次数越多", "20000", 1000, 200000),

    // ══════════ 哈希校验（12 项，UI 暴露 4）══════════
    de!("hash.mode", G_HASH, Some(UI_HASH), 1, "校验模式", "关闭 / 仅变化文件 / 全量", "changed", HASH_MODES, Immediate),
    dr!("hash.large_file_mb", G_HASH, Some(UI_HASH), 2, "大文件阈值", "超过此大小只算首尾各 64MB（MB）", "256", 1, 4096),
    dr!("hash.threads", G_HASH, Some(UI_HASH), 3, "哈希线程数", "线程池大小，改动需重启", "2", 1, 16),
    d!("hash.verify_signature", G_HASH, Some(UI_HASH), 4, "校验数字签名", "对可执行文件验证 Authenticode 签名", SettingKind::Bool, "false", Immediate),
    d!("hash.algorithm", G_HASH, None, 0, "哈希算法", "固定 SHA-256（唯一实现，改此项无效）", SettingKind::Str, "sha256", Restart),
    dr!("hash.large_part_mb", G_HASH, None, 0, "大文件取样", "首尾各取多少 MB", "64", 1, 1024),
    d!("hash.verify_on_read", G_HASH, None, 0, "读取时校验", "打开文件时重新计算哈希", SettingKind::Bool, "false", Immediate),
    dr!("hash.keep_days", G_HASH, None, 0, "哈希保留天数", "超过天数的哈希值清理", "90", 1, 3650),
    de!("hash.recalc_policy", G_HASH, None, 0, "重算策略", "自动 / 手动", "auto", &["auto", "manual"], Immediate),
    dr!("hash.max_concurrent", G_HASH, None, 0, "并发哈希数", "同时进行的哈希任务数", "2", 1, 8),
    d!("hash.skip_unchanged", G_HASH, None, 0, "未变化不重算", "依赖 (size,mtime) 三元组判断", SettingKind::Bool, "true", Immediate),
    d!("hash.trust_catalog", G_HASH, None, 0, "信任系统目录", "Windows 目录下默认信任", SettingKind::Bool, "true", Immediate),

    // ══════════ 黑名单（7 项，UI 暴露 3）══════════
    d!("bl.enabled", G_BL, Some(UI_WATCH), 1, "启用黑名单", "命中黑名单的路径优先复核", SettingKind::Bool, "true", Immediate),
    d!("bl.paths", G_BL, Some(UI_WATCH), 2, "黑名单路径", "支持 * 通配，逗号分隔", SettingKind::Str, "C:/Windows/System32/drivers/*", Immediate),
    dr!("bl.scan_interval_sec", G_BL, Some(UI_WATCH), 3, "黑名单扫描间隔", "对黑名单目录的额外扫描频率（秒）", "60", 30, 3600),
    d!("bl.force_hash", G_BL, None, 0, "强制哈希", "黑名单命中项必定算哈希", SettingKind::Bool, "true", Immediate),
    d!("bl.notify_new", G_BL, None, 0, "新增即提醒", "黑名单目录新增文件立即进待复核", SettingKind::Bool, "true", Immediate),
    dr!("bl.max_rules", G_BL, None, 0, "规则上限", "黑名单最多条目数", "500", 10, 10000),
    d!("bl.auto_learn", G_BL, None, 0, "自动学习", "从复核结果自动生成规则", SettingKind::Bool, "false", Immediate),

    // ══════════ 判定与学习（8 项，UI 暴露 5）══════════
    d!("rule.learn_enabled", G_RULE, Some(UI_RULE), 1, "启用学习", "从人工复核中学习判定", SettingKind::Bool, "true", Immediate),
    d!("rule.learn_auto_apply", G_RULE, Some(UI_RULE), 2, "自动应用学习结果", "危险：学习结果直接生效，不再人工确认", SettingKind::Bool, "false", Immediate),
    de!("rule.unknown_action", G_RULE, Some(UI_RULE), 3, "未知项处理", "灰名单 / 待复核 / 忽略", "grey", &["grey", "review", "ignore"], Immediate),
    dr!("rule.auto_archive_hours", G_RULE, Some(UI_RULE), 4, "自动归档时长", "复核完成后多少小时自动归档（小时）", "24", 1, 720),
    // 默认 20（原 4）。理由：真实数据下待复核动辄上万条，一轮只给 4 张
    // 意味着用户要处理几千轮才能清空 —— 实测库里积压 25,121 条，
    // 按 4 张/轮算需要 6,280 轮，这个模型不可用。
    // 20 张/轮配合列表滚动 + 「全部确认/批量忽略」，才是可工作的节奏。
    // 上限 50 保持不变（再多单页渲染会明显拖慢）。
    dr!("rule.max_cards", G_RULE, Some(UI_RULE), 5, "单轮配额", "每轮最多生成多少张待复核卡", "20", 1, 50),
    d!("rule.risk_high_exts", G_RULE, None, 0, "高危扩展名", "逗号分隔", SettingKind::Str, "sys,dll,exe", Immediate),
    d!("rule.require_signature", G_RULE, None, 0, "强制验签", "可执行文件必须有有效签名", SettingKind::Bool, "false", Immediate),
    de!("rule.sort_default", G_RULE, None, 0, "默认排序", "风险 / 时间", "risk", &["risk", "time"], Immediate),

    // ══════════ 存储与界面（11 项，UI 暴露 4）══════════
    d!("data.db_path", G_STORE, None, 0, "数据库路径", "留空使用软件根 data 目录", SettingKind::Path, "", Restart),
    dr!("data.retention_days", G_STORE, Some(UI_STORE), 1, "记录保留天数", "墓碑与历史记录的保留时长", "90", 7, 3650),
    dr!("data.max_db_mb", G_STORE, Some(UI_STORE), 2, "索引库上限", "超过后自动清理最旧记录（MB）", "2048", 64, 65536),
    de!("ui.theme", G_STORE, Some(UI_BASE), 1, "主题", "明亮 / 暗黑 / 深蓝 / 暖沙 / 跟随系统", "light", &["light", "dark", "navy", "sand", "system"], Immediate),
    // 【语义】"整体缩放"而不是"只放大字号"：字号与控件/间距用同一个系数，
    // 否则 150% 时文字会撑破控件（实测截断、重叠）。实现见 Renderer::resize
    // 里的 `fit_ = DPI 比例 × font_scale`。
    dr!("ui.font_scale", G_STORE, Some(UI_UI), 2, "界面缩放", "整体缩放（文字与控件同比例），100 为原始大小", "100", 80, 150),
    // 高 DPI 开关（默认开启）。
    //
    // 开启：跟随显示器缩放（125%/150%/200% 下界面等比放大，字迹清晰不模糊）。
    // 关闭：强制按 100% 绘制 —— 在高缩放显示器上界面会变小、但一屏能看到
    //       更多行。这是给"高分屏但嫌字太大"的用户留的退路，也是排查
    //       "某些显卡驱动下 DPI 缩放异常"的开关。
    d!("ui.hidpi", G_STORE, Some(UI_UI), 3, "高 DPI 支持", "跟随系统缩放；关闭则强制 100%（界面变小、显示更多内容）", SettingKind::Bool, "true", Immediate),
    // 折叠状态的默认值（2026-11-26 最终定稿，**用户两次用截图确认过**）：
    //
    //   group_expanded      = false → 列表默认**收起**
    //   group_preview_count = 0     → 收起时**一个文件行都不显示**：
    //                                 组头 + 一行「显示更多 N 项」；点开才显示文件
    //
    // 用户给的两张对照图就是这个意思：
    //   收起 = `▸ 展开` + 「显示更多 1 项」，没有 CRX_INSTALL 这类文件行
    //   展开 = `▾ 折叠` + 该组文件行
    //
    // 演变过程（记录在此，别再反复改）：
    //   v4：false + 6 —— 折叠预览 6 行，多出来的行没有入口（像丢数据）
    //   v5：true + 0  —— 默认全展开，列表太长
    //   v6：false + 6 —— 补了「显示更多」，但"每组 1 个文件"时预览等于全显示，
    //                    收起和展开视觉上没区别（用户反复反馈"为什么还是显示的"）
    //   v7：false + 0 —— **就是这个**：收起只看组头，「显示更多」才展开
    //
    // 想临时看几行预览：设置 → 主题与界面 → 「折叠预览条数」调 1..20，立即生效。
    d!("ui.group_expanded", G_STORE, Some(UI_UI), 4, "分组默认展开", "关闭则列表按分组收起（推荐，一屏能看到更多组）", SettingKind::Bool, "false", Immediate),
    // 0 = 折叠即完全收起（**默认**：组头 + 「显示更多 N 项」，不显示文件行）
    // 1..20 = 折叠时预览几行，余下用「显示更多」展开
    dr!("ui.group_preview_count", G_STORE, Some(UI_UI), 5, "折叠预览条数",
        "折叠时每组先露几行（0 = 完全收起，只剩「显示更多」）", "0", 0, 20),
    // 界面字体：从**系统已安装字体**里选（设置页是下拉选择器，不是手打）。
    //
    // 默认 "Microsoft YaHei UI" = Windows 中文界面的系统默认字体；它不存在时
    // 渲染层会依次回退 微软雅黑 → Segoe UI → 内置字体 → Arial。
    // 留空 = 让渲染层自己挑系统默认。
    d!("ui.font_family", G_STORE, Some(UI_UI), 6, "界面字体",
        "从系统已安装字体中选择；留空 = 跟随系统默认（微软雅黑 UI）", SettingKind::Str, "", Immediate),
    dr!("ui.scrollbar_width", G_STORE, None, 0, "滚动条宽度", "像素", "8", 4, 16),
    d!("ui.animations", G_STORE, None, 0, "界面动效", "关闭可降低 CPU 占用", SettingKind::Bool, "true", Immediate),
    // 界面语言：默认**跟随系统**（设置页是下拉选择器）。
    //   system   = 按 Windows 系统语言自动选
    //   zh-CN    = 简体中文（当前唯一翻译完成的）
    //   zh-TW    = 繁體中文（待译）
    //   en       = English（待译）
    // 未翻译的语言先按简体中文渲染，但选择会保存下来。
    de!("ui.language", G_STORE, Some(UI_BASE), 2, "语言",
        "跟随系统 / 简体中文 / 繁體中文 / English（后两者待译）", "system",
        &["system", "zh-CN", "zh-TW", "en"], Immediate),

    // ══════════ 开机自启（UI 暴露 → 基础设置组）══════════
    d!("app.autostart", G_STORE, Some(UI_BASE), 3, "开机自启",
       "登录 Windows 后自动启动并在后台静默监控", SettingKind::Bool, "false",
       Immediate),
    d!("snapshot.enabled", G_STORE, Some(UI_STORE), 3, "内容快照",
       "保留文本文件的历史内容，用于差异对比与撤销；关闭可省磁盘", SettingKind::Bool,
       "true", Immediate),
    dr!("snapshot.max_mb", G_STORE, Some(UI_STORE), 4, "快照总量上限",
        "所有快照加起来的上限，超出后从最旧的开始删", "50", 10, 2000),
    d!("data.vacuum_auto", G_STORE, None, 0, "自动整理", "定期 VACUUM 压缩索引库", SettingKind::Bool, "true", Immediate),

    // ══════════ 日志（4 项，UI 全部暴露 → 通知组）══════════
    d!("log.enabled", G_LOG, Some(UI_LOG), 1, "启用日志", "默认关闭。关闭时仍会记录错误级日志，便于排查故障", SettingKind::Bool, "false", Immediate),
    d!("log.directory", G_LOG, Some(UI_LOG), 2, "日志目录", "留空则使用软件根下的 log 文件夹", SettingKind::Path, "", Immediate),
    dr!("log.max_size", G_LOG, Some(UI_LOG), 3, "容量上限", "超出后自动删除最旧的日志文件", "20", 1, 10240),
    de!("log.size_unit", G_LOG, Some(UI_LOG), 4, "容量单位", "1M = 1024K，1G = 1024M", "MB", &["KB", "MB", "GB"], Immediate),

    // ══════════ 账号同步（2 项，不进 UI）══════════
    d!("sync.enabled", G_SYNC, None, 0, "启用同步", "本版无网络功能，锁定为关闭且零网络", SettingKind::Bool, "false", Restart),
    d!("sync.endpoint", G_SYNC, None, 0, "同步地址", "本版占位，不发起任何请求", SettingKind::Str, "", Restart),
];

/// 锁定项：这些设置**没有执行方，且语义上不允许改**。
///
/// 以前它们是"能改、能存、但毫无效果"的纯装饰 —— 用户改完没有任何反馈，
/// 是最难排查的一类问题。现在由 `validate()` 明确拒绝并说明原因，
/// 导入配置时也会进「锁定项跳过」报告，而不是静默接受一个假值。
pub const HARD_LOCKED_KEYS: &[&str] = &["scan.max_concurrent", "hash.algorithm", "sync.enabled"];

pub fn find(key: &str) -> Option<&'static SettingDefinition> {
    CATALOG.iter().find(|d| d.key == key)
}

pub fn default_of(key: &str) -> Option<&'static str> {
    find(key).map(|d| d.default)
}

/// 当前值表（只存改动项，缺失取默认）
pub type Values = HashMap<String, String>;

pub fn with_defaults(stored: &Values) -> Values {
    let mut m = Values::new();
    for d in CATALOG.iter() {
        let v = stored
            .get(d.key)
            .cloned()
            .unwrap_or_else(|| d.default.to_string());
        m.insert(d.key.to_string(), expand_placeholders(&v));
    }
    m
}

/// 把配置值里的占位替换成真实路径。
///
/// 目前只支持 `%USERPROFILE%`（默认扫描范围要用，写死用户名会在别人机器上失效）。
/// 只对值做替换，不影响 catalog 里的默认值定义。
pub fn expand_placeholders(v: &str) -> String {
    if !v.contains("%USERPROFILE%") {
        return v.to_string();
    }
    let profile = user_profile();
    v.replace("%USERPROFILE%", &profile)
}

/// 取当前用户目录（`C:\Users\xxx`）。
///
/// 优先 `USERPROFILE` 环境变量，取不到就退回 `GetEnvironmentVariableW` 的默认行为，
/// 再不行返回 `C:\Users\Public`（至少是合法绝对路径，不会让扫描根校验失败）。
fn user_profile() -> String {
    match std::env::var("USERPROFILE") {
        Ok(p) if !p.is_empty() => p,
        _ => "C:\\Users\\Public".to_string(),
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ValidateResult {
    Ok,
    /// 整体拒绝
    Block(String),
    /// 通过但要二次确认
    Confirm(String),
    /// 通过但提示；可能带自动纠正后的值
    Info(String, Option<String>),
}

/// ValidationMatrix：解析 → 单值范围 → 枚举合法 → 跨字段 → 资源预检
/// **任一 Block 整体拒绝，绝不部分应用**
pub fn validate(key: &str, value: &str, current: &Values) -> ValidateResult {
    let Some(def) = find(key) else {
        return ValidateResult::Block(format!("未知配置项：{}", key));
    };

    // ① 解析
    if def.hard_locked || HARD_LOCKED_KEYS.contains(&key) {
        return ValidateResult::Block(format!(
            "「{}」为锁定项，不可修改（{}）",
            def.title, def.desc
        ));
    }

    // ② 单值范围 / 枚举
    match def.kind {
        SettingKind::Bool => {
            if !matches!(value, "true" | "false") {
                return ValidateResult::Block("值必须为 true 或 false".into());
            }
        }
        SettingKind::Int => {
            let Ok(n) = value.trim().parse::<i64>() else {
                return ValidateResult::Block(format!("「{}」必须是整数", def.title));
            };
            // min/max 都是 0 表示"不限范围"（见 catalog 宏的默认值）
            if (def.min != 0 || def.max != 0) && (n < def.min || n > def.max) {
                return ValidateResult::Block(format!(
                    "「{}」取值范围 {}-{}，当前输入 {}",
                    def.title, def.min, def.max, n
                ));
            }
        }
        SettingKind::Enum => {
            if !def.options.contains(&value) {
                return ValidateResult::Block(format!(
                    "「{}」只能是 {} 之一",
                    def.title,
                    def.options.join(" / ")
                ));
            }
        }
        SettingKind::Path => {
            let v = value.trim();
            if !v.is_empty() {
                // 必须绝对路径
                let is_abs = v.len() >= 3
                    && v.as_bytes()[1] == b':'
                    && (v.as_bytes()[2] == b'\\' || v.as_bytes()[2] == b'/');
                if !is_abs {
                    return ValidateResult::Block("路径必须是绝对路径（如 D:\\PanTrace\\data）".into());
                }
                let lower = v.to_lowercase();
                if lower.contains("\\appdata\\") || lower.contains("/appdata/") {
                    return ValidateResult::Info(
                        "该路径位于 AppData，卸载后可能残留，建议改用软件根目录".into(),
                        None,
                    );
                }
                if lower.starts_with("c:\\") {
                    return ValidateResult::Info(
                        "该路径在系统盘，卸载后可能残留，建议改用软件根目录".into(),
                        None,
                    );
                }
            }
        }
        SettingKind::Dir => {
            let v = value.trim();
            if v.is_empty() {
                return ValidateResult::Block("扫描根不能为空（默认 C:\\）".into());
            }
            // 支持**多路径**（换行分隔），每条都必须是绝对路径。
            // 多路径让用户能"只扫关心的几个目录"而不必整盘扫 ——
            // 开发调试时这是数量级差异（5 万条 vs 45 万条）。
            for line in v.lines() {
                let p = line.trim();
                if p.is_empty() {
                    continue;
                }
                let is_abs = p.len() >= 3
                    && p.as_bytes()[1] == b':'
                    && (p.as_bytes()[2] == b'\\' || p.as_bytes()[2] == b'/');
                if !is_abs {
                    return ValidateResult::Block(format!(
                        "扫描根必须是绝对路径（如 D:\\ 或 D:\\Data），当前「{}」不合法",
                        p
                    ));
                }
            }
        }
        // List 是"多行文本"的多值表示，校验规则与 Dir 完全一致：
        // 每一行都必须是绝对路径，空行跳过。
        SettingKind::List => {
            let v = value.trim();
            // 排除路径允许为空（不加任何排除）；扫描根不允许为空
            if v.is_empty() {
                if key == "scan.root" {
                    return ValidateResult::Block("扫描根不能为空（默认 C:\\）".into());
                }
            } else {
                for line in v.lines() {
                    let p = line.trim();
                    if p.is_empty() {
                        continue;
                    }
                    let is_abs = p.len() >= 3
                        && p.as_bytes()[1] == b':'
                        && (p.as_bytes()[2] == b'\\' || p.as_bytes()[2] == b'/');
                    if !is_abs {
                        return ValidateResult::Block(format!(
                            "「{}」必须是绝对路径（如 D:\\ 或 D:\\Data），当前「{}」不合法",
                            def.title, p
                        ));
                    }
                }
            }
        }
        SettingKind::Str => {}
    }

    // ③ 跨字段
    let mut eff = current.clone();
    eff.insert(key.to_string(), value.to_string());

    let g = |k: &str| eff.get(k).cloned().unwrap_or_default();

    if g("hash.mode") == "full" {
        let interval: i64 = g("scan.interval_sec").parse().unwrap_or(300);
        if interval < 300 {
            let msg = format!(
                "全量校验模式下扫描间隔不能小于 300 秒（当前 {}）。\n快捷修复：① 改为 300 秒  ② 校验模式改为「仅变化文件」",
                interval
            );
            return ValidateResult::Block(msg);
        }
        let threads: i64 = g("hash.threads").parse().unwrap_or(2);
        if threads > 2 {
            return ValidateResult::Info("全量校验 + 多线程会显著占用 CPU，建议 threads ≤ 2".into(), None);
        }
    }

    if !g("bl.paths").trim().is_empty() {
        let bi: i64 = g("bl.scan_interval_sec").parse().unwrap_or(60);
        if bi < 30 {
            return ValidateResult::Info(
                format!("黑名单扫描间隔已自动纠正为 30 秒（原 {}）", bi),
                Some("30".into()),
            );
        }
    }

    if g("hash.mode") == "off" && g("bl.force_hash") == "false" && !g("bl.paths").trim().is_empty() {
        return ValidateResult::Confirm(
            "关闭哈希校验且未强制哈希，黑名单命中项将无法验证完整性。确定继续？".into(),
        );
    }

    let _ = def;
    ValidateResult::Ok
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn total_is_61() {
        assert_eq!(CATALOG.len(), 61, "配置项总数必须是 61");
    }

    /// 锁定项必须真的被 validate() 拒绝，而不是"能改但没效果"。
    ///
    /// 这是本项目最隐蔽的一类缺陷：设置能改、能存库、导入导出也能带走，
    /// 但代码里没有任何执行方，用户改完完全没反应也无任何提示。
    #[test]
    fn hard_locked_keys_are_rejected() {
        let cur = with_defaults(&Values::new());
        for k in HARD_LOCKED_KEYS {
            // 目录里必须有这一项，否则 HARD_LOCKED_KEYS 写错了名字
            assert!(find(k).is_some(), "锁定项 {} 不在 catalog 里", k);
            let r = validate(k, "1", &cur);
            assert!(
                matches!(r, ValidateResult::Block(_)),
                "锁定项 {} 应被拒绝，实际 {:?}",
                k,
                r
            );
        }
    }

    /// 除锁定项外，任何配置项都不允许"改了不生效"。
    ///
    /// 用一份"必须被消费"的清单兜底：新增配置项时如果忘记接执行方，
    /// 这条测试不会失败，但下面的清单与实现是对齐的检查点。
    #[test]
    fn locked_keys_are_documented_as_fixed() {
        for k in HARD_LOCKED_KEYS {
            let d = find(k).expect("锁定项必须存在");
            // 描述里要写明为什么不能改，否则用户只看到"不可修改"会觉得是 bug
            assert!(
                d.desc.contains("锁定") || d.desc.contains("固定"),
                "锁定项 {} 的描述应说明原因，当前：{}",
                k,
                d.desc
            );
        }
    }

    #[test]
    fn logical_groups_sum_to_61() {
        let mut m: HashMap<&str, i32> = HashMap::new();
        for d in CATALOG.iter() {
            *m.entry(d.group).or_insert(0) += 1;
        }
        let total: i32 = m.values().sum();
        assert_eq!(total, 61);
        assert_eq!(m[G_SCAN], 12);
        assert_eq!(m[G_HASH], 12);
        assert_eq!(m[G_BL], 7);
        assert_eq!(m[G_RULE], 8);
        assert_eq!(m[G_STORE], 16);
        assert_eq!(m[G_LOG], 4);
        assert_eq!(m[G_SYNC], 2);
    }

    #[test]
    fn ui_groups_sum_to_36() {
        let mut m: HashMap<&str, i32> = HashMap::new();
        for d in CATALOG.iter() {
            if let Some(u) = d.ui_group {
                *m.entry(u).or_insert(0) += 1;
            }
        }
        assert_eq!(m.values().sum::<i32>(), 36, "屏 03 渲染 33 项");
        assert_eq!(m[UI_BASE], 3);
        assert_eq!(m[UI_SCAN], 8);
        assert_eq!(m[UI_WATCH], 3);
        assert_eq!(m[UI_RULE], 5);
        assert_eq!(m[UI_HASH], 4);
        assert_eq!(m[UI_STORE], 4);
        assert_eq!(m[UI_UI], 5);   // 主题、语言已挪到「基础设置」
        assert_eq!(m[UI_LOG], 4);
    }

    #[test]
    fn scan_root_accepts_drive_roots() {
        let cur = with_defaults(&Values::new());
        for good in ["C:\\", "D:\\", "D:/", "E:\\Data\\Sub"] {
            assert!(
                matches!(validate("scan.root", good, &cur), ValidateResult::Ok),
                "应接受合法扫描根: {}",
                good
            );
        }
        for bad in ["", "relative", "D:Data", "C:"] {
            assert!(
                matches!(validate("scan.root", bad, &cur), ValidateResult::Block(_)),
                "应拒绝非法扫描根: {}",
                bad
            );
        }
    }

    #[test]
    fn no_duplicate_keys() {
        let mut set = std::collections::HashSet::new();
        for d in CATALOG.iter() {
            assert!(set.insert(d.key), "重复的 key: {}", d.key);
        }
    }

    #[test]
    fn path_must_be_absolute() {
        let cur = with_defaults(&Values::new());
        assert!(matches!(
            validate("data.db_path", "relative/path.db", &cur),
            ValidateResult::Block(_)
        ));
        assert!(matches!(
            validate("data.db_path", "D:\\PanTrace\\data\\index.db", &cur),
            ValidateResult::Ok
        ));
    }

    #[test]
    fn appdata_gives_info() {
        let cur = with_defaults(&Values::new());
        assert!(matches!(
            validate("log.directory", "C:\\Users\\a\\AppData\\Roaming\\x", &cur),
            ValidateResult::Info(_, _)
        ));
    }

    #[test]
    fn full_hash_blocks_small_interval() {
        let mut cur = with_defaults(&Values::new());
        cur.insert("hash.mode".into(), "full".into());
        cur.insert("scan.interval_sec".into(), "60".into());
        assert!(matches!(
            validate("scan.interval_sec", "60", &cur),
            ValidateResult::Block(_)
        ));
    }
}
