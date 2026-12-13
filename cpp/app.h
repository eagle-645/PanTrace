// 应用状态与主窗口
#pragma once
#include <windows.h>
#include <shellapi.h>   // NOTIFYICONDATAW / Shell_NotifyIconW（系统托盘）
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ui.h"

namespace pt {

// ════════════════════════════════════════════════
// 数据模型（与后端 JSON 字段一一对应）
// ════════════════════════════════════════════════

struct Summary {
    int addSeries[9]{};
    int modSeries[9]{};
    int delSeries[9]{};
    int64_t prevAdd = 0, prevMod = 0, prevDel = 0;
    int64_t renamed = 0;
    int64_t reviewTotal = 0, reviewHigh = 0, reviewMid = 0;
    int64_t baseline = 0, lastScanMs = 0, lastScanTs = 0, skippedRounds = 0, nextScanMin = 5;
    /// 距下次定时扫描剩余秒数（后端调度器真实值）。-1 = 定时扫描已关闭。
    /// 状态栏「下次扫描 mm:ss」用它渲染，不再写死字符串。
    int64_t nextScanSec = -1;
    /// 调度器累计自动扫描次数 / 待处理监控事件数（诊断用，可显示在状态栏 tooltip）
    int64_t autoScanCount = 0, pendingEvents = 0;
    // 状态栏真实计数（后端查询得出，不写死）
    int64_t hashCount = 0, hashBytes = 0, whitelistCount = 0;
    // scan
    int pct = 0, scanState = 0;
    std::string currentPath;
    int64_t stEntries = 0, stUnstable = 0, stSkipped = 0, stHashed = 0;
    int stepNow = 0, stepTotal = 3;
    float elapsedSec = 0;
    int64_t total() const { return prevAdd + prevMod + prevDel; }
};

struct ChangeRow {
    /// 变更记录自身的唯一 id（changes.id）。
    ///
    /// 【为什么需要它】选中态以前用 fileId 判定，但同一个文件可以有多条
    /// 变更记录（先新增再修改、删除后重建…），它们的 fileId 完全相同 ——
    /// 于是选中一条会把同路径的几条全部点亮。用 changeId 才是真正唯一。
    int64_t changeId = 0;
    int64_t fileId = 0;
    std::string name;
    std::string kind; // added / modified / deleted / renamed
    uint64_t size = 0;
    int64_t sizeDelta = 0;
    bool hasDelta = false;
    int64_t mtime = 0;
    std::string verdict;
    /// 该行是否命中白名单（后端 `white` 字段），用于「逐条展开」放行判断
    bool whiteHit = false;
    // 以下为基准图直接给出的展示文本（有则优先用，避免二次格式化产生偏差）
    std::string sizeText;
    std::string timeText;
    std::string tag;   // 行内角标：新/可执行、扩展名不符…
};

struct ChangeGroup {
    int64_t dirKey = 0;
    std::string path;
    int count = 0;
    int addCount = 0, modCount = 0, delCount = 0;   // 分组徽标用；为 0 时按 rows 统计
    int64_t lastTs = 0;
    bool alert = false;
    std::vector<ChangeRow> rows;
    bool collapsed = false;
};

struct ReviewCard {
    std::string id, level, title, path, entryType, source;
    /// 后端原始判定值（high / mid / ignored）。
    ///
    /// `level` 只有 high/mid/low 三档，而「已忽略」chip 里的卡片本身是
    /// `verdict='ignored'`、`level` 会被后端归成 low；只看 level 会把它们
    /// 显示成"轻微"。徽标文案用这个字段判断。
    std::string verdict;
    int64_t ts = 0;
    uint64_t size = 0;
    bool signed_ = false;
    // 基准图卡片第 3 行是"标签 + 值"的多列元数据，不是一句话
    std::string sizeText;      // "1.2 MB" / "512 KB +48 KB"
    std::string typeText;      // "sys 类型"
    std::string signText;      // "无签名"
    std::string srcText;       // "来源 重扫比对"
};

struct ArchiveRow {
    std::string dot, text, verdict;
    int64_t ts = 0;
};

struct Board {
    int high = 0, mid = 0, ignored = 0;
    std::vector<ReviewCard> cards;
    std::vector<ArchiveRow> archive, folded;
    int trend14[14]{};
    int quotaCap = 4, quotaUsed = 0, quotaPct = 0;
    int oldestHours = 0;
    std::vector<std::string> rules;
};

struct SettingItem {
    std::string key, title, desc, type, value, effect;
    std::string defaultValue;   // 来自 catalog，重置用
    int64_t min = 0, max = 0;
    std::vector<std::string> options;
    bool hardLocked = false, dangerous = false;
    // 编辑态
    bool focused = false;
    bool error = false;
    std::string errorMsg;
    std::string editBuf;
};

struct SettingGroup {
    std::string uiGroup;
    std::vector<SettingItem> items;
};

struct NavSumRow {
    std::string k, v;
};

struct Settings {
    std::vector<SettingGroup> groups;
    std::vector<NavSumRow> navsum;
    int progressPct = 0;
};

struct FileDetail {
    bool valid = false;
    int64_t fileId = 0;
    std::string path, name, entryType, verdict, reason;
    uint64_t size = 0;
    int64_t sizeDelta = 0;
    int64_t mtime = 0;
    int64_t firstSeen = 0;
    uint32_t attrs = 0;
    bool watched = false;
    std::string hashValue, hashAlgo;
    bool hashOk = false;
    uint64_t hashSize = 0;
    int64_t hashMtime = 0;
    std::string signStatus;    // signed / unsigned / invalid / unknown
    std::string signText;      // "签名有效" / "无签名" / ...（真实 WinVerifyTrust 结果）
    std::string signPath;      // 已验签的路径，避免同一文件重复验签
    struct TL { int64_t ts; std::string kind, text; };
    std::vector<TL> timeline;

