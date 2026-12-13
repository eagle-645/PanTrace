// 屏 03 设置
#include "app.h"
#include "i18n.h"
#include "diag.h"
#include "anim.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace pt {

// 前置声明：drawSettings 里要调它，定义在文件末尾
void drawListDeleteConfirm(App& a);
// 设置页也要画「添加」弹层（多路径列表的 + 添加 会打开它）
void drawAddDialog(App& a);

// 局部调暗（与 ui.cpp 里的同名静态函数各自独立）
static SkColor dim(SkColor c, float k) {
    uint32_t a = (c >> 24) & 0xFF;
    uint32_t rr = (uint32_t)(((c >> 16) & 0xFF) * k);
    uint32_t gg = (uint32_t)(((c >> 8) & 0xFF) * k);
    uint32_t bb = (uint32_t)((c & 0xFF) * k);
    return (a << 24) | (rr << 16) | (gg << 8) | bb;
}

static const char* kGroups[] = {"基础设置", "扫描与频率", "名单管理", "判定与复核",
                                "哈希与索引", "占用与清理", "主题与界面", "通知"};

/// 枚举值的**中文显示名**。
///
/// 存储值与配置导出仍然保持英文（`off` / `changed` / `full` / `system` …）：
/// 那是 Rust 侧 validate() 和运行时逻辑依赖的字面量，改了会把老配置读废。
/// 这里只决定界面显示什么。
///
/// 之前这些段控显示的是原始英文（off / changed / full、system / light / dark、
/// grey / review / ignore），与满屏中文界面不搭，用户看不懂。
static std::string enumLabel(const std::string& key, const std::string& value) {
    // ui.theme
    if (key == "ui.theme") {
        if (value == "system") return "跟随系统";
        if (value == "light") return "明亮";
        if (value == "dark") return "暗黑";
        if (value == "navy") return "深蓝";
        if (value == "sand") return "暖沙";
    }
    // hash.mode
    if (key == "hash.mode") {
        if (value == "off") return "关闭";
        if (value == "changed") return "仅变化";
        if (value == "full") return "全量";
    }
    // rule.unknown_action
    if (key == "rule.unknown_action") {
        if (value == "grey") return "灰名单";
        if (value == "review") return "待复核";
        if (value == "ignore") return "忽略";
    }
    // hash.recalc_policy
    if (key == "hash.recalc_policy") {
        if (value == "auto") return "自动";
        if (value == "manual") return "手动";
    }
    // rule.sort_default
    if (key == "rule.sort_default") {
        if (value == "risk") return "按风险";
        if (value == "time") return "按时间";
    }
    // log.size_unit（KB/MB/GB 本来就是单位，不用翻）
    return value;
}

/// 画一个"可内联编辑"的字段，并处理编辑态的光标与错误提示。
///
/// 抽出来是因为 int 和 path/string 两个分支的这段逻辑几乎完全一样
/// （编辑态判定、值来源、光标闪烁、错误文案），重复写两遍容易改一处漏一处。
///
/// `align`：int 右对齐（数字好看），path/string 左对齐。
/// `drawErrX/drawErrW`：错误提示的横向范围（两类字段宽度不同）。
static void drawEditableField(App& a, const SettingItem& it, float x, float y, float w,
                              float h, const char* placeholder, Align align, const char* typeId,
                              float errX, float errW) {
    Renderer& r = a.r;
    const Theme& t = r.t();
    const bool editing = (a.st.setEditKey == it.key);
    const std::string shown = editing ? a.st.setEditBuf : it.value;

    // 多行值（`scan.root` 默认是 5 个目录）在单行框里只显示第一行，
    // 后面跟上省略标记与条数，否则用户看不出"这里其实有好几条路径"。
    std::string display = shown;
    int extraLines = 0;
    if (shown.find('\n') != std::string::npos) {
        const size_t nl = shown.find('\n');
        // 统计非空行数
        for (char ch : shown) {
            if (ch == '\n') extraLines++;
        }
        std::string first = shown.substr(0, nl);
        char sfx[32];
        snprintf(sfx, sizeof sfx, i18n::translate("  … +%d 条").c_str(), extraLines);
        display = first + sfx;
    }

    drawField(r, x, y, w, h, display.c_str(), placeholder, editing, it.error, align);
    a.hit(typeId, x, y, w, h, Act::SetEditBegin, 0, it.key);

    if (editing) {
        // 光标位置：右对齐时从右边往回数，左对齐时从左边往里数
        const float textY = y + h * 0.5f;
        const float pad = 8.0f;
        const std::string pre =
            shown.substr(0, (size_t)std::max(0, a.st.setEditCaret));
        const float preW = r.textWidth(pre.c_str(), 11, FW::Regular);
        float cx;
        if (align == Align::Right) {
            const float totalW = r.textWidth(shown.c_str(), 11, FW::Regular);
            cx = x + w - pad - totalW + preW;
        } else {
            cx = x + pad + preW;
        }
        // 闪烁（500 ms 一个周期）
        if (((GetTickCount() / 500) & 1) == 0) {
            r.fill(cx, textY - 7.5f, 1.5f, 15, t.Lime, 1);
        }
        // 校验失败原因（保留在字段下方，直到用户重新编辑）
        if (!a.st.setEditError.empty() && errW > 0) {
            r.textEllipsis(a.st.setEditError.c_str(), errX, y + h + 3, errW, 9.5f,
                           t.CoralText, FW::Regular);
        }
    }
}

