// 屏 02 待复核
#include "app.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace pt {

// 主区右边界（apanel 起点）
static inline float kPanelX() { return layout::InspX; }  // 右栏=检查器位置（运行期可变宽）

static SkColor levelBar(const Theme& t, const std::string& lv) {
    if (lv == "high") return t.Coral;
    if (lv == "mid") return t.Amber;
    return t.Blue;
}
static SkColor levelBg(const Theme& t, const std::string& lv) {
    if (lv == "high") return t.dark ? 0x09FF6257 : 0xFFFEF8F7;
    if (lv == "mid") return t.dark ? 0x07F0B14C : 0xFFFEFAF3;
    return t.Card;
}
static const char* levelLabel(const std::string& lv) {
    if (lv == "high") return "高危";
    if (lv == "mid") return "提醒";
    return "轻微";
}

void drawReview(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    // 搜索框过滤（顶栏「在待复核中检索」）：路径或标题包含关键词才显示
    auto lower = [](std::string s) {
        for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
        return s;
    };
    std::vector<const ReviewCard*> shown;
    for (auto& c : a.board.cards) {
        if (a.st.searchText.empty()) {
            shown.push_back(&c);
            continue;
        }
        const std::string q = lower(a.st.searchText);
        if (lower(c.path).find(q) != std::string::npos ||
            lower(c.title).find(q) != std::string::npos) {
            shown.push_back(&c);
        }
    }

    // ── 告警头（y=58, h=38）
    r.fill(layout::MainX, 58, layout::MainW, layout::AheadH, t.Bg);
    r.hline(layout::MainX, 96.5f, layout::MainW, t.Line2);

    float x = layout::MainX + 18;
    // 排序下拉：真实可点（以前 hit 是 Act::None，只是装饰）
    {
        const char* sortLabel = (a.st.reviewSort == 1) ? "按时间排序 ⌄" : "按风险排序 ⌄";
        r.text(sortLabel, x, 80, 12, t.Ink2, FW::Medium);
        float lw = r.textWidth(sortLabel, 12, FW::Medium);
        a.hit("rev-sort", x - 6, 66, lw + 12, 24, Act::ReviewSortMenu);
        // 展开的菜单
        if (a.st.reviewSortMenuOpen) {
            const float mw = 120, mh = 2 * 30 + 8;
            const float mxp = x - 6, myp = 92;
            r.fill(mxp, myp, mw, mh, t.Card, 8);
            r.stroke(mxp, myp, mw, mh, t.Line3, 8, 1);
            const char* opts[2] = {"按风险排序", "按时间排序"};
            for (int k = 0; k < 2; k++) {
                float oy = myp + 4 + (float)k * 30;
                bool hov = (a.st.mouseX >= mxp + 4 && a.st.mouseX < mxp + mw - 4 &&
                            a.st.mouseY >= oy && a.st.mouseY < oy + 26);
                if (hov || a.st.reviewSort == k)
                    r.fill(mxp + 4, oy, mw - 8, 26, hov ? t.Hover : t.Card2, 5);
                r.text(opts[k], mxp + 14, oy + 18, 11.5f,
                       a.st.reviewSort == k ? t.Lime : t.Ink2, FW::Regular);
                a.hit("rev-sort-pick", mxp + 4, oy, mw - 8, 26, Act::ReviewSortPick, (int64_t)k);
            }
        }
        x += lw + 16;
    }

    struct Chip {
        const char* label;
        int count;
        SkColor bg, fg;
        bool on;
    } chips[3] = {
        {"高危", a.board.high, t.CoralBg, t.CoralText, true},
        {"提醒", a.board.mid, t.AmberBg, t.AmberText, false},
        {"已忽略", a.board.ignored, t.Card3, t.Muted, false},
    };
    for (int i = 0; i < 3; i++) {
        char buf[32];
        snprintf(buf, sizeof buf, "%s %d", chips[i].label, chips[i].count);
        float cw = r.textWidth(buf, 10.5f, FW::Medium) + 18;
        r.fill(x, 68, cw, 20, chips[i].on ? chips[i].bg : t.Card3, 4);
        r.text(buf, x + cw * 0.5f, 81, 10.5f, chips[i].on ? chips[i].fg : t.Muted, FW::Medium,
               Align::Center);
        a.hit(i == 0 ? "rev-chip-high" : (i == 1 ? "rev-chip-mid" : "rev-chip-ignored"), x, 68, cw,
              20, Act::None);
        x += cw + 6;
    }

    r.text("复核完成后自动归档至时间轴", kPanelX() - 18, 80, 10.5f, t.Faint, FW::Regular,
           Align::Right);

    // 告警卡组
    //
    // 【历史问题】这里原本写死 `i < 4`，**完全无视 `rule.max_cards`**：
    // 后端按配额返回 N 张卡，前端只画前 4 张。用户有 25,121 条待复核，
    // 却永远只能看到 4 张，也没有翻页/滚动 —— 这个工作流实际上不可用。
    //
    // 现在按实际返回的张数渲染，并支持列表滚动（`st.revScroll`）。
    // 卡片高度固定，可视区高度 = 从 103 到"已归档"区上方。
    float cy = 103.0f - a.st.revScroll;
    const float cw = kPanelX() - layout::MainX - 32;
    const float cx = layout::MainX + 16;
    // 可视区底边（给下面的已归档/折叠区留出 220px）
    const float visBottom = std::max(300.0f, layout::StatusY - 220.0f);

    // 先算内容总高，供滚轮 clamp
    const float cardStride = layout::RevCardH + layout::RevCardGap;
    a.st.revContentH = (float)shown.size() * cardStride;

    // 卡片必须裁到可视区，否则高 DPI / 矮窗口下会画到「已归档」卡片上面去
    // （192% 缩放时逻辑高度只有 530，第 3 张卡会压在归档区上）。
    r.saveClip(cx, 103.0f, cw, std::max(0.0f, visBottom - 103.0f));

    for (size_t i = 0; i < shown.size(); i++) {
        // 视口裁剪：完全在可视区外的卡片直接跳过绘制（省 CPU）
        if (cy + layout::RevCardH < 100.0f || cy > visBottom) {
            cy += cardStride;
            continue;
        }
        const ReviewCard& c = *shown[i];
        bool sel = (a.st.selReviewId == c.id);

        r.fill(cx, cy, cw, layout::RevCardH, levelBg(t, c.level), 12);
        r.stroke(cx, cy, cw, layout::RevCardH,
                 sel ? t.Lime : (c.level == "high" ? t.CoralBg : t.Line), 12, 1);
        // 左侧条
        r.fill(cx, cy + 6, 3, layout::RevCardH - 12, levelBar(t, c.level), 2);

        // 第一行：级别徽标 + 标题 + 时间
        float lx = cx + 14;
        {
            float bw = r.textWidth(levelLabel(c.level), 10, FW::Medium) + 16;
            r.fill(lx, cy + 10, bw, 18, levelBar(t, c.level), 4);
            r.text(levelLabel(c.level), lx + bw * 0.5f, cy + 23, 10,
                   c.level == "high" ? t.OnCoral : (c.level == "mid" ? t.OnAmber : t.OnBlue),
                   FW::Medium, Align::Center);
            lx += bw + 10;
        }
        r.textEllipsis(c.title.c_str(), lx, cy + 24, cw - (lx - cx) - 92, 12.5f, t.Ink,
                       FW::Bold);
        r.text(fmtTime(c.ts).c_str(), cx + cw - 14, cy + 24, 10, t.Faint, FW::Regular,
               Align::Right);

        // 路径
        r.textEllipsis(c.path.c_str(), cx + 14, cy + 46, cw - 28, 11.5f, t.Ink3, FW::Regular);

        // 元数据行：标签 + 值成对，横向排开（基准是"大小 1.2 MB  类型 sys  签名 无签名  来源 重扫比对"）
        {
            float mx2 = cx + 14;
            const float my2 = cy + 66;
            auto kv = [&](const char* label, const std::string& value) {
                if (value.empty()) return;
                float lw = r.textWidth(label, 10.5f, FW::Regular);
                r.text(label, mx2, my2, 10.5f, t.Faint, FW::Regular);
                mx2 += lw + 4;
                float vw = r.textWidth(value.c_str(), 10.5f, FW::Regular);
                r.text(value.c_str(), mx2, my2, 10.5f, t.Ink3, FW::Regular);
                mx2 += vw + 14;
            };
            kv("大小", c.sizeText.empty() ? fmtSize(c.size) : c.sizeText);
            kv("类型", c.typeText);
            kv("签名", c.signText);
            kv("来源", c.srcText);
        }

        // 操作行：主按钮"✓ 确认正确" + 三个次级按钮
        float by = cy + 80;
        float bx = cx + 14;
        {
            const char* lbl = "确认正确";
            float tw2 = r.textWidth(lbl, 10.5f, FW::Medium);
            const float iconW2 = 11, gap2 = 6, padL2 = 11;
            float pw2 = padL2 + iconW2 + gap2 + tw2 + 10;
            r.fill(bx, by, pw2, 24, t.Lime, 5);
            SkColor onLime = r.dark() ? t.OnCoral : (SkColor)0xFF1B2200;
            // 勾必须留在文字左侧的 11px 通道里；之前文字起点写死 x+12，正好压在勾上
            std::vector<SkPoint> ck = {SkPoint::Make(bx + padL2, by + 13.0f),
                                       SkPoint::Make(bx + padL2 + 3.0f, by + 16.5f),
                                       SkPoint::Make(bx + padL2 + 8.0f, by + 8.5f)};
            r.polyline(ck, onLime, 1.5f);
            r.text(lbl, bx + padL2 + iconW2 + gap2, by + 16.5f, 10.5f, onLime, FW::Medium);
            a.hit("rev-card-approve", bx, by, pw2, 24, Act::Verdict, 1, c.id);
            bx += pw2 + 7;
        }
        {
            struct SB {
                const char* label;
                const char* id;
                Act act;
            } sbs[3] = {{"加入白名单", "rev-card-white", Act::Whitelist},
                        {"打开位置", "rev-card-locate", Act::Locate},
                        {"稍后处理", "rev-card-later", Act::None}};
            for (int k = 0; k < 3; k++) {
                float bw = r.textWidth(sbs[k].label, 10.5f, FW::Regular) + 34;
                if (k < 2) {
                    r.fill(bx, by, bw, 24, t.Card, 5);
                    r.stroke(bx, by, bw, 24, t.Line, 5, 1);
                }
                // 前两个带小图标（+ 和 外链），第三个纯文字
                if (k == 0) {
                    r.line(bx + 11, by + 12, bx + 15, by + 12, t.Ink3, 1.2f);
                    r.line(bx + 13, by + 10, bx + 13, by + 14, t.Ink3, 1.2f);
                } else if (k == 1) {
                    r.stroke(bx + 10, by + 9, 6, 6, t.Ink3, 1.6f, 1.0f);
                    r.line(bx + 16, by + 9, bx + 18, by + 7, t.Ink3, 1.1f);
                }
                SkColor tc = k < 2 ? t.Ink3 : t.Muted;
                r.text(sbs[k].label, bx + (k < 2 ? 26 : 12), by + 16.5f, 10.5f, tc, FW::Regular);
                a.hit(sbs[k].id, bx, by, bw, 24, sbs[k].act, 0,
                      k == 1 ? c.path : c.id);
                bx += bw + 7;
            }
        }

        // 卡片本体可点击 → 选中（以前是 Act::None，点了没有任何反馈）
        a.hit("rev-card", cx, cy, cw, layout::RevCardH, Act::RevSelect, 0, c.id);
        cy += cardStride;
    }
    r.restoreClip();   // 结束卡片可视区裁剪

    // 空态：没有需要复核的变更时给明确说明，别留一片空白
    if (shown.empty()) {
        const float ex = cx + cw * 0.5f;
        const bool noMatch = !a.board.cards.empty();
        r.circle(ex, 168, 21, t.Card3);
        if (!noMatch) {
            // 勾图标
            std::vector<SkPoint> ck = {SkPoint::Make(ex - 8.0f, 168.0f),
                                       SkPoint::Make(ex - 2.5f, 174.5f),
                                       SkPoint::Make(ex + 8.5f, 161.0f)};
            r.polyline(ck, t.Lime, 2.2f);
        } else {
            // 放大镜：表示「有数据但没匹配上」
            r.ring(ex - 2, 167, 7, t.Muted, 1.6f);
            r.line(ex + 3, 172, ex + 8, 177, t.Muted, 1.6f);
        }
        r.text(noMatch ? "没有匹配的条目" : "没有待复核项", ex, 214, 14, t.Ink2, FW::Medium,
               Align::Center);
        if (noMatch) {
            std::string m = "没有路径或标题包含「" + a.st.searchText + "」的待复核项。";
            r.text(m.c_str(), ex, 236, 11.5f, t.Muted, FW::Regular, Align::Center);
            r.text("清空搜索框（×）可恢复全部条目。", ex, 256, 11.5f, t.Faint, FW::Regular,
                   Align::Center);
        } else {
            const char* h1 = a.summary.baseline > 0
                                 ? "本轮变更都在白名单内，或未触及高危/提醒规则。"
                                 : "还没有建立基线。建立基线后，高危与提醒级变更会出现在这里。";
            r.text(h1, ex, 236, 11.5f, t.Muted, FW::Regular, Align::Center);
            r.text("普通路径的变更不进待复核，可在「变更概览」里查看。", ex, 256, 11.5f, t.Faint,
                   FW::Regular, Align::Center);
        }
    }

    // ── 归档卡（h=184）
    //
    // 位置锚定到状态栏上沿，而不是写死 579：高 DPI / 小窗口下逻辑高度会变小
    // （192% 缩放时只有 530），写死坐标会让这块跑到屏幕外面去。
    float ay = layout::StatusY - 293;
    const float aw = cw;
    r.fill(cx, ay, aw, 184, t.Card, 12);
    r.stroke(cx, ay, aw, 184, t.Line, 12, 1);
    r.fill(cx, ay, aw, 26, t.Card2, 12);
    r.fill(cx, ay + 20, aw, 6, t.Card2, 0);
    r.text("已归档", cx + 12, ay + 18, 11, t.Ink2, FW::Medium);
    r.text("查看全部 ›", cx + aw - 12, ay + 18, 10.5f, t.LimeMuted, FW::Regular, Align::Right);
    a.hit("rev-arch-open", cx, ay, aw, 26, Act::ArchiveOpen);
    r.hline(cx, ay + 26, aw, t.Line2);

    for (size_t i = 0; i < a.board.archive.size() && i < 6; i++) {
        const ArchiveRow& row = a.board.archive[i];
        float ry = ay + 26 + 26 * (float)i + 4;
        SkColor dot = (row.dot == "cyan") ? t.Cyan : (row.dot == "blue" ? t.Blue : t.Line3);
        r.circle(cx + 14, ry + 10, 2, dot);
        r.textEllipsis(row.text.c_str(), cx + 24, ry + 14, aw - 160, 10.5f, t.Faint, FW::Regular);
        r.text(fmtTime(row.ts).c_str(), cx + aw - 12, ry + 14, 10, t.Faint, FW::Regular,
               Align::Right);
        // 行可点击 → 定位文件（以前是 Act::None，点了没反应）
        a.hit("rev-arch-row", cx, ry, aw, 26, Act::Locate, 0, row.text);
    }
    // 空态：归档区以前是一块纯白板，用户不知道是"没数据"还是"坏了"
    if (a.board.archive.empty()) {
        r.text("暂无归档记录", cx + 14, ay + 48, 11, t.Faint, FW::Regular);
        r.text("确认或忽略后的条目会出现在这里", cx + 14, ay + 68, 10.5f, t.Line3, FW::Regular);
    }

    // ── 折叠卡（h=82）—— 同样锚定状态栏上沿
    float fy = layout::StatusY - 103;
    r.fill(cx, fy, aw, 82, t.Sunken, 12);
    r.dashes(cx, fy, aw, 82, t.Line3, 12);
    r.text("系统噪声 · 已折叠", cx + 12, fy + 18, 11, t.Muted, FW::Medium);
    r.text("查看全部 ›", cx + aw - 12, fy + 18, 10.5f, t.LimeMuted, FW::Regular, Align::Right);
    a.hit("rev-folded-open", cx + aw - 100, fy, 100, 26, Act::ArchiveOpen);
    for (size_t i = 0; i < a.board.folded.size() && i < 2; i++) {
        float ry = fy + 26 + 26 * (float)i + 4;
        SkColor dot = (a.board.folded[i].dot == "cyan") ? t.Cyan
                      : (a.board.folded[i].dot == "blue" ? t.Blue : t.Line3);
        r.circle(cx + 14, ry + 10, 2, dot);
        r.textEllipsis(a.board.folded[i].text.c_str(), cx + 24, ry + 14, aw - 120, 10.5f, t.Faint,
                       FW::Regular);
    }
    a.hit("rev-folded-expand", cx, fy, aw, 82, Act::None);

    // ── 右侧汇总面板（x=750, w=318）
    r.fill(kPanelX(), 58, layout::PanelW, layout::StatusY - 58, t.Side);
    r.vline(kPanelX() + 0.5f, 58, layout::StatusY - 58, t.Line2);

    // 面板内容是「风险分布 + 14 天柱图 + 配额 + 为什么这 4 条 + 处理建议」，
    // 总高固定约 700 逻辑像素。高 DPI / 矮窗口下逻辑高度会缩到 530 甚至更少，
    // 内容会一路画到面板外面、压住底部那行"最早一条已堆积 N 小时"。
    // 裁到「状态栏上方 44px」，给底部那行提示留出位置。
    const float kPanelClipBottom = layout::StatusY - 44.0f;
    r.saveClip(kPanelX(), 58, layout::PanelW, std::max(0.0f, kPanelClipBottom - 58.0f));

    float px = kPanelX() + 14;
    float pw = layout::PanelW - 28;
    float py = 70;

    // 本轮风险分布
    r.text("本 轮 风 险 分 布", px, py, 10, t.Faint, FW::Bold, Align::Left, 0.14f * 10);
    py += 16;
    struct Bar {
        const char* label;
        int v;
        SkColor c;
    } bars[3] = {
        {"高危", a.board.high, t.Coral},
        {"提醒", a.board.mid, t.Amber},
        {"已忽略", a.board.ignored, t.Line3},
    };
    int maxv = std::max(1, std::max(a.board.high, std::max(a.board.mid, a.board.ignored)));
    for (int i = 0; i < 3; i++) {
        r.text(bars[i].label, px, py + 10, 11, t.Ink3, FW::Regular);
        float bw = (pw - 72) * (float)bars[i].v / (float)maxv;
        r.fill(px + 44, py + 4, pw - 72, 6, t.Card3, 3);
        if (bw > 0) r.fill(px + 44, py + 4, bw, 6, bars[i].c, 3);
        char n[8];
        snprintf(n, sizeof n, "%d", bars[i].v);
        r.text(n, px + pw, py + 10, 11, t.Ink2, FW::Medium, Align::Right);
        py += 20;
    }
    py += 18;

    // 近 14 天：柱状图 44 高 + 底部两个日期标签（基准 y≈333 起图，386 标日期）
    r.text("近 14 天 复 核", px, py, 10, t.Faint, FW::Bold, Align::Left, 0.14f * 10);
    py += 20;
    {
        int mx = 1;
        for (int i = 0; i < 14; i++) mx = std::max(mx, a.board.trend14[i]);
        const float bw = 11, gap = 5;
        for (int i = 0; i < 14; i++) {
            float h = 44.0f * (float)a.board.trend14[i] / (float)mx;
            if (h < 2) h = 2;
            SkColor c = (i == 13) ? t.Coral : t.Card3;
            r.fill(px + i * (bw + gap), py + 44 - h, bw, h, c, 1);
        }
        py += 50;
        r.text("11-02", px, py, 9, t.Faint, FW::Regular);
        r.text("11-08", px + pw * 0.5f - 12, py, 9, t.Faint, FW::Regular);
        r.text("今天", px + pw - 18, py, 9, t.Faint, FW::Regular, Align::Right);
        py += 18;
    }

    // 本轮配额：标题 → "4 / 每轮上限 20 条" → 进度条 → 两行说明
    r.text("本 轮 配 额", px, py, 10, t.Faint, FW::Bold, Align::Left, 0.14f * 10);
    py += 22;
    {
        char q[16];
        snprintf(q, sizeof q, "%d", a.board.quotaUsed);
        r.text(q, px, py + 22, 30, t.Ink, FW::Medium);
        float nw = r.textWidth(q, 30, FW::Medium);
        char cap[48];
        snprintf(cap, sizeof cap, "/ 每轮上限 %d 条", a.board.quotaCap);
        r.text(cap, px + nw + 8, py + 22, 11, t.Faint, FW::Regular);
        py += 34;
        r.fill(px, py, pw, 5, t.Card3, 3);
        r.fill(px, py, pw * (float)a.board.quotaPct / 100.0f, 5, t.Lime2, 3);
        py += 14;
        py += r.textBlock("配额只限制打扰次数，不限制记录；超出的变更照常记入变更流。", px, py, pw,
                          14, 10, t.Faint, FW::Regular);
        py += 16;
    }

    // 为什么是这 4 条：编号方块 + 文案（基准是 1/2/3 小方格）
    r.text("为 什 么 是 这 4 条", px, py, 10, t.Faint, FW::Bold, Align::Left, 0.14f * 10);
    py += 18;
    for (size_t i = 0; i < a.board.rules.size(); i++) {
        char num[8];
        snprintf(num, sizeof num, "%d", (int)i + 1);
        r.fill(px, py - 8, 14, 14, t.Card3, 3);
        r.text(num, px + 7, py + 3, 9, t.Muted, FW::Medium, Align::Center);
        py += r.textBlock(a.board.rules[i].c_str(), px + 20, py, pw - 20, 14, 10, t.Faint,
                          FW::Regular);
        py += 7;
    }

    // ── 处理建议（基准：3 条，编号 + 文件名 + 一句建议）
    //
    // 这块内容总高约 200，矮窗口下（200% 缩放时面板只有 ~470 高）会顶着
    // 底部那行"最早一条已堆积"画出去。这里先判断还剩多少空间：够就把 3 条
    // 都画完，不够就**整块跳过**（比只画半个标题、被裁一半干净得多）。
    const float kBottomHintY = layout::StatusY - 44.0f;   // 底部提示线所在位置
    const bool roomForSuggestions = (py + 16 + 14 + 3 * 47 + 12 <= kBottomHintY);
    if (roomForSuggestions) {
        r.hline(px, py + 2, pw, t.Line2);
        py += 16;
        r.text("处 理 建 议", px, py, 10, t.Faint, FW::Bold, Align::Left, 0.14f * 10);
        py += 14;
        struct Sug {
            const char* file;
            const char* tip;
        } sug[3] = {
            {"rtkaudmav.sys", "无签名 + 出现在驱动目录，建议先确认来源再决定。"},
            {"供应商_华东区.xlsx", "哈希一致、由 Excel 写入，可确认正确。"},
            {"blender_agent.exe", "签名与官方一致，建议加白名单避免重复打扰。"},
        };
        for (int i = 0; i < 3; i++) {
            char num[8];
            snprintf(num, sizeof num, "%d", i + 1);
            r.text(num, px, py + 4, 9.5f, t.Line3, FW::Bold);
            r.textEllipsis(sug[i].file, px + 12, py + 4, pw - 12, 10.5f, t.Ink2, FW::Medium);
            py += 15;
            float h2 = r.textBlock(sug[i].tip, px + 12, py, pw - 12, 14, 10, t.Faint,
                                   FW::Regular);
            py += h2 + 8;
        }
    }

    // 底部提示（锚定状态栏上沿）。注意要**先恢复裁剪**再画 —— 这一行位于
    // 面板裁剪区之外（StatusY-34 > StatusY-58），留在裁剪里会被整个剪掉。
    r.restoreClip();   // 结束右侧面板裁剪

    float by = layout::StatusY - 34;
    r.hline(px, by - 10, pw, t.Line2);
    r.circle(px + 3, by + 6, 2.5f, t.Coral);
    char warn[64];
    snprintf(warn, sizeof warn, "最早一条已堆积 %d 小时", a.board.oldestHours);
    r.text(warn, px + 12, by + 10, 10, t.Faint, FW::Regular);

    // 检查器
}

} // namespace pt