    // ── 内容差异（0.3.0 新增，快照层支撑）────────────────────
    ///
    /// `status` 说明这份差异能不能看：
    ///   ok        → lines 有内容，正常渲染
    ///   noold     → 没有旧版本快照（新文件 / 快照功能没开 / 二进制）
    ///   deleted   → 文件已删除，只能显示旧内容，没有新内容
    ///   binary    → 不是文本文件
    ///   toolarge  → 超过单文件快照上限
    ///   empty     → 内容相同（只有元数据变了）
    std::string diffStatus;
    int diffAdded = 0;   // 新增行数
    int diffRemoved = 0; // 删除行数
    /// 每一行：type = 0 上下文 / 1 新增 / 2 删除；
    /// oldNo / newNo 为 0 表示该侧没有行号。
    struct DiffLine { int type; int oldNo; int newNo; std::string text; };
    std::vector<DiffLine> diffLines;
    bool diffTruncated = false; // 行数过多被截断
};

struct NavCounts {
    int64_t review = 0, watchlist = 0, rules = 0, indexMb = 0, timeline = 0;
    int64_t whitelist = 0; // 白名单条目数（watch_list 真实行数）
    int64_t recent = 0;    // 近 7 天变更数（统计报表角标）
};

struct LogRow {
    int64_t ts = 0;
    std::string tag, text;
};

// ════════════════════════════════════════════════
// UI 状态（《控件契约表》§1）
// ════════════════════════════════════════════════

// 列表页（侧栏「监控名单 / 判定规则 / 索引库」共用一套渲染）
struct ListRowUI {
    int64_t id = 0;
    std::string a, b, c;
    int enabled = -1; // -1 = 该行不适用开关；0/1 = 规则启用状态
};

// 统计报表（屏 05）
struct ReportData {
    /// 每日总数 / 分类型趋势，长度 = days（7 / 14 / 30，由用户切换）
    std::vector<int> trend;
    /// 0=新增 1=修改 2=删除（改名不进堆叠图）
    std::vector<int> kindTrend[3];
    int64_t kinds[4]{};  // 本周期：新增 / 修改 / 删除 / 改名
    int64_t prev[4]{};   // 上一周期，用于 KPI 环比
    std::vector<std::pair<std::string, int64_t>> verdicts;
    /// 热点：扩展名 Top5 / 目录 Top5（降序）
    std::vector<std::pair<std::string, int64_t>> exts;
    std::vector<std::pair<std::string, int64_t>> dirs;
    int64_t dbMb = 0, baseline = 0, changes = 0, hashCount = 0, hashBytes = 0;
    int days = 7;
};

enum class Screen { Overview, Review, Settings, Scan, List, Report };
enum class ScanState { Idle = 0, Running = 1, Paused = 2, Cancelled = 3 };
enum class FilterKind { All = 0, Added = 1, Modified = 2, Deleted = 3, Renamed = 4, Untracked = 5 };
// List     = 概览的分组卡片视图（默认）
// Stream   = 变更流的平铺视图：一行一条，不分组不折叠
// Timeline = 时间轴视图（按天分组）
enum class ViewMode { List, Stream, Timeline };
enum class ThemeMode { System, Light, Dark };

struct AppState {
    Screen screen = Screen::Overview;
    bool dark = false;
    ThemeMode themeMode = ThemeMode::Light;
    Skin skin = Skin::Light;      // 用户选择（可能是 System）
    bool osDark = false;          // 系统当前深浅，供 System 解析
    bool skinMenuOpen = false;    // 皮肤下拉菜单

    ScanState scanState = ScanState::Idle;
    int scanPct = 0;
    std::string curPath;

    FilterKind filter = FilterKind::All;
    ViewMode viewMode = ViewMode::List;
    int navSel = 0;              // 侧栏选中：0概览 1变更流 2时间轴 3待复核 4-7 其它
    int64_t selFileId = 0;      // 当前选中文件的 file_id（详情面板按它查）
    /// 当前选中**变更记录**的 id（changes.id）。
    /// 选中态判定用它而不是 selFileId：同一文件的多条变更共享 fileId，
    /// 用 fileId 会把同路径的几条一起点亮。0 = 未选中。
    int64_t selChangeId = 0;