// 设置导航图标（16×16 线稿自绘，不依赖图标字体码位）
static void drawSetGlyph(Renderer& r, int idx, float bx, float by, SkColor c) {
    switch (idx) {
        case 0: {  // 基础设置：齿轮（8 个齿的简化画法 + 中心孔）
            r.ring(bx + 8, by + 8, 4.4f, c, 1.3f);
            r.circle(bx + 8, by + 8, 1.6f, c);
            // 四个方向的齿：上/下/左/右
            r.line(bx + 8, by + 1.6f, bx + 8, by + 3.4f, c, 1.4f);
            r.line(bx + 8, by + 12.6f, bx + 8, by + 14.4f, c, 1.4f);
            r.line(bx + 1.6f, by + 8, bx + 3.4f, by + 8, c, 1.4f);
            r.line(bx + 12.6f, by + 8, bx + 14.4f, by + 8, c, 1.4f);
            break;
        }
        case 1: {  // 扫描与频率：圆环 + 扫线
            r.ring(bx + 8, by + 8, 5.5f, c, 1.2f);
            r.line(bx + 8, by + 8, bx + 11.5f, by + 4.5f, c, 1.3f);
            break;
        }
        case 2: {  // 名单管理：三横线
            for (int i = 0; i < 3; i++)
                r.line(bx + 2, by + 4.5f + i * 4.0f, bx + 14, by + 4.5f + i * 4.0f, c, 1.2f);
            break;
        }
        case 3: {  // 判定与复核：盾牌 + 勾
            std::vector<SkPoint> p = {SkPoint::Make(bx + 8, by + 1.5f),
                                      SkPoint::Make(bx + 13.5f, by + 3.8f),
                                      SkPoint::Make(bx + 13.5f, by + 7.5f),
                                      SkPoint::Make(bx + 8, by + 14.5f),
                                      SkPoint::Make(bx + 2.5f, by + 7.5f),
                                      SkPoint::Make(bx + 2.5f, by + 3.8f),
                                      SkPoint::Make(bx + 8, by + 1.5f)};
            r.polyline(p, c, 1.2f);
            break;
        }
        case 4: {  // 哈希与索引：井号
            r.line(bx + 5.5f, by + 2.5f, bx + 4.0f, by + 13.5f, c, 1.2f);
            r.line(bx + 11.0f, by + 2.5f, bx + 9.5f, by + 13.5f, c, 1.2f);
            r.line(bx + 2.5f, by + 6.0f, bx + 13.5f, by + 6.0f, c, 1.2f);
            r.line(bx + 2.0f, by + 10.0f, bx + 13.0f, by + 10.0f, c, 1.2f);
            break;
        }
        case 5: {  // 占用与清理：条形图
            r.fill(bx + 2.5f, by + 8.0f, 2.6f, 5.5f, c, 0.6f);
            r.fill(bx + 6.7f, by + 4.5f, 2.6f, 9.0f, c, 0.6f);
            r.fill(bx + 10.9f, by + 6.5f, 2.6f, 7.0f, c, 0.6f);
            break;
        }
        case 6: {  // 主题与界面：半明半暗圆
            r.ring(bx + 8, by + 8, 5.5f, c, 1.2f);
            r.line(bx + 8, by + 2.5f, bx + 8, by + 13.5f, c, 1.2f);
            break;
        }
        default: {  // 通知：铃铛
            std::vector<SkPoint> b = {SkPoint::Make(bx + 4.0f, by + 11.0f),
                                      SkPoint::Make(bx + 4.5f, by + 5.5f),
                                      SkPoint::Make(bx + 8.0f, by + 2.5f),
                                      SkPoint::Make(bx + 11.5f, by + 5.5f),
                                      SkPoint::Make(bx + 12.0f, by + 11.0f)};
            r.polyline(b, c, 1.2f);
            r.line(bx + 3.0f, by + 11.0f, bx + 13.0f, by + 11.0f, c, 1.2f);
            r.circle(bx + 8, by + 13.0f, 1.2f, c);
            break;
        }
    }
}

// ════════════════════════════════════════════════
// 语言下拉菜单（设置页「语言」行 + 底部栏地球按钮共用）
//
// (x, y) 是菜单左上角。设置页把 y 放在行控件下方；底部栏把 y 放在按钮上方
// （向上弹），由调用方决定。
// ════════════════════════════════════════════════
void drawLangMenu(App& a, float x, float y, float w) {
    Renderer& r = a.r;
    const Theme& t = r.t();
    const int n = langOptionCount();
    const float rowH = 30;
    const float mh = 10 + (float)n * rowH;

    r.fill(x, y, w, mh, t.Card, 9);
    r.stroke(x, y, w, mh, t.Line3, 9, 1);
    // 面板自身吞掉点击，避免"点面板空白"把菜单关了
    a.hit("lang-menu", x, y, w, mh, Act::None);

    for (int i = 0; i < n; i++) {
        const LangOption& o = langOptions()[i];
        const float iy = y + 5 + (float)i * rowH;
        const bool sel = (langIndexOf(a.st.uiLanguage) == i);
        const bool hov = (a.st.mouseX >= x && a.st.mouseX < x + w && a.st.mouseY >= iy &&
                          a.st.mouseY < iy + rowH - 2);
        if (sel) r.fill(x + 4, iy, w - 8, rowH - 4, t.BlueBg, 5);
        else if (hov) r.fill(x + 4, iy, w - 8, rowH - 4, t.Hover, 5);

        r.text(o.label, x + 14, iy + 19, 11.5f, sel ? t.Ink : t.Ink2,
               sel ? FW::Medium : FW::Regular);

        // 右侧小字：跟随系统显示"当前解析结果"，未翻译的显示"待译"
        std::string right;
        if (i == 0) {
            right = langDisplayName(effectiveLanguage(a.st.uiLanguage));
        } else {
            right = o.note;
        }
        if (!right.empty()) {
            r.text(right.c_str(), x + w - 30, iy + 19, 9, t.Faint, FW::Regular, Align::Right);
        }
        if (sel) {
            std::vector<SkPoint> ck = {SkPoint::Make(x + w - 22, iy + 15),
                                       SkPoint::Make(x + w - 19, iy + 18.5f),
                                       SkPoint::Make(x + w - 13, iy + 10)};
            r.polyline(ck, t.Blue, 1.6f);
        }
        a.hit("lang-pick", x + 4, iy, w - 8, rowH - 4, Act::LangPick, (int64_t)i);
    }
}


