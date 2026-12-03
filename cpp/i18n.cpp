#include "i18n.h"

#include "i18n_table.h"

#include <string>
#include <unordered_map>
#include <windows.h>
#include <cstdarg>
#include <cstdio>

namespace pt {
namespace i18n {


namespace {

// 当前语言：zh-CN / zh-TW / en（空 = 按 zh-CN 处理）
std::string g_lang = "zh-CN";
// 是否是"需要查表"的语言（zh-CN 时整个翻译短路）
bool g_active = false;


// ════════════════════════════════════════════════════════════════════
// 词条表
//
// 分组按界面：外壳 / 概览 / 待复核 / 设置 / 扫描 / 列表 / 报表 / 通用。
// 新增文案时把原文加进来即可；没加的会原样显示简体，不影响运行。
// ════════════════════════════════════════════════════════════════════
// 词条查表：数据在 i18n_table.cpp（由 scripts/gen_i18n.py 生成）
//
// 这里把静态数组建成一次性的 hash map，避免每条都线性扫 131 项。
const std::unordered_map<std::string, Entry>& table() {
    static const std::unordered_map<std::string, Entry> t = [] {
        std::unordered_map<std::string, Entry> m;
        m.reserve((size_t)entryCount() * 2);
        for (int i = 0; i < entryCount(); i++) {
            const Entry& e = kEntries[i];
            m.emplace(e.zhCN, e);
        }
        return m;
    }();
    return t;
}

// 繁体：字符级映射兜底
//
// 繁体的词条覆盖有限（几百条跟不上 631 个唯一串），所以再加一层**逐字转换**：
// 常见简→繁字一一对应。它不可能 100% 正确（一简对多繁时有歧义，如「发」→
// 「發/髮」），但对 UI 短句足够好，且比"整句没翻译、显示简体"体验好。
//
// 词条表命中时优先用词条（人工译过，准确）；未命中才走字符映射。
struct CharPair {
    const char* simp;
    const char* trad;
};
const CharPair kTradPairs[] = {
    {"变", "變"}, {"更", "更"}, {"概", "概"}, {"览", "覽"}, {"时", "時"}, {"间", "間"},
    {"轴", "軸"}, {"复", "複"}, {"核", "核"}, {"审", "審"}, {"规", "規"}, {"则", "則"},
    {"数", "數"}, {"据", "據"}, {"库", "庫"}, {"索", "索"}, {"引", "引"}, {"统", "統"},
    {"计", "計"}, {"报", "報"}, {"表", "表"}, {"设", "設"}, {"置", "置"}, {"监", "監"},
    {"控", "控"}, {"名", "名"}, {"单", "單"}, {"扫", "掃"}, {"描", "描"}, {"频", "頻"},
    {"率", "率"}, {"与", "與"}, {"哈", "哈"}, {"希", "希"}, {"占", "佔"}, {"用", "用"},
    {"清", "清"}, {"理", "理"}, {"主", "主"}, {"题", "題"}, {"界", "界"}, {"面", "面"},
    {"通", "通"}, {"知", "知"}, {"删", "刪"}, {"除", "除"}, {"改", "改"}, {"添", "添"},
    {"加", "加"}, {"文", "文"}, {"件", "件"}, {"目", "目"}, {"录", "錄"}, {"路", "路"},
    {"径", "徑"}, {"大", "大"}, {"小", "小"}, {"类", "類"}, {"型", "型"}, {"签", "簽"},
    {"名", "名"}, {"校", "校"}, {"验", "驗"}, {"关", "關"}, {"闭", "閉"}, {"开", "開"},
    {"启", "啟"}, {"动", "動"}, {"态", "態"}, {"暂", "暫"}, {"停", "停"}, {"继", "繼"},
    {"续", "續"}, {"取", "取"}, {"消", "消"}, {"完", "完"}, {"成", "成"}, {"正", "正"},
    {"在", "在"}, {"已", "已"}, {"当", "當"}, {"前", "前"}, {"配", "配"}, {"额", "額"},
    {"风", "風"}, {"险", "險"}, {"分", "分"}, {"布", "佈"}, {"布", "佈"}, {"为", "為"},
    {"什", "什"}, {"么", "麼"}, {"是", "是"}, {"这", "這"}, {"处", "處"}, {"议", "議"},
    {"建", "建"}, {"最", "最"}, {"早", "早"}, {"一", "一"}, {"条", "條"}, {"堆", "堆"},
    {"积", "積"}, {"项", "項"}, {"待", "待"}, {"处", "處"}, {"高", "高"}, {"危", "危"},
    {"提", "提"}, {"醒", "醒"}, {"忽", "忽"}, {"略", "略"}, {"批", "批"}, {"量", "量"},
    {"全", "全"}, {"部", "部"}, {"确", "確"}, {"认", "認"}, {"检", "檢"}, {"索", "索"},
    {"没", "沒"}, {"有", "有"}, {"本", "本"}, {"轮", "輪"}, {"都", "都"}, {"白", "白"},
    {"内", "內"}, {"或", "或"}, {"未", "未"}, {"触", "觸"}, {"及", "及"}, {"普", "普"},
    {"可", "可"}, {"查", "查"}, {"看", "看"}, {"归", "歸"}, {"档", "檔"}, {"显", "顯"},
    {"示", "示"}, {"更", "更"}, {"多", "多"}, {"系", "系"}, {"噪", "噪"}, {"声", "聲"},
    {"折", "摺"}, {"叠", "疊"}, {"处", "處"}, {"建", "建"}, {"峰", "峰"}, {"值", "值"},
    {"该", "該"}, {"段", "段"}, {"没", "沒"}, {"记", "記"}, {"录", "錄"}, {"总", "總"},
    {"命", "命"}, {"中", "中"}, {"会", "會"}, {"自", "自"}, {"类", "類"}, {"跑", "跑"},
    {"次", "次"}, {"即", "即"}, {"可", "可"}, {"到", "到"}, {"层", "層"}, {"去", "去"},
    {"来", "來"}, {"源", "源"}, {"人", "人"}, {"工", "工"}, {"调", "調"}, {"整", "整"},
    {"热", "熱"}, {"点", "點"}, {"多", "多"}, {"存", "存"}, {"储", "儲"}, {"覆", "覆"},
    {"盖", "蓋"}, {"基", "基"}, {"线", "線"}, {"算", "算"}, {"上", "上"}, {"传", "傳"},
    {"任", "任"}, {"何", "何"}, {"容", "容"}, {"不", "不"}, {"口", "口"}, {"径", "徑"},
    {"无", "無"}, {"载", "載"}, {"入", "入"}, {"定", "定"}, {"标", "標"}, {"记", "記"},
    {"重", "重"}, {"复", "複"}, {"制", "製"}, {"粘", "粘"}, {"贴", "貼"}, {"识", "識"},
    {"别", "別"}, {"图", "圖"}, {"标", "標"}, {"颜", "顏"}, {"色", "色"}, {"字", "字"},
    {"体", "體"}, {"语", "語"}, {"言", "言"}, {"简", "簡"}, {"体", "體"}, {"繁", "繁"},
    {"译", "譯"}, {"默", "默"}, {"认", "認"}, {"回", "回"}, {"退", "退"}, {"到", "到"},
    {"览", "覽"}, {"浏", "瀏"}, {"磁", "磁"}, {"盘", "盤"}, {"选", "選"}, {"择", "擇"},
    {"是", "是"}, {"否", "否"}, {"确", "確"}, {"定", "定"}, {"取", "取"}, {"消", "消"},
};
} // namespace

// 命令行强制语言：非空时 setLanguage() 不再改变语言
std::string g_forced;

void setLanguage(const std::string& code) {
    // 被 --lang 强制时忽略常规调用，否则 applyUiSettings 会把语言改回去
    if (!g_forced.empty()) return;
    g_lang = code.empty() ? "zh-CN" : code;
    // zh-CN 时原文即结果，整个翻译短路（零开销）
    g_active = (g_lang != "zh-CN");
}

void forceLanguage(const std::string& code) {
    g_forced = code;
    g_lang = code.empty() ? "zh-CN" : code;
    g_active = (g_lang != "zh-CN");
}

const std::string& language() { return g_lang; }
bool active() { return g_active; }

/// 逐字简 → 繁（只用于繁体，且只在词条未命中时兜底）
/// 数值 + 单位的组合串（"5 分钟" / "12 层" / "0.5 秒" / "378 项"）
///
/// 这类串是后端用 format! 拼出来的（数字后面接中文单位），整串查表永远不中。
/// 这里做一次**后缀替换**：只在串里有数字时才动，且只动结尾那个已知单位。
/// 属于"猜"的范畴，所以只用于英文（繁体本来就靠逐字映射，不需要）。
static std::string unitize(const std::string& s) {
    static const struct { const char* zh; const char* en; } kUnits[] = {
        {" 分钟", " min"},  {" 小时", " h"},   {" 秒钟", " s"},  {" 秒", " s"},
        {" 毫秒", " ms"},   {" 层", " levels"}, {" 天", " days"}, {" 周", " weeks"},
        {" 个月", " months"}, {" 项", " items"}, {" 条", " rows"}, {" 个目录", " folders"},
        {" 个文件", " files"}, {" 个", ""},     {" 次", " times"},
    };
    // 必须先有数字，避免把"（系统默认）"这类误伤
    bool hasDigit = false;
    for (char ch : s) { if (ch >= '0' && ch <= '9') { hasDigit = true; break; } }
    if (!hasDigit) return s;

    // 先做几个"前后缀词"替换（时间轴这类是「今天 19:20 最近」拼出来的）
    static const struct { const char* zh; const char* en; } kAffix[] = {
        {"今天 ", "Today "},   {"昨天 ", "Yesterday "}, {" 今天", " today"},
        {" 最近", " recent"},   {" 历史记录", " history"}, {" 首次", " first"},
        {" · 纳入基线", " · into baseline"}, {" · 建立基线", " · baseline built"},
    };
    std::string out = s;
    for (const auto& a : kAffix) {
        const std::string from(a.zh);
        size_t p = 0;
        while ((p = out.find(from, p)) != std::string::npos) {
            out.replace(p, from.size(), a.en);
            p += std::strlen(a.en);
        }
    }

    for (const auto& u : kUnits) {
        const std::string suf(u.zh);
        if (out.size() > suf.size() && out.compare(out.size() - suf.size(), suf.size(), suf) == 0) {
            return out.substr(0, out.size() - suf.size()) + u.en;
        }
    }
    return out;
}

static std::string toTraditional(const std::string& s) {
    // 把简繁对照做成前缀树没必要：这里量级是 200 个二元组，
    // 对 631 个串 × 平均 15 字节直接线性查即可（翻译结果有缓存，见 translate）
    std::string out;
    out.reserve(s.size() + 16);
    size_t i = 0;
    while (i < s.size()) {
        // UTF-8 三字节中文字符
        const unsigned char c0 = (unsigned char)s[i];
        size_t step = 1;
        if (c0 >= 0xF0) step = 4;
        else if (c0 >= 0xE0) step = 3;
        else if (c0 >= 0xC0) step = 2;
        if (i + step > s.size()) { out.append(s, i, s.size() - i); break; }

        bool hit = false;
        if (step == 3) {
            const std::string ch = s.substr(i, 3);
            for (const auto& p : kTradPairs) {
                if (ch == p.simp) {
                    out += p.trad;
                    hit = true;
                    break;
                }
            }
        }
        if (!hit) out.append(s, i, step);
        i += step;
    }
    return out;
}

std::string translate(const std::string& zhCN) {
    // 逃生阀：设 PT_I18N_OFF=1 时完全关闭翻译（排查渲染问题时用）
    static const bool kOff = [] {
        char buf[8] = {};
        return GetEnvironmentVariableA("PT_I18N_OFF", buf, sizeof buf) > 0;
    }();
    if (kOff || !g_active || zhCN.empty()) return zhCN;
    // 不翻译时也要返回**独立副本**：调用方常常是 `const char* -> std::string`
    // 的临时对象，返回引用会悬空（详见 i18n.h 的注释）。
    if (!g_active || zhCN.empty()) return zhCN;

    // 翻译结果缓存：界面每帧要翻同一个串上千次，不缓存会明显掉帧。
    // key 里带语言，切语言时旧条目自然不再命中。
    static std::unordered_map<std::string, std::string> cache;
    static std::string cacheLang;
    if (cacheLang != g_lang) {
        cache.clear();
        cacheLang = g_lang;
    }

    const std::string key = g_lang + '\x01' + zhCN;
    auto it = cache.find(key);
    // 命中时按值**拷贝**返回：外面拿到的是独立对象，生命周期可控
    if (it != cache.end()) return it->second;

    std::string out;
    const auto& t = table();
    auto e = t.find(zhCN);
    if (e != t.end()) {
        // 词条命中：繁体 / 英文优先用人工译法
        if (g_lang == "zh-TW") out = e->second.zhTW;
        else out = e->second.en;
    } else if (g_lang == "zh-TW") {
        // 未命中且是繁体 → 字符映射兜底
        out = toTraditional(zhCN);
    } else {
        // 未命中且是英文 → 先试「数值+单位」规则，再原样返回
        // （宁可显示中文，也不显示空白）
        out = unitize(zhCN);
    }
    if (out.empty()) out = zhCN;

    cache.emplace(key, out);   // 存一份给下次命中
    return out;                // 返回的是本地副本，安全
}

std::string fmtf(const char* fmt, ...) {
    if (!fmt || !*fmt) return std::string();
    // 模板本身也走查表：命中就用译文模板，否则用原文
    const std::string tmpl = translate(fmt);

    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    // 先量长度（vsnprintf 传 nullptr 返回所需长度，C99 语义）
    const int need = vsnprintf(nullptr, 0, tmpl.c_str(), ap);
    va_end(ap);

    std::string out;
    if (need > 0) {
        out.resize((size_t)need + 1);
        vsnprintf(&out[0], (size_t)need + 1, tmpl.c_str(), ap2);
        out.resize((size_t)need);   // 去掉 vsnprintf 写的结尾 \0
    }
    va_end(ap2);
    return out;
}

} // namespace i18n
} // namespace pt