    // ── 「添加」弹层（判定规则 / 监控名单共用） ──────────────────
    //
    // 自绘 modal：项目没有系统输入框（Win32 无 InputBox），而且列表页
    // 需要"输入 + 选等级"两步，用系统对话框反而拼不出来。
    bool addDlgOpen = false;
    int  addDlgKind = 1;        // 0 = 监控名单，1 = 判定规则
    std::string addDlgBuf;      // 用户输入的路径 / 匹配模式
    int  addDlgCaret = 0;       // 光标位置（UTF-8 字节）
    int  addDlgLevel = 1;       // 规则等级：0=high 1=mid 2=low（名单不用）
    std::string addDlgErr;      // 校验失败提示
    /// 规则测试结果（kind == 2 时有效）。
    /// verdict/ruleId 是最终生效的判定；hits 是所有命中的规则，
    /// 用户能看出"哪几条规则都命中了、最后是高的那条赢"。
    std::string testVerdict;
    int64_t testRuleId = 0;
    bool testBlacklist = false;
    bool testHighExt = false;
    bool testCatalog = false;
    bool testHasResult = false;
    struct TestHit { int64_t id; std::string pattern, verdict; };
    std::vector<TestHit> testHits;

    // ── 多路径列表（0.4.0）：扫描根 / 排除路径）─────────────
    /// 已展开的列表设置 key（空 = 全部折叠，只显示前 3 条）
    std::string listExpandedKey;
    /// 列表展开进度（0 = 收起，1 = 展开）。用动画插值，让高度平滑变化，
    /// 而不是从 3 条直接跳到 5 条导致下方内容瞬移。
    float listFoldT = 0.0f;
    /// 待删除确认：列表 key + 条目索引（-1 = 无待确认）
    std::string delConfirmKey;
    int delConfirmIdx = -1;

    // ── 当前文本输入光标（IME 定位用） ──────────────────────────
    //
    // 由 drawSearchBox / drawAddDialog 每帧按**实际绘制位置**写入。
    // 之前 IME 定位是"从 hits 里找搜索框矩形 + 硬编码 y"，一旦当前页没有
    // 搜索框（列表页、弹层输入）就找不到 → 返回 0 → 候选框飘到左上角。
    // 改成记录真实光标矩形后，位置永远跟着画出来的光标走。
    float caretX = 0, caretY = 0, caretH = 0;   // 逻辑坐标
    bool caretValid = false;
    float listScroll = 0;
    float inspScroll = 0;
    float listContentH = 0;      // 列表内容总高（drawList 每帧写回）
    float inspContentH = 0;      // 检查器内容总高（drawInspector 每帧写回）
    int dragScroll = 0;          // 1=正在拖列表滚动条
    float dragScrollY = 0;
    float dragScrollVal = 0;
    bool scrollbarHot = false;
    std::string searchText;
    /// 搜索历史（最近 10 条，最新的在前）。
    ///
    /// 持久化到 ui-state.json —— 这是"使用习惯"不是"业务数据"，
    /// 跟窗口宽度、皮肤放在一起比塞进数据库更合适（库属于用户资产，
    /// UI 偏好属于本机状态，迁移时不该带走）。
    std::vector<std::string> searchHistory;
    /// 历史下拉是否展开
    bool searchHistOpen = false;
    /// 下拉里当前高亮项（-1 = 无）
    int searchHistSel = -1;

    // ── 搜索与筛选（真实可用：输入 + 关键词过滤 + 判定/时间下拉）
    std::string searchBox;      // 当前获得焦点的搜索框："top" / "review" / "settings"；空 = 无焦点
    // ── 键盘导航（Tab / Shift+Tab / Enter） ─────────────────────
    //
    // 立即模式 UI 没有控件树，Tab 只能按**绘制顺序**走：App::hit() 每生效一次
    // 就把该命中区下标推进 tabOrder，Tab 只移动 tabIndex。这样不用改任何
    // 已有控件代码，顺序也正好等于视觉从上到下。
    std::vector<int> tabOrder;   // hits 的下标，按绘制顺序
    int tabIndex = -1;           // -1 = 没有键盘焦点
    bool tabNavActive = false;   // 用过 Tab 才画焦点环（鼠标用户不该看到）
    int searchCaret = 0;        // 光标在 searchText 里的字节位置（UTF-8 边界）
    bool searchSelAll = false;  // Ctrl+A 全选态：下一次输入/退格直接替换全部
    /// 鼠标拖选：按下时的字节位置（-1 = 没在拖）。与 searchCaret 组成选区。
    int searchDragAnchor = -1;
    /// 拖选产生的选区 (from, to)，字节位置；from == to 表示无选区。
    /// 与 searchSelAll 互斥：拖选时 searchSelAll 置 false。
    int searchSelFrom = 0;
    int searchSelTo = 0;
    int filterVerdict = 0;      // 0 全部 / 1 高危 / 2 提醒 / 3 轻微 / 4 白名单
    int filterRange = 0;        // 0 全部 / 1 今天 / 2 近 7 天
    bool verdictMenuOpen = false;
    bool rangeMenuOpen = false;
    // 白名单折叠（默认开）：命中 watch_list 目标的变更行不显示
    bool hideWhite = true;
    int64_t foldedCount = 0;
    /// 白名单折叠的「逐条展开」：记录被用户单独放出来的路径。
    ///
    /// 背景：折叠原本只有一个整批开关（点工具条切换），用户想看被折叠的
    /// 某一两条时必须整体关掉折叠 —— 结果列表里瞬间混进成百上千条噪音。
    /// 现在保留整批开关，另外允许把某条路径加入"例外"，它就会单独显示。
    ///
    /// 存的是完整路径（大小写不敏感比较），前端过滤，不改 SQL 语义。
    std::vector<std::string> whitePeek;
    // 盘符下拉（设置页「扫描根」用，数据来自 pt_list_volumes）
    bool volMenuOpen = false;
    float volMenuX = 0, volMenuY = 0;