void drawSettings(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    // ── 设置导航（x=216, w=196）
    float nx = layout::MainX;
    float nw = layout::SetNavW;
    r.fill(nx, 58, nw, layout::StatusY - 58, t.Side);
    r.vline(nx + nw - 0.5f, 58, layout::StatusY - 58, t.Line2);

    r.text("设 置", nx + 12, 78, 11.5f, t.Faint, FW::Bold, Align::Left, 0.15f * 11.5f);

    float ny = 92;
    for (int i = 0; i < 8; i++) {
        bool on = (a.st.setGroup == kGroups[i]);

        if (on) {
            r.fill(nx + 8, ny, nw - 16, 29, t.Card, 6);
            r.stroke(nx + 8, ny, nw - 16, 29, t.Line, 6, 1);
        }
        drawSetGlyph(r, i, nx + 12, ny + 7, on ? t.LimeInk : t.Muted);
            // kGroups[i] 同时是"分组键"（下面 uiGroup == kGroups[i] 要用它匹配），
            // 所以绘制时要**显式翻译**，但绝不改动 kGroups 本身
            // —— 之前直接让 r.text 自动翻译，结果键被换掉、匹配失败、整页空白。
            r.text(i18n::translate(kGroups[i]).c_str(), nx + 34, ny + 19, 11.5f,
                   on ? t.Ink : t.Ink3, on ? FW::Medium : FW::Regular, Align::Left, 0,
                   /*raw=*/true);
        // 项数不显示（2026-12-07 用户要求）：导航里每个分组右边的数字是冗余的 ——
        // 点进去就知道有几项，那个数字只是噪声，还占导航宽度。

        a.hit("set-group", nx + 8, ny, nw - 16, 29, Act::SetGroup, i, kGroups[i]);
        ny += 31;
    }

    // 配置摘要（底部）
    float ay = layout::StatusY - 176;
    r.hline(nx + 8, ay, nw - 16, t.Line2);
    r.text("当 前 配 置", nx + 14, ay + 16, 9.5f, t.Faint, FW::Bold, Align::Left, 0.15f * 9.5f);
    float ry = ay + 28;
    for (size_t i = 0; i < a.settings.navsum.size() && i < 6; i++) {
        r.text(a.settings.navsum[i].k.c_str(), nx + 14, ry + 12, 10, t.Faint, FW::Regular);
        r.textEllipsis(a.settings.navsum[i].v.c_str(), nx + nw - 14, ry + 12, 90, 9.5f, t.Ink3,
                       FW::Medium, Align::Right);
        ry += 17;
    }
    r.fill(nx + 14, ry + 6, nw - 28, 3, t.Card3, 2);
    r.fill(nx + 14, ry + 6, (nw - 28) * (float)a.settings.progressPct / 100.0f, 3, t.Lime2, 2);

    // ── 主区（x=412, w=656）
    float mx = layout::MainX + layout::SetNavW;
    float mw = layout::SetMainW;
    r.fill(mx, 58, mw, layout::StatusY - 58, t.Bg);

    // 分区标题
    r.fill(mx, 58, mw, 44, t.Bg);
    r.hline(mx, 101.5f, mw, t.Line2);
    r.text(a.st.setGroup.c_str(), mx + 18, 78, 13, t.Ink, FW::Medium);
    // 导出 / 重置
    float bx = mx + mw - 18;
    bx -= 64;
    drawBtnSecondary(r, bx, 67, 64, 26, "导出", false);
    a.hit("set-head-export", bx, 67, 64, 26, Act::Export);
    bx -= 70;
    drawBtnSecondary(r, bx, 67, 64, 26, "重置", false);
    a.hit("set-head-reset", bx, 67, 64, 26, Act::SetHeadReset, 0, a.st.setGroup);

    // ── 设置行
    float cy = 102 - a.st.setScroll;
    const float rowH = layout::SRowH;
    const float innerX = mx + 18;
    const float innerW = mw - 36;

    for (auto& g : a.settings.groups) {
        if (g.uiGroup != a.st.setGroup) continue;

        // 搜索过滤（顶栏「搜索设置项」）：标题/说明/配置键包含关键词才显示
        auto lower = [](std::string s) {
            for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
            return s;
        };
        const std::string q = lower(a.st.searchText);
        std::vector<SettingItem*> shown;
        for (auto& item : g.items) {
            if (item.key == "log.size_unit") continue;
            if (q.empty() || lower(item.title).find(q) != std::string::npos ||
                lower(item.desc).find(q) != std::string::npos ||
                lower(item.key).find(q) != std::string::npos) {
                shown.push_back(&item);
            }
        }
        if (shown.empty()) continue;   // 整组都不匹配就整组隐藏

        // 分组头（36）
        if (cy + 36 > 102 && cy < layout::StatusY) {
            r.fill(mx, cy, mw, 36, t.Sunken);
            r.text(i18n::translate(g.uiGroup).c_str(), innerX, cy + 23, 11, t.Ink2, FW::Medium, Align::Left, 0, /*raw=*/true);
            // 项数框不显示（2026-12-07 用户要求）：分组标题右边那个带框的数字
            // 与实际行数重复 —— 往下看就是那几行，标数字只是噪声。
        }
        cy += 36;

        for (size_t k = 0; k < shown.size(); k++) {
            SettingItem& it = *shown[k];

            // list 类型行的实际高度由内容决定（条目数 × 26 + 按钮区），
            // 其它类型统一用 layout::SRowH。这里先按"可能是 list"算一次。
            float curRowH = rowH;
            // list 分支用：绘制后把真实底边写这里，循环末尾据此步进
            bool listConsumed = false;
            float listBottomY = 0;
            int listCount = 0;
            if (it.type == "list") {
                // 数条目（按 \n 拆，忽略空行）
                int n2 = 0;
                bool has = false;
                for (char ch : it.value) {
                    if (ch == '\n') {
                        if (has) n2++;
                        has = false;
                    } else if (ch != '\r' && ch != ' ' && ch != '\t') {
                        has = true;
                    }
                }
                if (has) n2++;
                listCount = n2;
                const bool exp2 = (a.st.listExpandedKey == it.key);
                // 展开进度（0..1）。静止时是 0 或 1；动画中是中间值。
                a.st.listFoldT = anim::value(0x4C494654u, exp2 ? 1.0f : 0.0f);
                const int collapsedN = std::min(n2, 3);
                // 用浮点插值算"当前应显示多少条"，向上取整，
                // 这样动画过程中条目是一个个出现的，而不是整块跳
                const float shownF =
                    (float)collapsedN + (float)(n2 - collapsedN) * a.st.listFoldT;
                const int shown2 = (int)std::ceil(shownF - 0.001f);
                const int foldExtra = (n2 > 3) ? 22 : 0;
                // 公式只用于"这一行是否在视口内"的粗判，实际步进由
                // list 分支末尾的 `cy = ...` 精确控制（见下）。
                curRowH = 34 + shown2 * 26 + foldExtra + 46;
                if (curRowH < rowH) curRowH = rowH;
            }

            bool visible = (cy + curRowH > 102) && (cy < layout::StatusY);
            if (visible) {
                bool disabled = false;
                // log.enabled = false 时，目录与上限两行降透明度
                if (g.uiGroup == "通知" && it.key != "log.enabled") {
                    for (auto& s : g.items)
                        if (s.key == "log.enabled" && s.value == "false") disabled = true;
                }

                r.hline(mx, cy + curRowH - 0.5f, mw, t.Divider45);

                // 左侧信息
                //
                // 【字体缩放适配】`ui.font_scale` 放大后字号变大，但这里的基线
                // （24 / 41 / 55）原本是写死的 —— 结果是文字超出行的下边界、
                // 与下一行重叠。这里按缩放比例把基线拉开，并同步收紧
                // 描述文字的最大宽度，避免右侧控件区被挤掉。
                const float fsK = r.fontScale();          // 1.0 = 100%
                const float yTitle = cy + 24.0f * fsK;
                const float yDesc = cy + 41.0f * fsK;
                const float yErr = cy + 55.0f * fsK;
                // 字号变大要少留一点给描述（它本来就是 ellipsis 会自己截断）
                const float descMaxW = innerW - 260.0f - (fsK - 1.0f) * 120.0f;

                r.text(it.title.c_str(), innerX, yTitle, 12, disabled ? dim(t.Ink, 0.4f) : t.Ink,
                       FW::Medium);
                // 配置 key 跟在标题后面（而不是压在右侧控件下方）。
                //
                // 原来 key 是右对齐画在控件正下方 y = cy+44 的位置：控件本身占
                // cy+16..41，key 的顶边约在 cy+37 —— **和控件底部叠在一起**，
                // 而且右边缘紧贴面板边、看起来像被切掉。现在改到标题右侧，
                // 既不会重叠，也不会被右边界裁掉。
                {
                    const float titleW = r.textWidth(it.title.c_str(), 12, FW::Medium);
                    const float keyX = innerX + titleW + 8.0f;
                    // 右侧控件至少要占 300px，key 文字超了就用省略号，
                    // 避免长 key 顶到控件上（目前没这么长的，留个保险）
                    const float keyMaxW = (mx + mw - 320.0f) - keyX;
                    if (keyMaxW > 40.0f) {
                        r.textEllipsis(it.key.c_str(), keyX, yTitle, keyMaxW, 9.5f,
                                       disabled ? dim(t.Line3, 0.5f) : t.Line3, FW::Regular);
                    }
                }
                r.textEllipsis(it.desc.c_str(), innerX, yDesc, descMaxW,
                               10.5f, disabled ? dim(t.Faint, 0.5f) : t.Faint, FW::Regular);
                if (it.error) {
                    r.textEllipsis(it.errorMsg.c_str(), innerX, yErr, descMaxW, 10.5f,
                                   t.CoralText, FW::Regular);
                }

                // 右侧控件
                float cxRight = mx + mw - 18;
                if (it.key == "ui.language") {
                    // 语言：下拉选择器（参照 macOS/系统设置那种「图标 + 标题 + 右侧下拉」）
                    //
                    // 默认「使用系统设置」= 按 Windows 界面语言自动选；
                    // 后两项还没翻译，右侧标「待译」，但选择会保存下来。
                    const float bw = 268, bh = 25;
                    const float bx = cxRight - bw;
                    const bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw &&
                                      a.st.mouseY >= cy + 16 && a.st.mouseY < cy + 16 + bh);
                    r.fill(bx, cy + 16, bw, bh, hov ? t.Hover : t.Card, 5);
                    r.stroke(bx, cy + 16, bw, bh, a.st.langMenuOpen ? t.Blue : t.Line, 5, 1);

                    const int selIdx = langIndexOf(a.st.uiLanguage);
                    std::string shown;
                    if (selIdx == 0) {
                        // 跟随系统时把解析结果带出来，用户才知道实际是哪个
                        shown = std::string("使用系统设置（") +
                                langDisplayName(effectiveLanguage(a.st.uiLanguage)) + "）";
                    } else {
                        shown = langOptions()[selIdx].label;
                        if (langOptions()[selIdx].note[0] != '\0') {
                            shown += std::string("（") + langOptions()[selIdx].note + "）";
                        }
                    }
                    r.text(shown.c_str(), bx + 10, cy + 33, 11.5f, t.Ink2, FW::Regular);
                    // 右侧 ▾（矢量，避免字形缺失）
                    {
                        const float acx = bx + bw - 13, acy = cy + 28, ar = 3.6f;
                        std::vector<SkPoint> tri = {
                            SkPoint::Make(acx - ar, acy - ar * 0.5f),
                            SkPoint::Make(acx, acy - ar * 0.5f + ar),
                            SkPoint::Make(acx + ar, acy - ar * 0.5f)};
                        r.polyline(tri, t.Ink3, 1.4f);
                    }
                    a.hit("lang-row", bx, cy + 16, bw, bh, Act::LangMenu);
                    a.st.langMenuX = bx;
                    a.st.langMenuY = cy + 44;
                } else if (it.type == "bool") {
                    bool on = (it.value == "true");
                    drawSwitch(r, cxRight - 34, cy + 19, on, disabled);
                } else if (it.type == "enum") {
                    int n = (int)it.options.size();
                    // 最多 5 段：ui.theme 现在有 5 个选项
                    // （明亮 / 暗黑 / 深蓝 / 暖沙 / 跟随系统）。原来上限是 3 ——
                    // 超过就退化成纯文字，加了两款皮肤后主题行会只剩一行字。
                    if (n <= 5 && n > 0) {
                        // 选项**显示名**用中文，存的仍然是英文值（off/changed/full…）。
                        // 值参与 Rust 侧逻辑和配置导出，不能改；中文只影响界面。
                        std::vector<std::string> lbl;
                        lbl.reserve((size_t)n);
                        for (int i = 0; i < n; i++)
                            lbl.push_back(enumLabel(it.key, it.options[(size_t)i]));
                        const char* labels[5] = {"", "", "", "", ""};
                        for (int i = 0; i < n && i < 5; i++) labels[i] = lbl[(size_t)i].c_str();

                        // 宽度按**文字实际宽度**算：drawSeg3 内部按文字长短分配各段，
                        // 所以这里给它"文字总宽 + 内边距"就够，不再用 innerW*0.55 硬压
                        // —— 那样 5 段时「跟随系统」会被压到贴边。
                        float sw = measureSegWidth(r, labels, n, 132.0f);
                        sw = std::min(sw, innerW);   // 别超出内容区
                        const float sh = 25;

                        int sel = 0;
                        for (int i = 0; i < n; i++)
                            if (it.options[(size_t)i] == it.value) sel = i;
                        // 右端内收 6px：原来贴着内容区右缘（距卡片边 18px），
                        // 「跟随系统」看起来像被切掉一角。
                        const float segX = cxRight - 6 - sw;
                        drawSeg3(r, segX, cy + 16, sw, sh, labels, n, sel, disabled);
                        // 每段单独登记命中。段宽必须与 drawSeg3 内部一致（按文字比例），
                        // 否则点击位置会和看到的按钮错位。
                        float want[8] = {0};
                        float wsum = 0;
                        for (int i = 0; i < n && i < 8; i++) {
                            want[i] = r.textWidth(labels[i], 11, FW::Bold) + 32.0f;
                            wsum += want[i];
                        }
                        if (wsum <= 0.0f) wsum = 1.0f;
                        float hx = segX;
                        for (int i = 0; i < n; i++) {
                            const float segW2 = want[i] * (sw / wsum);
                            a.hit("seg", hx, cy + 16, segW2, sh, Act::SetEnum, i, it.key);
                            hx += segW2;
                        }
                    } else {
                        const std::string disp = enumLabel(it.key, it.value);
                        r.text(disp.c_str(), cxRight, cy + 24, 12, t.Ink2, FW::Medium,
                               Align::Right);
                    }
                } else if (it.type == "int") {
                    // 内联编辑：点字段即可改（以前这里没有任何 hit 区，
                    // 导致扫描间隔 / 深度上限 / CPU 上限等数字配置改不了）
                    drawEditableField(a, it, cxRight - 64, cy + 16, 64, 25, "0",
                                      Align::Right, "set-int", cxRight - 260, 250);
                    // 日志组的数值框旁挂单位三段
                    if (it.key == "log.max_size") {
                        const char* units[] = {"K", "M", "G"};
                        std::string unit = "MB";
                        for (auto& s : g.items)
                            if (s.key == "log.size_unit") unit = s.value;
                        int sel = (unit == "KB") ? 0 : (unit == "MB" ? 1 : 2);
                        drawSeg3(r, cxRight - 64 - 6 - 96, cy + 16, 96, 25, units, 3, sel,
                                 disabled);
                        a.hit("seg-log-size-unit-KB", cxRight - 64 - 6 - 96, cy + 16, 32, 25,
                              Act::SetEnum, 0, "log.size_unit");
                        a.hit("seg-log-size-unit-MB", cxRight - 64 - 6 - 64, cy + 16, 32, 25,
                              Act::SetEnum, 1, "log.size_unit");
                        a.hit("seg-log-size-unit-GB", cxRight - 64 - 6 - 32, cy + 16, 32, 25,
                              Act::SetEnum, 2, "log.size_unit");
                    }
                } else if (it.key == "ui.font_family") {
                    // 界面字体：下拉选择器（数据来自系统已安装字体）。
                    //
                    // 以前这一项不存在，字体写死在 FontBank 里（优先加载
                    // `fonts/` 里的 Noto Sans CJK）。现在默认用系统字体，
                    // 用户可以在这一项里换——列表来自 DirectWrite 枚举，
                    // 不是手打字体名，避免打错字变成回退字体。
                    const float bw = 268, bh = 25;
                    const float bx = cxRight - bw;
                    const bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw &&
                                      a.st.mouseY >= cy + 16 && a.st.mouseY < cy + 16 + bh);
                    r.fill(bx, cy + 16, bw, bh, hov ? t.Hover : t.Card, 5);
                    r.stroke(bx, cy + 16, bw, bh, a.st.fontMenuOpen ? t.Lime : t.Line, 5, 1);

                    // 显示"实际生效的族名"，回退时用橙色标出来
                    // 空值 = 跟随系统：把"实际生效的族名"也显示出来，
                    // 否则用户只看到「（系统默认）」不知道到底用的是哪个字体
                    std::string shown = it.value.empty()
                                            ? ("（系统默认）" + (r.fontFamily().empty()
                                                                     ? std::string()
                                                                     : " " + r.fontFamily()))
                                            : it.value;
                    const bool fellBack = (a.st.uiFontFamily != it.value);
                    r.text(shown.c_str(), bx + 10, cy + 33, 11.5f,
                           fellBack ? hex(0xC77B00) : t.Ink2, FW::Regular);
                    // 右侧 ▾ 指示：用折线画，别用 "▾" 字符——
                    // 系统字体（微软雅黑）里没有这个码位，会显示成方框
                    {
                        const float acx = bx + bw - 13, acy = cy + 28, ar = 3.6f;
                        std::vector<SkPoint> tri = {
                            SkPoint::Make(acx - ar, acy - ar * 0.5f),
                            SkPoint::Make(acx, acy - ar * 0.5f + ar),
                            SkPoint::Make(acx + ar, acy - ar * 0.5f)};
                        r.polyline(tri, t.Ink3, 1.4f);
                    }
                    a.hit("font-btn", bx, cy + 16, bw, bh, Act::FontMenu, 0, it.key);
                    a.st.fontMenuX = bx;
                    a.st.fontMenuY = cy + 44;

                    // 说明文字：选中项实际生效的名字（回退时提示清楚）
                    if (fellBack) {
                        r.text("（该字体不可用，已回退到系统默认）", cxRight, cy + 44, 9.5f,
                               hex(0xC77B00), FW::Regular, Align::Right);
                    } else {
                    }
                } else if (it.type == "list") {
                    // ── 多路径列表（0.4.0）──
                    //
                    // 扫描根 / 排除路径本质是"多个值"，单行文本框体验很差：
                    // 看不见有哪几条、删一条要手动找行、加一条要靠 Ctrl+Enter。
                    // 这里渲染成逐条列表：每条一行（路径 + 删除按钮），
                    // 底部「+ 添加」「浏览…」「盘符…」，超 3 条可折叠。
                    //
                    // 存储仍是"多行文本"——按 \n 拆分、改完再拼回去。
                    const bool isScanRoot = (it.key == "scan.root");
                    const bool expanded = (a.st.listExpandedKey == it.key);

                    std::vector<std::string> items;
                    {
                        std::string cur;
                        for (char ch : it.value) {
                            if (ch == '\n') {
                                std::string x = cur;
                                size_t b = x.find_first_not_of(" \t\r");
                                if (b != std::string::npos) {
                                    size_t e = x.find_last_not_of(" \t\r");
                                    items.push_back(x.substr(b, e - b + 1));
                                }
                                cur.clear();
                            } else {
                                cur += ch;
                            }
                        }
                        size_t b = cur.find_first_not_of(" \t\r");
                        if (b != std::string::npos) {
                            size_t e = cur.find_last_not_of(" \t\r");
                            items.push_back(cur.substr(b, e - b + 1));
                        }
                    }

                    const int total = (int)items.size();
                    const int kCollapsed = 3;
                    // 与上面的高度估算用同一套插值，保证"画了几条"与"占多高"一致
                    const int collapsedN2 = std::min(total, kCollapsed);
                    const float shownF2 =
                        (float)collapsedN2 + (float)(total - collapsedN2) * a.st.listFoldT;
                    const int shownN = (int)std::ceil(shownF2 - 0.001f);

                    // 起点要避开本行标题（标题基线 cy+24、字高约 12，占 cy+14..cy+26）
                    float ly = cy + 34;
                    // 空态提示
                    if (total == 0) {
                        r.text("（未添加任何路径）", cxRight - 356, ly + 14, 10.5f, t.Faint,
                               FW::Regular);
                        ly += 26;   // 占一行高度，否则按钮会压上来
                    }
                    for (int i = 0; i < shownN; i++) {
                        const std::string& pth = items[(size_t)i];
                        r.fill(cxRight - 360, ly, 360, 24, t.Sunken, 5);
                        // 文件夹图标：14×12 轮廓（矢量，不依赖 emoji 字体）
                        {
                            const float ix = cxRight - 354;
                            const float it = ly + 6;
                            const float iw = 14, ih = 12;
                            // 主体：左 / 右 / 底 三条边
                            r.line(ix, it + 3, ix, it + ih, t.Ink3, 1.5f);
                            r.line(ix + iw, it + 3, ix + iw, it + ih, t.Ink3, 1.5f);
                            r.line(ix, it + ih, ix + iw, it + ih, t.Ink3, 1.5f);
                            // 顶边（右侧段）+ 左侧标签折角
                            r.line(ix + 5, it, ix + iw, it, t.Ink3, 1.5f);
                            r.line(ix, it + 3, ix + 2.5f, it + 1.5f, t.Ink3, 1.5f);
                            r.line(ix + 2.5f, it + 1.5f, ix + 5, it + 1.5f, t.Ink3, 1.5f);
                            r.line(ix + 5, it + 1.5f, ix + 5, it, t.Ink3, 1.5f);
                        }
                        r.textEllipsis(pth.c_str(), cxRight - 330, ly + 16, 258, 10.5f, t.Ink2,
                                       FW::Regular);
                        // 删除按钮
                        const float dbx = cxRight - 64;
                        const bool dh = (a.st.mouseX >= dbx && a.st.mouseX < dbx + 56 &&
                                         a.st.mouseY >= ly && a.st.mouseY < ly + 24);
                        r.fill(dbx, ly + 2, 56, 20, dh ? t.CoralBg : t.Card, 4);
                        r.stroke(dbx, ly + 2, 56, 20, dh ? t.Coral : t.Line2, 4, 1);
                        r.text("删除", dbx + 28, ly + 16, 10, dh ? t.CoralText : t.Muted,
                               FW::Regular, Align::Center);
                        a.hit("list-del", dbx, ly + 2, 56, 20, Act::ListDel, i, it.key);
                        ly += 26;
                    }

                    // 折叠 / 展开（total > 3 时恒显示，动画中也在，避免按钮闪烁消失）
                    if (total > kCollapsed) {
                        char more[48];
                        if (expanded) {
                            snprintf(more, sizeof more, "收起");
                        } else {
                            snprintf(more, sizeof more, "还有 %d 条", total - kCollapsed);
                        }
                        const float mx2 = cxRight - 360;
                        const bool mh = (a.st.mouseX >= mx2 && a.st.mouseX < mx2 + 96 &&
                                         a.st.mouseY >= ly && a.st.mouseY < ly + 20);
                        SkColor fc = mh ? t.LimeInk : t.Blue;
                        r.text(more, mx2, ly + 14, 10, fc, FW::Regular);
                        // 箭头用矢量画（字符 ▾/▴ 在等宽字体里常缺字形，显示成方框）
                        {
                            const float tw3 = r.textWidth(more, 10, FW::Regular);
                            const float ax4 = mx2 + tw3 + 7;
                            const float ay4 = ly + 11;
                            std::vector<SkPoint> tri = {
                                expanded ? SkPoint::Make(ax4 - 3.5f, ay4 + 2.0f)
                                         : SkPoint::Make(ax4 - 3.5f, ay4 - 1.5f),
                                SkPoint::Make(ax4, expanded ? ay4 - 1.5f : ay4 + 2.0f),
                                expanded ? SkPoint::Make(ax4 + 3.5f, ay4 + 2.0f)
                                         : SkPoint::Make(ax4 + 3.5f, ay4 - 1.5f)};
                            r.polyline(tri, fc, 1.3f);
                        }
                        a.hit("list-fold", mx2, ly, 120, 20, Act::ListFold, 0, it.key);
                        ly += 22;
                    }

                    // 按钮行
                    {
                        const float ax2 = cxRight - 360;
                        const float by2 = ly + 6;

                        const bool ah2 = (a.st.mouseX >= ax2 && a.st.mouseX < ax2 + 62 &&
                                          a.st.mouseY >= by2 && a.st.mouseY < by2 + 24);
                        r.fill(ax2, by2, 62, 24, ah2 ? t.Lime2 : t.Lime, 5);
                        r.text("+ 添加", ax2 + 31, by2 + 16, 10.5f,
                               r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF, FW::Medium,
                               Align::Center);
                        a.hit("list-add-item", ax2, by2, 62, 24, Act::ListAdd, 0, it.key);

                        const float bx3 = ax2 + 68;
                        const bool bh3 = (a.st.mouseX >= bx3 && a.st.mouseX < bx3 + 62 &&
                                          a.st.mouseY >= by2 && a.st.mouseY < by2 + 24);
                        r.fill(bx3, by2, 62, 24, bh3 ? t.Hover : t.Card, 5);
                        r.stroke(bx3, by2, 62, 24, t.Line, 5, 1);
                        r.text("浏览…", bx3 + 31, by2 + 16, 10, t.Ink3, FW::Regular,
                               Align::Center);
                        a.hit("list-browse", bx3, by2, 62, 24, Act::ListBrowse, 0, it.key);

                        if (isScanRoot) {
                            const float vx = bx3 + 68;
                            const bool vh = (a.st.mouseX >= vx && a.st.mouseX < vx + 60 &&
                                             a.st.mouseY >= by2 && a.st.mouseY < by2 + 24);
                            r.fill(vx, by2, 60, 24, vh ? t.Hover : t.Card, 5);
                            r.stroke(vx, by2, 60, 24, t.Line, 5, 1);
                            r.text("盘符…", vx + 30, by2 + 16, 10, t.Ink3, FW::Regular,
                                   Align::Center);
                            a.hit("vol-btn", vx, by2, 60, 24, Act::VolMenu);
                            a.st.volMenuX = vx;
                            a.st.volMenuY = by2 + 28;
                        }

                        // 【精确步进】绘制到这儿才知道真实占用高度。
                        // 直接改 cy 并标记"已处理"，让循环末尾不再加 curRowH ——
                        // 公式估算和实际绘制一旦有偏差就会重叠，这里以绘制为准。
                        const float bottom = by2 + 24 + 10;
                        listConsumed = true;
                        listBottomY = bottom;
                    }
                } else if (it.type == "path" || it.type == "dir" || it.type == "string") {
                    float pw2 = 268;
                    // 日志目录为空 = "跟随软件根"。此时占位符直接显示**实际路径**，
                    // 而不是含糊的「<软件根>\…」—— 用户需要知道日志到底写在哪儿。
                    std::string logPh;
                    if (it.key == "log.directory" && it.value.empty()) {
                        if (a.st.logActualDir.empty()) {
                            logPh = "<软件根>\\log";
                        } else {
                            logPh = a.st.logActualDir;
                        }
                    }
                    const char* ph = (it.type == "path")
                                         ? (it.key == "log.directory" ? logPh.c_str()
                                                                      : "<软件根>\\…")
                                     : (it.type == "dir")
                                         ? "点「浏览…」选择目录（多行用 Ctrl+Enter）"
                                         : "";
                    // 扫描根额外挂一个「盘符▾」：数据来自 pt_list_volumes（P1-4 的真实消费点）
                    const bool isRoot = (it.key == "scan.root");
                    float fieldW = pw2 - (isRoot ? 62 : 0);

                    // 内联编辑（与 int 共用同一个渲染函数）。`dir` 类型保留
                    // 「浏览…」按钮，但**字段本身也可以直接打字** —— 以前
                    // dir/path/string 只能通过「浏览…」选，黑名单路径这类
                    // 本来就没法选的直接改不了。
                    drawEditableField(a, it, cxRight - pw2, cy + 16, fieldW, 25, ph,
                                      Align::Left, "set-edit", cxRight - 300, 290);
                    if (it.type == "path" || it.type == "dir") {
                        // 浏览按钮叠在右侧（dir 用于扫描根，可直接选到 D:\ 等固定盘）
                        a.hit("path-browse", cxRight - 52, cy + 16, 52, 25, Act::Browse, 0, it.key);
                        r.fill(cxRight - 52, cy + 16, 52, 25, t.Card, 5);
                        r.stroke(cxRight - 52, cy + 16, 52, 25, t.Line, 5, 1);
                        r.text("浏览…", cxRight - 26, cy + 33, 10, t.Ink3, FW::Regular,
                               Align::Center);
                    }
                    if (isRoot) {
                        float bxv = cxRight - pw2 - 64;
                        r.fill(bxv, cy + 16, 58, 25, t.Card, 5);
                        r.stroke(bxv, cy + 16, 58, 25, t.Line, 5, 1);
                        r.text("盘符…", bxv + 29, cy + 33, 10, t.Ink3, FW::Regular,
                               Align::Center);
                        a.hit("vol-btn", bxv, cy + 16, 58, 25, Act::VolMenu);
                        a.st.volMenuX = bxv;
                        a.st.volMenuY = cy + 44;
                    }
                }

                // 危险项警示
                if (it.dangerous) {
                    r.fill(innerX - 8, cy + 4, 3, rowH - 12, t.Coral, 2);
                }
            }
            cy = listConsumed ? listBottomY : (cy + curRowH);
        }
    }

    // 记录内容总高（相对于滚动原点 102）。滚轮用它算上限，
    // 内容不足一屏时上限为 0 —— 页面就完全不能滚，不再出现"滑出一片空白"。
    a.st.setContentH = std::max(0.0f, cy - 102.0f);

    // ── 删除确认弹窗（0.4.0）：必须画在所有内容之上
    drawListDeleteConfirm(a);

    // 「添加」弹层（多路径列表用）：设置页也需要画，
    // 它原本只在列表页的 drawList 末尾调用。
    drawAddDialog(a);

    // 搜索无匹配：给明确提示，别让右边一整片空白
    if (!a.st.searchText.empty()) {
        bool any = false;
        for (auto& g : a.settings.groups) {
            if (g.uiGroup != a.st.setGroup) continue;
            for (auto& item : g.items) {
                if (item.key == "log.size_unit") continue;
                std::string t2 = item.title + item.desc + item.key;
                if (t2.find(a.st.searchText) != std::string::npos) {
                    any = true;
                    break;
                }
            }
        }
        if (!any) {
            float ex = mx + mw * 0.5f;
            r.circle(ex, 200, 18, t.Card3);
            r.text("没有匹配的设置项", ex, 244, 13, t.Ink2, FW::Medium, Align::Center);
            std::string m = i18n::translate("当前分组里没有包含「") + a.st.searchText + i18n::translate("」的设置。");
            r.text(m.c_str(), ex, 266, 11, t.Muted, FW::Regular, Align::Center);
            r.text("清空搜索框（×）可恢复全部条目。", ex, 286, 11, t.Faint, FW::Regular,
                   Align::Center);
        }
    }

    // ── 盘符下拉（浮层）：数据来自 pt_list_volumes，选中即改 scan.root
    if (a.st.volMenuOpen) {
        const int n = a.st.volumes.empty() ? 1 : (int)a.st.volumes.size();
        // 宽度加宽：要放下 "C:\  剩余 42.3 GB / 共 238 GB"
        const float rowH = 32, vmw = 300;
        const float vmh = 8.0f + (float)n * rowH;
        const float vmx = a.st.volMenuX;
        const float vmy = a.st.volMenuY;
        r.fill(vmx, vmy, vmw, vmh, t.Card, 9);
        r.stroke(vmx, vmy, vmw, vmh, t.Line3, 9, 1);
        for (int i = 0; i < n; i++) {
            const char* label = a.st.volumes.empty() ? "C:\\"
                                                     : a.st.volumes[(size_t)i].c_str();
            const float iy = vmy + 4.0f + (float)i * rowH;
            const bool hov = (a.st.mouseX >= vmx && a.st.mouseX < vmx + vmw &&
                              a.st.mouseY >= iy && a.st.mouseY < iy + rowH - 4);
            if (hov) r.fill(vmx + 4, iy, vmw - 8, rowH - 4, t.Hover, 5);

            r.text(label, vmx + 14, iy + 16, 11.5f, t.Ink2, FW::Medium);

            // 剩余空间（`pt_list_volumes` 的 volumes 字段）
            // 以前只列盘符，选扫描范围时完全看不出哪个盘有位置。
            if (i < (int)a.st.volumeFreeText.size() &&
                !a.st.volumeFreeText[(size_t)i].empty()) {
                const std::string& ft = a.st.volumeFreeText[(size_t)i];
                // 剩余 < 10% 标红，提醒快满了
                bool tight = false;
                if (i < (int)a.st.volumeFreeRatio.size()) {
                    tight = a.st.volumeFreeRatio[(size_t)i] < 0.10f;
                }
                r.text(ft.c_str(), vmx + 14, iy + 29, 9.5f,
                       tight ? hex(0xD9534F) : t.Faint, FW::Regular);
            }
            a.hit("vol-menu", vmx + 4, iy, vmw - 8, rowH - 4, Act::VolPick, (int64_t)i);
        }
    }

    // ── 语言下拉（设置页这一行用的浮层；底部栏那套在 drawSidebar 里）
    if (a.st.langMenuOpen && a.st.langMenuFromSettings) {
        drawLangMenu(a, a.st.langMenuX, a.st.langMenuY, 268);
    }

    // ── 界面字体下拉（浮层）：列表来自系统已安装字体
    //
    // 系统字体可能上百个，所以只显示固定行数 + 滚轮滚动；当前选中的那项
    // 用高亮标出来。列表在 App::onClick 里由 Act::FontMenu 填充并缓存。
    if (a.st.fontMenuOpen) {
        const auto& fams = a.st.fontFamiliesCache;
        const float rowH = 28, fmw = 300;
        const int visible = 10;                       // 一屏最多 10 行
        const int total = (int)fams.size();
        // +1 是顶部固定的「（系统默认）」行：它永远可见，否则列表滚到中间时
        // 用户没法回到默认（字体可能有 60+ 个）。
        const float fmh = 8.0f + (float)(std::min(visible, std::max(1, total)) + 1) * rowH;
        const float fmx = a.st.fontMenuX;
        const float fmy = a.st.fontMenuY;
        r.fill(fmx, fmy, fmw, fmh, t.Card, 9);
        r.stroke(fmx, fmy, fmw, fmh, t.Line3, 9, 1);
        // 面板本身登记一个命中区（Act::None = 吞掉点击但不动作），
        // 这样"点面板空白处"不会把下拉关掉（关闭逻辑见 App::onClick）
        a.hit("font-menu", fmx, fmy, fmw, fmh, Act::None);

        // ── 顶部固定行：跟随系统默认
        {
            const float iy = fmy + 4.0f;
            const bool sel = a.st.uiFontFamily.empty();
            const bool hov = (a.st.mouseX >= fmx && a.st.mouseX < fmx + fmw &&
                              a.st.mouseY >= iy && a.st.mouseY < iy + rowH - 2);
            if (hov) r.fill(fmx + 4, iy, fmw - 8, rowH - 2, t.Hover, 5);
            if (sel) r.fill(fmx + 4, iy, fmw - 8, rowH - 2, t.LimeBg, 5);
            r.text("（系统默认）", fmx + 14, iy + 18, 11.5f, sel ? t.Lime : t.Ink2,
                   sel ? FW::Medium : FW::Regular);
            if (sel) {
                const float gx = fmx + fmw - 18, gy = iy + 13;
                std::vector<SkPoint> ck = {SkPoint::Make(gx - 4, gy),
                                           SkPoint::Make(gx - 1.2f, gy + 3),
                                           SkPoint::Make(gx + 4, gy - 3.5f)};
                r.polyline(ck, t.Lime, 1.6f);
            }
            a.hit("font-item", fmx + 4, iy, fmw - 8, rowH - 2, Act::FontPick, (int64_t)-1);
            // 分隔线
            r.fill(fmx + 8, iy + rowH - 1, fmw - 16, 1, t.Line, 0);
        }

        if (total == 0) {
            r.text("没有读到系统字体", fmx + 14, fmy + 4 + rowH + 20, 11, t.Muted, FW::Regular);
        } else {
            const int first = std::clamp((int)(a.st.fontMenuScroll / rowH), 0,
                                         std::max(0, total - visible));
            const int last = std::min(total, first + visible);
            for (int i = first; i < last; i++) {
                // +1：给顶部固定行让位
                const float iy = fmy + 4.0f + (float)(i - first + 1) * rowH;
                const bool sel = (fams[(size_t)i] == a.st.uiFontFamily);
                const bool hov = (a.st.mouseX >= fmx && a.st.mouseX < fmx + fmw &&
                                  a.st.mouseY >= iy && a.st.mouseY < iy + rowH - 2);
                if (hov) r.fill(fmx + 4, iy, fmw - 8, rowH - 2, t.Hover, 5);
                if (sel) r.fill(fmx + 4, iy, fmw - 8, rowH - 2, t.LimeBg, 5);
                // 每行**用该字体自身渲染**（直接看到效果），选中/悬停用不同颜色
                r.textWithFace(fams[(size_t)i].c_str(), fmx + 14, iy + 18, 12.5f,
                               sel ? t.Lime : t.Ink, r.faceForFamily(fams[(size_t)i]));
                if (sel) {
                    // 勾选标记用折线画：系统字体里没有 "✓" 这个码位
                    const float gx = fmx + fmw - 18, gy = iy + 13;
                    std::vector<SkPoint> ck = {SkPoint::Make(gx - 4, gy),
                                               SkPoint::Make(gx - 1.2f, gy + 3),
                                               SkPoint::Make(gx + 4, gy - 3.5f)};
                    r.polyline(ck, t.Lime, 1.6f);
                }
                a.hit("font-item", fmx + 4, iy, fmw - 8, rowH - 2, Act::FontPick, (int64_t)i);
            }
            // 还有更多时的提示
            if (last < total) {
                r.text(("▼ 还有 " + std::to_string(total - last) + " 项，滚轮继续").c_str(),
                       fmx + fmw * 0.5f, fmy + fmh - 6, 9, t.Faint, FW::Regular, Align::Center);
            }
        }
    }
}