    // ── 设置页字段内联编辑（int / path / string）
    //
    // 【背景】以前设置页只有 bool（开关）和 enum（分段按钮）能操作。
    // `int`（扫描间隔、深度上限、CPU 上限…）、`path`（数据库/日志目录）、
    // `string`（黑名单路径、高危扩展名…）的输入框只画出来，**没有任何
    // 点击入口** —— 用户根本改不了这些配置，只能手动改数据库。
    // `Act::SetInt` / `Act::SetPath` 两个枚举值定义了却全项目零使用，
    // 正是这个功能规划过但从未实现的证据。
    //
    // 实现方式是"内联编辑"：点字段 → 该字段进入编辑态并接管键盘输入，
    // 回车/失焦提交，Esc 放弃。不引入弹窗，避免多一层状态机。
    /// 正在编辑的配置 key（空 = 无字段在编辑）
    std::string setEditKey;
    /// 编辑中的文本缓冲（提交前不影响真实配置）
    std::string setEditBuf;
    /// 编辑光标（字节位置）
    int setEditCaret = 0;
    /// 最近一次提交失败的提示（显示在字段下方，直到用户再次编辑）
    std::string setEditError;
    std::vector<std::string> volumes;
    /// 每个盘的可读剩余空间（与 `volumes` 同下标），如 "剩余 42.3 GB / 共 238 GB"
    std::vector<std::string> volumeFreeText;
    /// 每个盘的剩余比例（0..1），用于"快满了"标红提示
    std::vector<float> volumeFreeRatio;
    // 轻提示（Toast）：动作反馈，2.5 秒后自动消失
    std::string toast;
    int64_t toastUntil = 0;
    // 索引库页的内存统计（pt_mem_stats）
    int64_t memCommitMb = 0, memWorkingMb = 0;

    // ── 界面配置（ui.* 六项，此前只有 catalog 条目、没有任何执行方）
    // ui.font_scale：字体缩放百分比（80–150，100 = 原始）
    int uiFontScale = 100;
    // ui.scrollbar_width：列表滚动条宽度（像素，4–16）
    int uiScrollbarWidth = 8;
    // ui.animations：界面动效开关（关闭后 Toast/环进度不做渐入）
    bool uiAnimations = true;
    // 系统高对比度（WM_SETTINGCHANGE 时重读）。
    // 注意：系统的"减少动画"偏好**刻意不生效** —— 动效是本产品的一部分，
    // 静默关掉会让人以为功能坏了；要关请用上面的 uiAnimations。
    bool osHighContrast = false;
    // ui.group_expanded：列表分组是否默认展开。
    // **默认收起**（用户明确要求）：一屏能看到更多分组，需要细节再点开。
    bool uiGroupExpanded = false;
    // ui.group_preview_count：收起时预览几行（默认 6），其余行用卡片底部的
    // 「显示更多 N 项」展开。0 = 收起时一行都不显示。
    // ui.group_preview_count：收起时预览几行。默认 **0 = 完全收起**
    // （组头 + 一行「显示更多 N 项」，不显示文件行；点开才显示内容）。
    int uiGroupPreview = 0;
    // ui.font_family：界面字体（系统字体族名；空 = 系统默认）
    //
    // 以前字体写死：优先加载软件根 `fonts/` 里的 Noto Sans CJK，系统字体只是
    // 兜底。现在改成默认跟随系统，并允许在设置里从**系统已安装字体**中选。
    // 这里存的是"用户选择值"，Renderer 里存的才是"实际生效的族名"
    // （选了一个不存在的名字时会回退，见 FontBank::init）。
    // 空串 = 跟随系统默认（设置页显示「（系统默认）」）
    std::string uiFontFamily;
    // 字体选择下拉：是否展开 / 滚动位置 / 列表缓存（枚举一次就够，几百项）
    bool fontMenuOpen = false;
    float fontMenuScroll = 0;
    float fontMenuX = 0, fontMenuY = 0;
    std::vector<std::string> fontFamiliesCache;
    // 界面语言下拉（底部栏地球按钮 + 设置页「语言」行共用一套菜单）
    //   langMenuFromSettings = false → 锚在底部栏上方
    //   true                        → 锚在设置页控件下方
    bool langMenuOpen = false;
    bool langMenuFromSettings = false;
    float langMenuX = 0, langMenuY = 0;
    /// 报表时间窗（7 / 14 / 30 天），与后端 pt_set_report_days 同步
    int reportDays = 7;
    // ui.language：界面语言选择值
    //   system  = 跟随 Windows 系统语言（默认）
    //   zh-CN / zh-TW / en = 显式指定
    // 翻译还没接，非简体先按简体渲染，但选择会保存。
    std::string uiLanguage = "system";
    // ui.hidpi：是否跟随系统 DPI 缩放（默认开启）。
    // 关闭后强制按 100% 绘制：高分屏上界面变小、但一屏能看到更多行，
    // 也是排查"某显卡驱动下 DPI 缩放异常"的开关。
    bool uiHiDpi = true;
    /// 用户手动切换过的分组折叠状态（dir_key → 是否折叠）。
    ///
    /// 以前 `refreshChanges()` 每次都把 collapsed 重置成「默认值」，用户点开
    /// 或收起一个组之后，随便触发一次刷新（改筛选、搜索、扫描结束）就全部
    /// 复位，表现为"点了跟没点一样"。这里记住用户的显式选择，刷新时覆盖默认。
    std::vector<std::pair<int64_t, bool>> groupCollapseOverride;
    /// 记住某个分组当前的折叠状态（点击折叠/展开时调用）
    void rememberGroupCollapse(int64_t dirKey, bool collapsed) {
        for (auto& kv : groupCollapseOverride) {
            if (kv.first == dirKey) {
                kv.second = collapsed;
                return;
            }
        }
        groupCollapseOverride.emplace_back(dirKey, collapsed);
    }
    // 下拉菜单锚点（drawTools 每帧写入，菜单层在列表之后绘制，保证不被盖住）
    float vdMenuX = 0, vdMenuY = 0, rgMenuX = 0, rgMenuY = 0;

    // ── 列表页（监控名单 / 判定规则 / 索引库）
    int listKind = 0;           // 0 名单 / 1 规则 / 2 归档 / 3 索引库统计
    int listOffset = 0;
    float listScrollY = 0;

    std::string selReviewId;
    /// 待复核列表滚动偏移与内容总高
    ///
    /// 以前待复核页硬编码只画 4 张卡、不支持滚动，而 `rule.max_cards`
    /// 允许最多 50 张 —— 超过 4 张的部分用户永远看不到。
    float revScroll = 0;
    float revContentH = 0;
    /// 待复核「按风险/按时间」排序下拉是否展开
    bool reviewSortMenuOpen = false;
    int reviewSort = 0; // 0 risk, 1 time
    /// 待复核 chips 筛选：-1 全部（高危+提醒）/ 0 高危 / 1 提醒 / 2 已忽略。
    ///
    /// 这个值会作为 `level` 传给 `pt_get_review_board_ex`，**由 SQL 过滤**。
    /// 以前 chips 的 hit 是 `Act::None`（纯装饰），搜索也只在前端过滤
    /// 已加载的 ≤20 张卡，库里有几万条时等于搜不到。
    int reviewFilter = -1;
    /// 「稍后处理」暂缓的卡片 id：本次运行内不再显示，可一键恢复。
    ///
    /// 之所以做成会话级而不是写库：`changes` 表没有"暂缓到什么时候"的字段，
    /// 加字段要动 schema + 迁移 + 到期扫描，收益远大于成本。会话级已经能
    /// 解决"这张卡我现在不想看、但也不想给它定性"的真实需求。
    std::vector<std::string> revDeferred;
    /// 批量确认/忽略的二次确认状态：0 未武装 / 1 已武装"全部确认" / 2 已武装"批量忽略"。
    ///
    /// 以前点一下就把**全库**待复核（可能上万条）一次性定性，且没有撤销，
    /// 误点一次代价极高。现在第一次点击只是"武装"，按钮变成红色确认态，
    /// 10 秒内再点一次才真正执行。
    int batchArm = 0;
    int64_t batchArmUntil = 0;
    /// 页面切换动画起始时间（GetTickCount64，0 = 没有正在进行的动画）
    int64_t navAnimStart = 0;

    std::string setGroup = "基础设置";
    /// 日志实际使用目录（启动时从 pt_get_log_dir 取一次）。
    ///
    /// 为什么不每帧调 FFI：绘制是每帧都跑的，跨 FFI 边界 + 锁 ctx 开销没意义；
    /// 这个值只在启动和用户改 log.directory 时才会变。
    std::string logActualDir;
    /// 设置页内容总高（绘制时写入）。用于给滚轮算上限 ——
    /// 以前只有 setScroll 没有上限，滚过头内容会被推出可视区，只剩一片空白。
    float setContentH = 0;
    float setScroll = 0;

    // 交互反馈
    float mouseX = 0, mouseY = 0;
    // 最近一次点击的逻辑坐标（ripple 从点击点扩散用；不进 UI 状态机）
    float clickX = 0, clickY = 0;
    bool mouseDown = false;
    /// 上一帧鼠标所在位置对应的「悬停目标签名」。
    ///
    /// 【为什么需要它】以前 onMouseMove 里只要坐标变了就 `InvalidateRect`，
    /// 而一次整窗重绘要 15~32 ms。鼠标从别处移到分组头上，Windows 会连发
    /// 几十个 WM_MOUSEMOVE，**每一个都排队触发一次 30ms 的重绘**，点击消息
    /// 只能排在后面 —— 用户体感就是"点了要等一秒才展开"。
    ///
    /// 现在只在"悬停的东西真的换了"（换到另一行 / 另一个按钮 / 离开列表）
    /// 才重绘：同一行内移动签名不变，不重绘。配合 hit id + arg 生成，
    /// 行悬停高亮、按钮悬停高亮都仍然正确。
    std::string hoverSig;