// ════════════════════════════════════════════════
// 删除确认弹窗（多路径列表专用）
// ════════════════════════════════════════════════
//
// 为什么不复用 addDlg：那是"输入型"弹层（有输入框、校验、光标），
// 确认框只需要"看清要删什么 + 是/否"。混在一起会让 addDlg 的类型判断
// 越来越复杂，不如单独一个轻量的。
void drawListDeleteConfirm(App& a) {
    if (a.st.delConfirmKey.empty() || a.st.delConfirmIdx < 0) return;

    Renderer& r = a.r;
    const Theme& t = r.t();

    // 取要删的那一条
    std::string target;
    {
        std::string cur;
        for (auto& g : a.settings.groups) {
            for (auto& it : g.items) {
                if (it.key == a.st.delConfirmKey) { cur = it.value; break; }
            }
        }
        std::vector<std::string> items;
        std::string line;
        for (char ch : cur) {
            if (ch == '\n') {
                size_t b = line.find_first_not_of(" \t\r");
                if (b != std::string::npos) {
                    size_t e = line.find_last_not_of(" \t\r");
                    items.push_back(line.substr(b, e - b + 1));
                }
                line.clear();
            } else {
                line += ch;
            }
        }
        size_t b = line.find_first_not_of(" \t\r");
        if (b != std::string::npos) {
            size_t e = line.find_last_not_of(" \t\r");
            items.push_back(line.substr(b, e - b + 1));
        }
        const int idx = a.st.delConfirmIdx;
        if (idx >= 0 && idx < (int)items.size()) target = items[(size_t)idx];
    }

    // 遮罩
    r.fill(0, 0, layout::W, layout::H, SkColorSetA(t.dark ? 0xFF000000u : 0xFF0E1A12u, 110));

    const float dw = 460, dh = 190;
    const float dx = (layout::W - dw) * 0.5f;
    const float dy = (layout::H - dh) * 0.42f;
    r.fill(dx, dy, dw, dh, t.Card, 12);
    r.stroke(dx, dy, dw, dh, t.Line3, 12, 1);

    const float px = dx + 24;
    const float pw = dw - 48;
    float cy = dy + 26;

    r.text("确认删除", px, cy, 15, t.Ink, FW::Bold);
    cy += 26;
    r.text("删除后该路径不再生效，可以重新添加。", px, cy, 11, t.Muted, FW::Regular);
    cy += 24;

    // 要删的路径（红框内，方便确认）
    r.fill(px, cy, pw, 44, t.CoralBg, 6);
    r.textEllipsis(target.empty() ? "(空)" : target.c_str(), px + 12, cy + 27, pw - 24, 11.5f,
                   t.CoralText, FW::Medium);
    cy += 56;

    // 按钮：取消（左）/ 删除（右）
    const float byy = dy + dh - 22 - 32;
    float bx = dx + dw - 24;
    {
        const float bw = r.textWidth("删除", 11.5f, FW::Medium) + 34;
        bx -= bw;
        const bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= byy &&
                          a.st.mouseY < byy + 32);
        r.fill(bx, byy, bw, 32, hov ? t.Coral : t.CoralText, 6);
        r.text("删除", bx + bw * 0.5f, byy + 21, 11.5f, t.OnCoral, FW::Medium, Align::Center);
        a.hit("del-confirm-ok", bx, byy, bw, 32, Act::ListDelConfirm);
        bx -= 10;
    }
    {
        const float bw = r.textWidth("取消", 11.5f, FW::Regular) + 34;
        bx -= bw;
        const bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= byy &&
                          a.st.mouseY < byy + 32);
        r.fill(bx, byy, bw, 32, hov ? t.Hover : t.Sunken, 6);
        r.stroke(bx, byy, bw, 32, t.Line2, 6, 1);
        r.text("取消", bx + bw * 0.5f, byy + 21, 11.5f, t.Ink2, FW::Regular, Align::Center);
        a.hit("del-confirm-cancel", bx, byy, bw, 32, Act::ListDelCancel);
    }
}

} // namespace pt