    // 分隔条拖动（0=无，1=侧栏，2=检查器）
    int dragPane = 0;
    float dragStartX = 0, dragStartW = 0;
    bool hoveringSplitter = false;
};

// ════════════════════════════════════════════════
// 命中区域（立即模式：绘制时登记，点击时匹配）
// 这样能保证"按键 → 函数 → 参数"三者永不脱节
// ════════════════════════════════════════════════

enum class Act {
    None,
    // 导航
    NavOverview, NavStream, NavTimeline, NavReview, NavWatchlist, NavRules, NavIndex, NavReport,
    // 顶栏 / 扫描
    StartScan, PauseScan, CancelScan, MenuExpand,
    Theme, OpenSettings, CollapseScan,
    SkinPick, SkinMenu,
    // 列表
    Filter, ViewToggle, SelectRow, ToggleGroup, MetricCard, ScrollList,
    // 搜索 / 筛选（顶栏搜索框 + 判定/时间下拉）
    SearchFocus, SearchClear, VerdictMenu, RangeMenu, MenuPick, ArchiveOpen,
    // 白名单折叠 / 盘符下拉
    ToggleFold, VolMenu, VolPick,
    /// 白名单「逐条展开」：把某条被折叠的路径单独放行 / 收回。
    /// sarg 是完整路径（size > 16 时走字符串参数，见 HitItem::sarg）。
    WhitePeek, WhiteUnpeek,
    // 列表页（名单 / 规则 / 归档 / 索引库）
    ListAction, ListPage, ReclaimNow,
    // 「添加」弹层：打开 / 切换等级 / 提交 / 取消
    AddOpen, AddLevel, AddSubmit, AddCancel, AddTest,
    // 多路径列表（0.4.0）：添加 / 浏览选择 / 删除 / 折叠 / 删除确认
    ListAdd, ListBrowse, ListDel, ListFold, ListDelConfirm, ListDelCancel,
    // 判定
    Verdict, Whitelist, Watch, Locate, Export, CopyPath,
    // 设置
    SetGroup, SetBool, SetEnum, SetInt, SetPath, Browse, SetHeadReset, ExportSettings, ImportSettings,
    /// 设置页字段内联编辑：点击字段进入编辑态（sarg = 配置 key）
    SetEditBegin, SetEditCommit, SetEditCancel,
    /// 待复核卡片点击 → 选中（sarg = 卡片 id）
    RevSelect, ReviewSortMenu, ReviewSortPick,
    /// 待复核 chips 筛选（arg = -1 全部 / 0 高危 / 1 提醒 / 2 已忽略）。
    /// 以前三个 chip 的 hit 是 `Act::None`，点了完全没反应，纯装饰。
    ReviewChip,
    /// 「稍后处理」：把某张卡暂缓到本次运行结束（sarg = 卡片 id）。
    ReviewDefer,
    /// 恢复全部暂缓的卡片
    ReviewUndefer,
    /// 待复核批量操作：全部确认 / 批量忽略（第一次点击只是"武装"，第二次才执行）
    BatchConfirm, BatchIgnore,
    /// 点击检查器哈希框 → 复制完整 SHA-256（sarg = 原始哈希值）
    CopyHash,
    /// 界面字体下拉：打开列表 / 选中某个系统字体（arg = 列表下标）
    FontMenu, FontPick,
    /// 界面语言下拉：打开列表 / 选中某个语言（arg = 0 简体 / 1 繁体 / 2 English）
    LangMenu, LangPick,
    /// 报表时间窗切换（arg = 7 / 14 / 30 天）
    ReportRange,
    /// 报表热点行点击（arg: 0=目录 / 1=扩展名；sarg = 过滤值）
    ReportHotspot,
};

struct HitItem {
    std::string id;
    float x = 0, y = 0, w = 0, h = 0;
    Act act = Act::None;
    int64_t arg = 0;
    std::string sarg;
    bool alive = true;

    bool contains(float px, float py) const {
        return alive && px >= x && px < x + w && py >= y && py < y + h;
    }
};

// ════════════════════════════════════════════════
// App
// ════════════════════════════════════════════════

class App {
public:
    bool create(HINSTANCE inst, const std::wstring& root);
    int run();

    // 数据
    Summary summary;
    Board board;
    Settings settings;
    FileDetail detail;
    NavCounts nav;
    std::vector<ChangeGroup> groups;
    std::vector<LogRow> logs;
    int64_t changesTotal = 0;

    // 列表页 / 报表数据
    std::vector<ListRowUI> listRows;
    int64_t listTotal = 0;
    ReportData report;

    AppState st;
    Renderer r;
    std::wstring rootDir;
    std::wstring exeDir;
    std::string dbOverride; // 由 main 解析 --db 后填入
    int winW = 0, winH = 0; // --size：强制客户区逻辑尺寸（0 = 默认尺寸）
    /// `--dpi`：强制 DPI 比例（0 = 跟随窗口所在显示器）。验收高 DPI 渲染用。
    float dpiOverride = 0.0f;
    std::string lastError;
    bool needRedraw = true;
    /// 绘制计数与累计耗时（验收用：`--dump-draws` 导出）
    ///
    /// 排查"点击有延迟"时必须知道**到底重绘了多少帧**：
    /// 如果一次鼠标扫过触发几十帧、每帧 30 ms，WM_PAINT 的积压就会让
    /// 后续的点击消息排队 —— 这正是"点一下等一秒"的物理来源。
    int64_t drawCount = 0;
    double drawTotalMs = 0;
    /// onMouseMove 里判定"需要重绘"的次数（验收用：`--sweep` 统计）
    int64_t hoverRepaintReqs = 0;
    /// 上次因"悬停变化"重绘的时间戳（GetTickCount64）。
    ///
    /// 【为什么需要节流】悬停高亮变化会触发一次整窗重绘，实测 ~25 ms。
    /// 鼠标划过列表时 Windows 连发几十个 WM_MOUSEMOVE，若每个都重绘，
    /// 重绘工作会连续积压几百毫秒 —— 点击消息排在这些重绘后面，
    /// 用户体感就是"点一下要等一秒"。这里限制到最多 ~33 帧/秒。
    int64_t lastHoverRepaintMs = 0;
    /// 实际调用 InvalidateRect 的次数（节流之后，验收用）
    int64_t invalidateCount = 0;
    bool backendReady = false;

    // 本帧的可点击区域（每帧 clear 后由绘制代码登记）
    std::vector<HitItem> hits;
    /// 本帧主区绘制时的横向平移（页面切换动画）。
    ///
    /// 只有**主区**的绘制被平移了，侧栏 / 顶栏不动，所以命中区也必须只对
    /// 主区补偿：`draw()` 在画主区前置为实际偏移、画完清零，`hit()` 读它。
    float pageOffset_ = 0.0f;
    void hit(const char* id, float x, float y, float w, float h, Act a, int64_t arg = 0,
             const std::string& sarg = std::string());

    // 刷新（拉 FFI）
    void refreshSummary();
    void refreshNav();
    void refreshChanges();
    void refreshBoard();
    void refreshSettings();
    void syncTitlebarTheme();
    void applySkin(Skin s);
    void onOsThemeChanged();
    /// 重读系统无障碍偏好（只关心高对比度）。
    void refreshOsAccessibility();
    /// 动画总开关的唯一入口（受 uiAnimations 控制，不叠加系统偏好）。
    void applyAnimEnabled();
    /// 把某个路径"找出来"：切到变更流并按文件名过滤。拖放走这条路。
    void focusPath(const std::string& path);
    /// 每帧绘制开始时清空 Tab 顺序（由 draw 调用）。
    void resetTabOrder();
    // ── 「添加」弹层的行为 ──────────────────────────────────
    void addDlgOpenFor(int kind);   // 打开（kind: 0=名单 1=规则）
    void addDlgClose();
    void addDlgSubmit();
    bool addDlgKey(int vk, bool ctrl);      // 返回 true = 已消费
    bool addDlgChar(wchar_t ch);            // 返回 true = 已消费
    /// 执行规则测试（调用 pt_test_rule 并填充 test* 字段）
    void runRuleTest();
    /// 往多路径列表里追加一条（先校验绝对路径）
    void listAppend(const std::string& key, const std::string& path);
    /// 从多路径列表里删除第 idx 条并立即提交
    void listRemoveAt(const std::string& key, int idx);
    float searchCaretScreenX() const;
    /// 把 IME 组合窗口与候选框定位到当前输入光标处。
    /// 没有输入焦点（caretValid=false）时什么都不做 —— 宁可不动，
    /// 也不要像以前那样把候选框甩到 (0,0)。
    void updateImePos(HWND h);
    void persistUiState();
    void persistPaneWidths();
    void loadPaneWidths();
    void refreshLogs();
    void refreshDetail(int64_t fileId);
    /// 加载某条变更的内容差异（changeId 是 changes 表主键）
    void loadDiffFor(int64_t changeId);
    /// 记录一条搜索历史（去重、提前、截到 10 条、落盘）
    void rememberSearch(const std::string& q);
    void refreshList();
    void refreshReport();
    void openList(int kind);
    void handleTextChar(wchar_t ch);
    void setToast(const std::string& msg);
    void applyTheme(bool dark);

    // 动作
    void startScan();
    void pauseScan();
    void cancelScan();
    void setVerdict(const std::string& id, const std::string& v);
    void addWhitelist(const std::string& path);
    void toggleWatch(const std::string& path, bool on);
    void locate(const std::string& path);
    void exportReport();
    void setSetting(const std::string& key, const std::string& value, SettingItem* item);
    /// 读取并应用 ui.* 六项（字体缩放 / 滚动条宽度 / 动效 / 分组展开 / 预览行数 / 语言）
    void applyUiSettings();
    /// 页面切换动画：当前主区横向偏移（未开启动效 / 无动画时为 0）
    float pageSlide() const;
    /// 开始一次页面切换动画（切屏时调用；`ui.animations` 关闭时什么都不做）
    void beginNavAnim();
    /// 字体缩放后，如果客户区小于"最小逻辑尺寸 × 生效比例"，把窗口放大到够用。
    ///
    /// 字体缩放做的是整体缩放（和 DPI 缩放同一条路径），因此 150% 时
    /// 需要 1.5 倍的像素宽度才能排下同样的布局。窗口不够大时界面会被挤坏，
    /// 这里按显示器工作区上限自动补足。
    void ensureMinWindowForZoom();
    /// 点在搜索框里的 x 坐标 → searchText 字节位置（点哪停哪 + 拖选）
    /// 参数是搜索框的 (x, w) 而不是 HitItem，避免依赖 hits 容器的迭代器类型。
    int caretFromClickOnSearch(float boxX, float boxW, float x);

    // ── 设置页字段内联编辑（int / path / string）
    /// 进入某字段的编辑态（预填当前值，光标置末尾）
    void beginSetEdit(const std::string& key, const std::string& curValue);
    /// 提交编辑：走校验矩阵，失败则保留编辑态并显示原因
    void commitSetEdit();
    /// 放弃编辑
    void cancelSetEdit();
    /// 编辑态下处理字符输入（返回 true 表示已消费）
    bool setEditHandleChar(wchar_t ch);
    /// 编辑态下处理按键（返回 true 表示已消费）
    bool setEditHandleKey(int vk, bool ctrl);
    // group 为空 = 全部恢复默认；返回实际写入的项数
    int resetSettings(const std::string& group);
    void exportSettings();
    // 配置导出/导入（无对话框版本，供 CLI 验收与文件对话框共用）
    // 返回 true 成功；失败时 err 给出原因。
    bool exportSettingsTo(const std::string& path, std::string& err);
    // 返回已应用项数；<0 表示整体失败（文件不存在/非法 JSON）。report 为人类可读摘要。
    int importSettingsFrom(const std::string& path, std::string& report);
    void importSettings();

    // 命中测试与事件
    void onMouseMove(float x, float y);
    void onMouseDown(float x, float y);
    void onMouseUp(float x, float y);
    void onMouseWheel(float x, float y, int delta);
    void onKey(int vk, bool ctrl);
    void onClick(float x, float y);

    void draw();
    /// 分段绘制耗时（`--profile-draw` 用）：返回每段耗时文本
    void profileDraw(std::string& out);
    void tick(); // 150 ms 定时器
    /// 页面切换动画帧（动画期间由 16 ms 定时器驱动；结束后自行 KillTimer）
    void tickAnim();

    // --demo：用设计稿数据填充界面，便于和基准图逐像素比对（不写数据库）
    void loadDemo();
    /// --demo 模式：报表页也用样例数据（真实库数据太稀时看不出设计效果）
    bool demoMode = false;

    HWND hwnd() const { return hwnd_; }

private:
    HWND hwnd_ = nullptr;

    // ── 系统托盘 ────────────────────────────────────────────────
    // 监控工具的价值在"长期在后台看着"，所以点 ✕ 默认收到托盘而非退出。
    // 真退出走托盘菜单「退出」或 Ctrl+Q。
    // 系统 caret 是否已创建。自绘界面用它给输入法一个锚点。
    bool caretCreated_ = false;
    NOTIFYICONDATAW nid_{};
    bool trayAdded_ = false;
    bool trayHintShown_ = false;   // "已收到托盘"提示只弹一次
    void addTrayIcon();
    void removeTrayIcon();
    void showTrayMenu();
    void restoreFromTray();
    static HICON makeTrayIcon(int size);
    HINSTANCE inst_ = nullptr;
    HDC hdc_ = nullptr;

    void layoutClient();
    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
};

// 屏幕绘制
void drawSidebar(App& a);
void drawTopbar(App& a);
void drawOverview(App& a);
void drawReview(App& a);
void drawSettings(App& a);
void drawScan(App& a);
void drawList(App& a);
void drawReport(App& a);
void drawScannerInspector(App& a);
void drawInspector(App& a);

// ── 界面语言（ui.language）
//
// 选项顺序固定：0 = 跟随系统（默认）、1 = 简体中文、2 = 繁體中文、3 = English。
// 翻译还没接，后三种/英文先按简体渲染，但选择值会保存。
struct LangOption {
    const char* code;   // 存进 settings 的值
    const char* label;  // 菜单里显示的名字
    const char* note;   // 右侧小字（"待译" 之类），空 = 不显示
};
/// 语言选项表（4 项，顺序固定）
const LangOption* langOptions();
int langOptionCount();
/// 选择值 → 选项下标（找不到返回 0 = 跟随系统）
int langIndexOf(const std::string& code);
/// Windows 系统语言（"zh-TW" / "zh-CN" / "en"）
std::string systemLanguage();
/// 实际生效的语言：选择是 system 时解析成系统语言
std::string effectiveLanguage(const std::string& selected);
/// 语言显示名（简体中文 / 繁體中文 / English）
const char* langDisplayName(const std::string& code);
/// 在 (x,y) 处画语言下拉菜单（向上/向下由调用方给锚点）
void drawLangMenu(App& a, float x, float y, float w);

// 工具
std::string fmtInt(int64_t v);
std::string fmtSize(uint64_t bytes);
std::string fmtDelta(int64_t d);
std::string fmtTime(int64_t unixMs);
std::string fmtAgo(int64_t unixMs);

} // namespace pt
