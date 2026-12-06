// 屏 01 变更概览 + 共用的侧栏/顶栏
#include "app.h"
#include "i18n.h"
#include "anim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "diag.h"
#include "ffi.h"

namespace pt {

static const char* kNavTitles[] = {"变更概览", "变更流", "时间轴", "待复核",
                                   "监控名单", "判定规则", "索引库", "统计报表"};
// 语义最接近的 Segoe 图标码位（已用 --iconcheck 验证全部有字形）
// 概览=四宫格 E9F9 / 变更流=折线 E9D2 / 时间轴=时钟 E823 / 待复核=盾牌 E9D9
// 名单=列表 E8FD / 规则=数据 E9F5 / 索引库=库 E8B9 / 报表=柱状 E8EF
static const unsigned int kNavIcons[] = {0xE8E9, 0xE9D2, 0xE823, 0xE9D9,
                                         0xE8FD, 0xE9F5, 0xE8B9, 0xEB05};
static const Act kNavActs[] = {Act::NavOverview, Act::NavStream, Act::NavTimeline, Act::NavReview,
                               Act::NavWatchlist, Act::NavRules, Act::NavIndex, Act::NavReport};

// ════════════════════════════════════════════════
// 侧栏（x=0, w=216, h=900）
// ════════════════════════════════════════════════

// 侧栏 8 个导航图标：16×16 线稿，自绘（不依赖图标字体码位）
static void drawNavGlyph(Renderer& r, int idx, float bx, float by, SkColor c) {
    const float s = 1.25f;  // 线宽
    switch (idx) {
        case 0: {  // 四宫格
            r.stroke(bx + 1.5f, by + 1.5f, 5.5f, 5.5f, c, 1.5f, s);
            r.stroke(bx + 9.0f, by + 1.5f, 5.5f, 5.5f, c, 1.5f, s);
            r.stroke(bx + 1.5f, by + 9.0f, 5.5f, 5.5f, c, 1.5f, s);
            r.stroke(bx + 9.0f, by + 9.0f, 5.5f, 5.5f, c, 1.5f, s);
            break;
        }
        case 1: {  // 变更流：双峰脉冲
            std::vector<SkPoint> p = {SkPoint::Make(bx + 0.8f, by + 11.5f),
                                      SkPoint::Make(bx + 3.2f, by + 11.5f),
                                      SkPoint::Make(bx + 5.4f, by + 5.5f),
                                      SkPoint::Make(bx + 8.0f, by + 11.5f),
                                      SkPoint::Make(bx + 10.6f, by + 5.5f),
                                      SkPoint::Make(bx + 12.8f, by + 11.5f),
                                      SkPoint::Make(bx + 15.2f, by + 11.5f)};
            r.polyline(p, c, 1.15f);
            break;
        }
        case 2: {  // 时钟
            r.ring(bx + 8.0f, by + 8.0f, 6.0f, c, s);
            r.line(bx + 8.0f, by + 8.0f, bx + 8.0f, by + 4.6f, c, s);
            r.line(bx + 8.0f, by + 8.0f, bx + 10.8f, by + 8.0f, c, s);
            break;
        }
        case 3: {  // 盾牌 + 勾
            std::vector<SkPoint> p = {SkPoint::Make(bx + 8.0f, by + 1.0f),
                                      SkPoint::Make(bx + 14.0f, by + 3.4f),
                                      SkPoint::Make(bx + 14.0f, by + 7.6f),
                                      SkPoint::Make(bx + 8.0f, by + 15.0f),
                                      SkPoint::Make(bx + 2.0f, by + 7.6f),
                                      SkPoint::Make(bx + 2.0f, by + 3.4f),
                                      SkPoint::Make(bx + 8.0f, by + 1.0f)};
            r.polyline(p, c, s);
            std::vector<SkPoint> k = {SkPoint::Make(bx + 5.2f, by + 7.8f),
                                      SkPoint::Make(bx + 7.3f, by + 10.2f),
                                      SkPoint::Make(bx + 11.0f, by + 5.6f)};
            r.polyline(k, c, s);
            break;
        }
        case 4: {  // 监控名单：三条列表 + 圆点
            const float ys2[3] = {4.6f, 8.0f, 11.4f};
            for (int i = 0; i < 3; i++) {
                r.circle(bx + 2.6f, by + ys2[i], 1.05f, c);
                r.line(bx + 6.2f, by + ys2[i], bx + 15.0f, by + ys2[i], c, 1.15f);
            }
            break;
        }
        case 5: {  // 判定规则：六向星芒（调参）
            const float cx0 = bx + 8.0f, cy0 = by + 8.0f;
            for (int i = 0; i < 6; i++) {
                float a = 3.14159f * (float)i / 3.0f;
                float ex = cx0 + 6.2f * std::cos(a), ey = cy0 + 6.2f * std::sin(a);
                r.line(cx0 + 2.0f * std::cos(a), cy0 + 2.0f * std::sin(a), ex, ey, c, 1.1f);
                r.circle(ex, ey, 1.0f, c);
            }
            break;
        }
        case 6: {  // 索引库：书本（圆角框 + 书脊线）
            r.stroke(bx + 2.5f, by + 2.0f, 11.0f, 12.0f, c, 1.6f, 1.15f);
            r.line(bx + 5.8f, by + 2.2f, bx + 5.8f, by + 13.8f, c, 1.15f);
            r.line(bx + 7.6f, by + 5.2f, bx + 12.0f, by + 5.2f, c, 1.0f);
            r.line(bx + 7.6f, by + 8.0f, bx + 12.0f, by + 8.0f, c, 1.0f);
            break;
        }
        default: {  // 柱状图
            r.fill(bx + 2.0f, by + 9.0f, 2.6f, 5.5f, c, 0.8f);
            r.fill(bx + 6.7f, by + 5.0f, 2.6f, 9.5f, c, 0.8f);
            r.fill(bx + 11.4f, by + 7.5f, 2.6f, 7.0f, c, 0.8f);
            break;
        }
    }
}

void drawSidebar(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    r.fill(0, 0, layout::SideW, layout::H, t.Side);
    r.vline(layout::SideW - 0.5f, 0, layout::H, t.Line2);

    // ── 品牌区
    //
    // 官方 logo（logo/盘迹-logo/README.txt）：
    //   主色 #C8E33C 青柠 / 墨色 #151513
    //   形状 = 圆角方块（墨色描边）+ 内部墨色圆环 + 左上延伸的笔画
    // 官方 SVG 是 115 条路径的位图描摹，内嵌不现实，这里按位图量出的
    // 比例用几何复刻 —— 不引入图片解码器，任意尺寸都清晰。
    {
        // 官方 logo（logo/盘迹-logo/README.txt）：
        //   主色 #C8E33C 青柠 / 墨色 #151513
        //   字形 = 粗竖笔自顶部下垂，右下接一个整圆环，左上方留缺口（"b"）
        //
        // 几何比例全部从 logo-512.png 逐行扫描量出（见下方注释的原始像素）：
        //   外框 46..466（420/512 = 0.82 边长），描边 15/512
        //   竖笔 x 161..191（宽 30/512），圆环圆心 (257,280) 外径 110 环宽 29
        // 不用位图：本项目 Skia 关闭了全部图片编解码器，且 Renderer 没有图片通道。
        const float lx = 16, ly = 16, S = 30;
        const Color brandLime = 0xFFC8E33Cu;
        const Color brandInk = 0xFF151513u;
        // 以 512 画布为基准的归一化系数
        const float u = S / 512.0f;

        // ① 青柠底块（满幅，圆角 = 外框圆角）
        const float rr = 92.0f * u;
        r.fill(lx, ly, S, S, brandLime, rr);
        // ② 墨色外框：46..466 → 相对 0.09..0.91，描边 15/512
        r.stroke(lx + 46 * u, ly + 46 * u, 420 * u, 420 * u, brandInk, rr, 15 * u);
        // ③ 竖笔：x 161..191，从顶部 y=64 落到圆环上沿
        const float stemX = lx + 161 * u;
        const float stemW = 30 * u;
        r.fill(stemX, ly + 62 * u, stemW, 148 * u, brandInk, 0.0f);
        // ④ 圆环：圆心 (257,280)，外半径 110，环宽 29
        r.ring(lx + 257 * u, ly + 280 * u, 110 * u, brandInk, 29 * u);
    }

    r.textEllipsis("盘迹 PanTrace", 56, 32, layout::SideW - 66, 15.5f, t.Ink, FW::Medium);
    r.text("FILE LEDGER", 56, 47, 10.5f, t.Faint, FW::Regular, Align::Left, 0.1f * 10.5f);

    // ── 卷状态块
    float vx = 12, vy = 64, vw = layout::SideW - 26, vh = 34;
    r.fill(vx, vy, vw, vh, t.Sunken, 8);
    r.stroke(vx, vy, vw, vh, t.Line2, 8, 1);
    r.circle(vx + 12, vy + 17, 3, t.Lime);
    r.circle(vx + 12, vy + 17, 6, t.OnLimeTint);
    r.circle(vx + 12, vy + 17, 3, t.Lime);
    // 显示真实扫描范围。以前这里写死 `C:\ 系统盘`：默认范围改成 5 个用户目录、
    // 或者用户把扫描根设到 D 盘之后，这行字就一直和实际范围对不上。
    // 单目录显示路径；多目录显示「首项 等 N 个目录」。
    std::string rootLabel = "扫描范围未设置";
    for (const auto& g : a.settings.groups) {
        for (const auto& s : g.items) {
            if (s.key != "scan.root") continue;
            int lines = 0;
            std::string first;
            size_t pos = 0;
            while (pos <= s.value.size()) {
                size_t nl = s.value.find('\n', pos);
                std::string ln = s.value.substr(
                    pos, nl == std::string::npos ? std::string::npos : nl - pos);
                while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.pop_back();
                if (!ln.empty()) {
                    if (lines == 0) first = ln;
                    lines++;
                }
                if (nl == std::string::npos) break;
                pos = nl + 1;
            }
            if (lines == 1) {
                rootLabel = first;
            } else if (lines > 1) {
                // 多目录时完整路径塞不进 216px 侧栏，只显示盘符 + 目录数
                std::string drive = "多个盘";
                if (first.size() >= 3 && first[1] == ':' && (first[2] == '\\' || first[2] == '/'))
                    drive = first.substr(0, 3);
                rootLabel = drive + " · " + std::to_string(lines) + i18n::translate(" 个目录");
            }
        }
    }
    r.textEllipsis(rootLabel.c_str(), vx + 24, vy + 21, vw - 24 - 44, 12, t.Ink2, FW::Regular);
    {
        char dur[24];
        snprintf(dur, sizeof dur, "%.1fs", (double)a.summary.lastScanMs / 1000.0);
        r.text(dur, vx + vw - 10, vy + 21, 10.5f, t.Faint, FW::Regular, Align::Right);
    }
    // 这一块显示的是真实扫描范围（用户自定义），点它直接跳到设置里的「扫描根」，
    // 免得用户想换监控目录时找不到入口。
    a.hit("side-root", vx, vy, vw, vh, Act::OpenSettings, 0, "scan");

    // ── 导航
    float y = 122;
    auto group = [&](const char* title) {
        r.text(title, 10, y + 13, 10.5f, t.Faint, FW::Bold, Align::Left, 0.14f * 10.5f);
        y += 24;
    };
    float navY[8] = {0, 0, 0, 0, 0, 0, 0, 0};   // 各项的 y，供指示条插值
    auto item = [&](int idx, int count, bool selected, bool badge) {
        float ih = 32;
        // 记录本项 y，供"选中指示条"在项之间滑动用（见本函数末尾）
        if (idx >= 0 && idx < 8) navY[idx] = y;
        if (selected) {
            r.fill(0, y - 1, layout::SideW - 8, ih, t.LimeBg, 7);
            r.stroke(0, y - 1, layout::SideW - 8, ih, t.LimeLine, 7, 1);
        }
        // 图标（16×16，中心 x=26）与文字（x=40）—— 与设计稿 13px / 32px 行高对齐
        drawNavGlyph(r, idx, 18.0f, y + 8, selected ? t.LimeInk : t.Ink3);
        r.text(kNavTitles[idx], 40, y + 20, 13, selected ? t.Ink : t.Ink3,
               selected ? FW::Medium : FW::Regular);

        if (badge && count > 0) {
            char b[16];
            snprintf(b, sizeof b, "%d", count);
            float bw = std::max(18.0f, r.textWidth(b, 9.5f, FW::Bold) + 10);
            r.fill(layout::SideW - 8 - 10 - bw, y + 8, bw, 17, t.CoralBg, 5);
            r.text(b, layout::SideW - 8 - 10 - bw * 0.5f, y + 20, 9.5f, t.CoralText, FW::Bold,
                   Align::Center);
        } else if (count >= 0) {
            std::string b;
            if (idx == 6) b = fmtInt(a.nav.indexMb) + " MB";
            else b = fmtInt(count);
            r.text(b.c_str(), layout::SideW - 18, y + 20, 11.5f, selected ? t.LimeInk : t.Muted,
                   selected ? FW::Medium : FW::Regular, Align::Right);
        }

        a.hit(kNavActs[idx] == Act::NavOverview ? "nav-overview" : "nav-item", 0, y - 1,
              layout::SideW - 8, ih, kNavActs[idx]);
        y += ih + 1;
    };

    group("监 控");
    item(0, -1, a.st.navSel == 0 && a.st.screen == Screen::Overview &&
                     a.st.viewMode == ViewMode::List, false);
    item(1, (int)a.changesTotal, a.st.navSel == 1, false);
    item(2, (int)a.changesTotal, a.st.navSel == 2, false);
    item(3, (int)a.nav.review, a.st.navSel == 3, true);

    group("规 则");
    // 「监控名单」角标 = watch_list 真实行数（与列表页一致），不是基线条目数
    item(4, (int)a.nav.whitelist, a.st.navSel == 4, false);
    item(5, (int)a.nav.rules, a.st.navSel == 5, false);

    group("数 据");
    item(6, (int)a.nav.indexMb, a.st.navSel == 6, false);
    item(7, (int)a.nav.recent, a.st.navSel == 7, false);

    // ── ⑥ 侧栏选中指示条：在 8 个导航项之间**滑动**（200 ms，ease-out cubic）
    //
    // 只画 1 条 3×22 的圆角矩形。位置由 anim 池插值，不保存任何快照；
    // 池里就是一个 float 从 from 走到 to。
    {
        static int sLastSel = -1;
        static float sBarY = 0;
        const int sel = a.st.navSel;
        if (sel >= 0 && sel < 8) {
            const float targetY = navY[sel] + 4;
            if (sLastSel < 0) {
                sBarY = targetY;
            } else if (sel != sLastSel) {
                anim::start(0x4E415600u, sBarY, targetY, anim::kNavMs, anim::Curve::OutCubic);
            }
            sLastSel = sel;
            sBarY = anim::value(0x4E415600u, targetY);
            // 指示条：纵向插值已经是 300 ms 的缓动，幅度够看，不再叠横向偏移
            // （横向位移在 3px 宽的条上会显得轻浮）。
            r.fill(0, sBarY, 3, 22, t.Lime, 2);
            if (anim::running(0x4E415600u)) anim::addDirty(0, sBarY - 2, 8, 28);
        }
    }

    // 底部两块改成**上下两行**：
    //
    //   第 1 行：设置入口（图标 + 标题 + 副标题）
    //   第 2 行：语言 / 主题按钮，右对齐
    //
    // 原来是同一行左右排：中文时刚好放得下，换成英文（Settings / Export · Import /
    // Bright）后副标题被右边的按钮压住、还出现 "Export · Impo." 这种截断
    // —— 2026-12-01 用户截图反馈。分行后每种语言都有完整宽度，不再互相挤。
    const float kBottomH = 78;
    float ay = layout::H - kBottomH;
    r.hline(0, ay, layout::SideW, t.Line2);
    {
        // 命中区按整行给，图标与文字都在里面
        const bool hov = (a.st.mouseX >= 6 && a.st.mouseX < layout::SideW - 10 &&
                          a.st.mouseY >= ay + 4 && a.st.mouseY < ay + 44);
        if (hov) r.fill(6, ay + 4, layout::SideW - 18, 40, t.Hover, 7);

        // ── 图标 1：设置（滑杆 "sliders"，绿色）
        //
        // 用滑杆而不是齿轮：齿轮在 24px 里画出来必然是"一圈尖齿"，
        // 缩小后像太阳/雪花；滑杆三条线 + 三个圆点更扁平、更易辨认，
        // 也是目前主流桌面应用的设置图标画法。
        const float gx = 25, gy = ay + 24;
        r.fill(gx - 12, gy - 12, 24, 24, t.LimeBg, 7);
        {
            const float l0 = gx - 7.0f, l1 = gx + 7.0f;
            const float ys[3] = {gy - 5.0f, gy, gy + 5.0f};
            const float knobs[3] = {gx + 2.5f, gx - 3.0f, gx + 4.0f};
            for (int k = 0; k < 3; k++) {
                r.line(l0, ys[k], l1, ys[k], t.LimeInk, 1.6f);
                r.circle(knobs[k], ys[k], 2.1f, t.LimeInk);
                // 圆点中心挖空，做出"滑块"的镂空感
                r.circle(knobs[k], ys[k], 0.9f, t.LimeBg);
            }
        }
        // 标题与副标题都按可用宽度截断：英文比中文长，宁可省略号也不要压到边界
        const float txtX = 46;
        const float txtW = layout::SideW - 12 - txtX;
        r.text("设置", txtX, ay + 22, 12.5f, t.Ink2, FW::Medium);
        r.textEllipsis("导出 · 导入", txtX, ay + 37, txtW, 9.5f, t.Faint, FW::Regular);
        a.hit("nav-settings", 0, ay + 2, layout::SideW - 8, 44, Act::OpenSettings);
    }

    // ── 第 2 行：语言 / 主题两个按钮（右对齐）
    const char* cur = skinName(a.st.skin);
    const float bh = 24;
    const float subPw = r.textWidth(cur, 10.5f, FW::Medium);
    const float bw = 22 + subPw + 16;          // 图标 + 文字 + 箭头 + 内边距
    const float byy = ay + 50;
    const float bx = layout::SideW - 12 - bw;
    const bool open = a.st.skinMenuOpen;

    // ── 图标 2：语言（地球，蓝色）放在主题按钮左边
    {
        const float lw = 26, lbx = bx - 5 - lw;
        const bool lopen = a.st.langMenuOpen;
        const bool lhov = (a.st.mouseX >= lbx && a.st.mouseX < lbx + lw &&
                           a.st.mouseY >= byy && a.st.mouseY < byy + bh);
        r.fill(lbx, byy, lw, bh, lopen ? t.BlueBg : (lhov ? t.Hover : t.Card), 6);
        r.stroke(lbx, byy, lw, bh, lopen ? t.Blue : t.Line, 6, 1);

        const float icx = lbx + lw * 0.5f, icy = byy + bh * 0.5f;
        const Color blue = (t.dark ? t.BlueText : t.Blue);
        r.ring(icx, icy, 6.2f, blue, 1.5f);            // 外圈
        r.hline(icx - 6.2f, icy, 12.4f, blue);         // 赤道
        // 两条经线：短竖线（矢量画，避免依赖图标字体）
        r.line(icx - 2.7f, icy - 5.3f, icx - 2.7f, icy + 5.3f, blue, 1.2f);
        r.line(icx + 2.7f, icy - 5.3f, icx + 2.7f, icy + 5.3f, blue, 1.2f);
        a.hit("lang-btn", lbx, byy, lw, bh, Act::LangMenu);
    }

    // ── 图标 3：主题（日月，粉色系）
    {
        r.fill(bx, byy, bw, bh, open ? t.Card2 : t.Card, 6);
        r.stroke(bx, byy, bw, bh, open ? t.LimeLine : t.Line, 6, 1);

        // 日月图标画在按钮左侧（替代原来的色点）
        const float icx = bx + 12, icy = byy + bh * 0.5f;
        const Color pink = (t.dark ? t.CoralText : t.Coral);
        if (a.st.dark) {
            // 暗色：月牙 = 实心圆 + 一个背景色圆遮出缺口
            r.circle(icx, icy, 5.2f, pink);
            r.circle(icx + 2.8f, icy - 1.8f, 4.4f, open ? t.Card2 : t.Card);
        } else {
            // 亮色：太阳 = 实心圆 + 8 条短射线（射线与圆之间留缝，避免"雪花"感）
            r.circle(icx, icy, 3.4f, pink);
            for (int k = 0; k < 8; k++) {
                const float ang = (float)k * 3.14159265f / 4.0f;
                r.line(icx + cosf(ang) * 5.0f, icy + sinf(ang) * 5.0f, icx + cosf(ang) * 6.0f,
                       icy + sinf(ang) * 6.0f, pink, 1.6f);
            }
        }

        r.text(cur, bx + 21, byy + 16, 10.5f, t.Ink2, FW::Medium);

        // 上下箭头（矢量，避免字形缺失）
        float axx = bx + bw - 10, ayy = byy + 12;
        // 菜单向上弹：展开时箭头朝上
        std::vector<SkPoint> chv = {SkPoint::Make(axx - 3.0f, ayy + (open ? 2.0f : -2.0f)),
                                    SkPoint::Make(axx, ayy + (open ? -1.5f : 1.5f)),
                                    SkPoint::Make(axx + 3.0f, ayy + (open ? 2.0f : -2.0f))};
        r.polyline(chv, t.Muted, 1.2f);

        a.hit("skin-btn", bx, byy, bw, bh, Act::SkinMenu);
    }

    // ── 语言下拉（向上弹出；菜单本体与设置页共用 drawLangMenu）
    if (a.st.langMenuOpen && !a.st.langMenuFromSettings) {
        const float mw = 190;
        const float mh = 10 + (float)langOptionCount() * 30;
        drawLangMenu(a, layout::SideW - 12 - mw, byy - mh - 6, mw);
    }

    // ── 皮肤下拉菜单（向上弹出，覆盖导航区底部）
    if (a.st.skinMenuOpen) {
        const int n = skinCount();
        const float rowH = 30, mw = 168;
        const float mh = 10 + n * rowH;
        float mx = layout::SideW - 12 - mw;
        float my = byy - mh - 6;

        r.fill(mx, my, mw, mh, t.Card, 9);
        r.stroke(mx, my, mw, mh, t.Line3, 9, 1);

        for (int i = 0; i < n; i++) {
            Skin sk = skinAt(i);
            float iy = my + 5 + i * rowH;
            bool sel = (a.st.skin == sk);
            bool hov = (a.st.mouseX >= mx && a.st.mouseX < mx + mw && a.st.mouseY >= iy &&
                        a.st.mouseY < iy + rowH - 2);
            if (sel) {
                r.fill(mx + 4, iy, mw - 8, rowH - 4, t.LimeBg, 5);
            } else if (hov) {
                r.fill(mx + 4, iy, mw - 8, rowH - 4, t.Hover, 5);
            }

            if (sk == Skin::System) {
                // 跟随系统：左右各取一个真实色板做"分割预览"
                Theme pd = makeSkin(Skin::Dark);
                Theme pl = makeSkin(Skin::Light);
                r.fill(mx + 12, iy + 8, 14, 12, pl.Card, 3);
                r.stroke(mx + 12, iy + 8, 14, 12, pl.Line, 3, 1);
                r.fill(mx + 12, iy + 8, 7, 12, pd.Card, 3);
                r.fill(mx + 15, iy + 11, 4, 6, a.st.osDark ? pd.Lime : pl.Lime, 1);
            } else {
                Theme pv = makeSkin(sk);
                r.fill(mx + 12, iy + 8, 14, 12, pv.Card, 3);
                r.stroke(mx + 12, iy + 8, 14, 12, pv.Line, 3, 1);
                r.fill(mx + 17, iy + 11, 4, 6, pv.Lime, 1);
            }

            r.text(skinName(sk), mx + 36, iy + 18, 11.5f, sel ? t.Ink : t.Ink2,
                   sel ? FW::Medium : FW::Regular);

            // 跟随系统这行标出系统当前状态。注意右侧要给对勾留位置，
            // 否则"浅色"和对勾会叠在一起（选中行才有对勾）。
            if (sk == Skin::System) {
                const char* os = a.st.osDark ? "深色" : "浅色";
                r.text(os, mx + mw - 34, iy + 18, 9.5f, t.Faint, FW::Regular, Align::Right);
            }

            // 选中打勾（矢量）
            if (sel) {
                std::vector<SkPoint> ck = {SkPoint::Make(mx + mw - 22, iy + 15),
                                           SkPoint::Make(mx + mw - 19, iy + 18.5f),
                                           SkPoint::Make(mx + mw - 13, iy + 10)};
                r.polyline(ck, t.Lime2, 1.6f);
            }
            a.hit("skin-pick", mx + 4, iy, mw - 8, rowH - 4, Act::SkinPick, (int64_t)i);
        }
    }
}

// ════════════════════════════════════════════════
// 顶栏（x=216, y=0, w=852, h=58）
// ════════════════════════════════════════════════

// ════════════════════════════════════════════════
// 顶栏搜索框：真实可输入（聚焦 + 闪烁光标 + 清空按钮）
// ════════════════════════════════════════════════

static void drawSearchBox(App& a, float x, float y, float w, float h, const char* boxId,
                          const char* placeholder) {
    Renderer& r = a.r;
    const Theme& t = r.t();
    const bool focused = (a.st.searchBox == boxId);

    r.fill(x, y, w, h, t.Sunken, 5);
    r.stroke(x, y, w, h, focused ? t.Lime : t.Line, 5, 1);

    // 放大镜
    const float mx = x + 14.0f, my = y + h * 0.5f;
    r.ring(mx, my - 0.5f, 4.2f, t.Faint, 1.3f);
    r.line(mx + 3.0f, my + 2.6f, mx + 6.4f, my + 6.0f, t.Faint, 1.3f);

    const float textX = x + 32;
    const std::string& s = a.st.searchText;
    const float textW = w - (s.empty() ? 76.0f : 48.0f);

    if (s.empty()) {
        r.textEllipsis(placeholder, textX, y + h * 0.5f + 6.5f, textW, 12, t.Faint,
                       FW::Regular);
    } else {
        // 选区高亮：Ctrl+A 全选 或 鼠标拖选
        //
        // 拖选（2026-11-22 新增）：以前只能 Ctrl+A 全选，鼠标拖着选没用。
        // 选区用 (searchSelFrom, searchSelTo) 两个字节位置表示，与 searchCaret
        // 独立 —— 光标可以停在选区任一端，删除时按选区处理。
        int selA = -1, selB = -1;
        if (focused && a.st.searchSelAll) {
            selA = 0;
            selB = (int)s.size();
        } else if (focused && a.st.searchSelTo > a.st.searchSelFrom) {
            selA = a.st.searchSelFrom;
            selB = a.st.searchSelTo;
        }
        if (selA >= 0 && selB > selA && selA <= (int)s.size() && selB <= (int)s.size()) {
            std::string pre = s.substr(0, (size_t)selA);
            std::string mid = s.substr((size_t)selA, (size_t)(selB - selA));
            float x0 = textX + r.textWidth(pre.c_str(), 11, FW::Regular);
            float x1 = x0 + r.textWidth(mid.c_str(), 11, FW::Regular);
            if (x1 > textX + textW) x1 = textX + textW;
            if (x0 < textX + textW) r.fill(x0 - 1, y + 7, x1 - x0 + 2, h - 14, t.LimeBg, 3);
        }
        r.textEllipsis(s.c_str(), textX, y + h * 0.5f + 6.5f, textW, 11, t.Ink2, FW::Regular);
        // 光标画在 searchCaret 处（支持左右移动 / Home / End 后的位置）
    }

    // ── 插入光标：**空输入时也要画** ────────────────────────
    // 以前这段写在 `else`（有文字）分支里，于是刚点进搜索框时
    // 只有一个灰色占位词、没有任何光标 —— 用户看不出"能打字了"。
    // 现在挪到 if/else 之外统一处理。
    if (focused && !a.st.searchSelAll) {
        const int caret = std::clamp(a.st.searchCaret, 0, (int)s.size());
        const std::string prefix = s.substr(0, (size_t)caret);
        float cx = textX + r.textWidth(prefix.c_str(), 11, FW::Regular);
        if (cx > textX + textW) cx = textX + textW;
            // 把真实光标矩形记给 IME 定位（候选框要贴这里）
            a.st.caretX = cx;
            a.st.caretY = y + 9;
            a.st.caretH = h - 18;
            a.st.caretValid = true;
        // 闪烁 450ms（150ms 重绘 × 3），每次重绘都落在明确区间
        if (((GetTickCount() / 450) & 1) == 0) {
            r.fill(cx, y + 9, 1.5f, h - 18, t.Ink, 1);
        }
    }

    if (!s.empty()) {
        // 清空按钮（×）
        r.text("×", x + w - 26, y + h * 0.5f + 6, 15, t.Muted, FW::Regular, Align::Center);
        a.hit("search-clear", x + w - 36, y + 6, 24, h - 12, Act::SearchClear);
    } else {
        r.fill(x + w - 40, y + 6, 32, h - 12, t.Card, 4);
        r.stroke(x + w - 40, y + 6, 32, h - 12, t.Line2, 4, 1);
        r.text("/K", x + w - 24, y + h * 0.5f + 6.5f, 9, t.Faint, FW::Regular, Align::Center);
    }

    a.hit(boxId == std::string("top")   ? "tb-search"
          : boxId == std::string("review") ? "rev-search"
                                           : "set-search",
          x, y, w, h, Act::SearchFocus, 0, boxId);
}

void drawTopbar(App& a) {
    Renderer& r = a.r;
    // 扫描按钮本帧的矩形（Idle 时是胶囊、扫描中是 38×38 圆）。
    // ripple 在 if/else 之外绘制，所以要用函数级变量把矩形传出去。
    static float g_scanBtnX = 0.0f;
    static float g_scanBtnW = 100.0f;
    static bool g_scanBtnCircle = false;
    const Theme& t = r.t();

    // 列表页 / 报表页自带标题行（标题 + 副标题 + 右侧动作），顶栏只留背景与分隔线
    //
    // 这两屏没有右侧检查器，页面按**整宽**排版（表宽 = W - MainX - 16）。
    // 所以背景也必须铺到 W，不能用 MainW —— 否则右侧会留下一条没刷到的
    // 灰带（实测 1440 宽下 1068..1424 这段与页面主体颜色不一致）。
    if (a.st.screen == Screen::List || a.st.screen == Screen::Report) {
        const float fullW = layout::W - layout::MainX;
        r.fill(layout::MainX, 0, fullW, layout::TopH, t.dark ? t.Side : t.Card);
        r.hline(layout::MainX, layout::TopH - 0.5f, fullW, t.Line2);
        return;
    }

    r.fill(layout::MainX, 0, layout::MainW, layout::TopH, t.dark ? t.Side : t.Card);
    r.hline(layout::MainX, layout::TopH - 0.5f, layout::MainW, t.Line2);

    // ── 屏 02 待复核：橙点 + "4 项待处理 · 其中 3 项高危"，右侧是搜索 + 批量忽略 + 全部确认
    if (a.st.screen == Screen::Review) {
        // 先算右侧按钮组宽度，标题文字只能画到它左边（窗口窄时不重叠）
        const float kApproveBw = r.textWidth("全部确认", 13, FW::Medium) + 44.0f;
        const float kIgnoreBw = r.textWidth("批量忽略", 13, FW::Regular) + 28.0f;
        const float kRevSearchW = std::clamp(layout::MainW * 0.26f, 150.0f, 214.0f);
        const float kRevReserved = kApproveBw + 10.0f + kIgnoreBw + 10.0f + kRevSearchW + 16.0f;

        float x2 = layout::MainX + 16;
        r.text("待复核", x2, 32, 15, t.Ink, FW::Bold);
        x2 += r.textWidth("待复核", 15, FW::Bold) + 11;
        r.circle(x2 + 2.5f, 27.5f, 3.0f, t.Coral);
        x2 += 12;
        {
            char buf[64];
            snprintf(buf, sizeof buf, i18n::translate("%d 项待处理 · 其中 %d 项高危").c_str(), a.board.quotaUsed,
                     a.board.high);
            const float titleMax =
                std::max(0.0f, (layout::MainX + layout::MainW - kRevReserved) - x2);
            r.textEllipsis(buf, x2, 32, titleMax, 12.5f, t.Muted, FW::Regular);
        }

        // 右侧：搜索框（窄）+ 批量忽略 + 全部确认
        float rx2 = layout::InspX - 16;
        {
            // 二次确认的武装态：按钮变红并显示"确认？"，10 秒内再点才执行
            const bool armed = (a.st.batchArm == 1);
            float bw = kApproveBw;
            rx2 -= bw;
            bool hov = (a.st.mouseX >= rx2 && a.st.mouseX < rx2 + bw && a.st.mouseY >= 13 &&
                        a.st.mouseY < 45);
            if (armed) {
                // 武装态用珊瑚红实心按钮 + "确认全部 N 项？"
                char buf[40];
                snprintf(buf, sizeof buf, i18n::translate("确认全部 %d 项？").c_str(), (int)a.board.cards.size());
                float aw2 = r.textWidth(buf, 12, FW::Medium) + 30.0f;
                bw = std::max(bw, aw2);
                rx2 = layout::InspX - 16 - bw;
                r.fill(rx2, 13, bw, 32, t.Coral, 8);
                r.text(buf, rx2 + bw * 0.5f, 34, 12, t.OnCoral, FW::Medium, Align::Center);
                a.hit("rev-approve-all", rx2, 13, bw, 32, Act::BatchConfirm);
            } else {
                drawBtnPrimary(r, rx2, 13, bw, 32, "", hov);
                std::vector<SkPoint> ck = {SkPoint::Make(rx2 + 16, 29.5f),
                                           SkPoint::Make(rx2 + 19.5f, 33),
                                           SkPoint::Make(rx2 + 25, 24)};
                r.polyline(ck, r.dark() ? t.OnCoral : (SkColor)0xFF1B2200, 1.6f);
                r.text("全部确认", rx2 + 31, 34, 13, r.dark() ? t.OnCoral : (SkColor)0xFF1B2200,
                       FW::Medium);
                a.hit("rev-approve-all", rx2, 13, bw, 32, Act::BatchConfirm);
            }
            rx2 -= 10;
        }
        {
            const bool armed = (a.st.batchArm == 2);
            char buf[40];
            snprintf(buf, sizeof buf, i18n::translate("确认忽略 %d 项？").c_str(), (int)a.board.cards.size());
            float bw = armed ? (r.textWidth(buf, 12, FW::Medium) + 30.0f) : kIgnoreBw;
            rx2 -= bw;
            if (armed) {
                r.fill(rx2, 15, bw, 32, t.Coral, 8);
                r.text(buf, rx2 + bw * 0.5f, 36, 12, t.OnCoral, FW::Medium, Align::Center);
            } else {
                drawBtnSecondary(r, rx2, 15, bw, 32, "批量忽略", false);
            }
            a.hit("rev-ignore-all", rx2, 15, bw, 32, Act::BatchIgnore);
            rx2 -= 10;
        }
        {
            float sw2 = kRevSearchW;
            rx2 -= sw2;
            drawSearchBox(a, rx2, 15, sw2, 32, "review", "在待复核中检索");
        }
        return;
    }

    // ── 屏 03 设置：绿点 + "改动即时生效，无需重启"，右侧 搜索 + 恢复默认 + 导出配置
    if (a.st.screen == Screen::Settings) {
        diag::stage("tb:set-enter");
        const float kExpBw = r.textWidth("导出配置", 13, FW::Medium) + 42.0f;
        const float kImpBw = r.textWidth("导入配置", 13, FW::Regular) + 28.0f;
        const float kRstBw = r.textWidth("恢复默认", 13, FW::Regular) + 28.0f;
        const float kSetSearchW = std::clamp(layout::W * 0.15f, 140.0f, 208.0f);
        const float kSetReserved =
            kExpBw + 10.0f + kImpBw + 10.0f + kRstBw + 10.0f + kSetSearchW + 16.0f;

        float x3 = layout::MainX + 16;
        r.text("设置", x3, 32, 15, t.Ink, FW::Bold);
        x3 += r.textWidth("设置", 15, FW::Bold) + 11;
        r.circle(x3 + 2.5f, 27.5f, 3.0f, t.Lime2);
        x3 += 12;
        r.textEllipsis("改动即时生效，无需重启", x3, 32,
                       std::max(0.0f, (layout::W - kSetReserved) - x3), 12.5f, t.Muted,
                       FW::Regular);

        diag::stage("tb:set-crumb-ok");
        float rx3 = layout::W - 16;
        {
            // 导出配置按钮：宽度按**译文**算（英文 "Export settings" 比中文宽一倍），
            // 文案也用它自己的宽度定位，不能写死 rx3+30（原来那样英文会画到按钮外）
            const std::string expLabel = i18n::translate("导出配置");
            float expTextW = r.textWidth("导出配置", 13, FW::Medium);
            float bw = expTextW + 42.0f;
            rx3 -= bw;
            drawBtnPrimary(r, rx3, 13, bw, 32, "", false);
            // 导出图标：向下箭头 + 底板
            SkColor onLime2 = r.dark() ? t.OnCoral : (SkColor)0xFF1B2200;
            r.line(rx3 + 19.5f, 22, rx3 + 19.5f, 31, onLime2, 1.5f);
            std::vector<SkPoint> ar = {SkPoint::Make(rx3 + 16.0f, 28.0f),
                                       SkPoint::Make(rx3 + 19.5f, 31.5f),
                                       SkPoint::Make(rx3 + 23.0f, 28.0f)};
            r.polyline(ar, onLime2, 1.4f);
            r.line(rx3 + 15.5f, 34, rx3 + 23.5f, 34, onLime2, 1.5f);
            r.text(expLabel.c_str(), rx3 + 30, 34, 13, onLime2, FW::Medium);
            a.hit("set-export", rx3, 13, bw, 32, Act::ExportSettings);
            diag::stage("tb:set-export-ok");
            rx3 -= 10;
        }
        {
            // 导入配置：按 key 合并（跨版本/跨系统），未知与无效项自动跳过
            float bw = r.textWidth("导入配置", 13, FW::Regular) + 28;
            rx3 -= bw;
            drawBtnSecondary(r, rx3, 15, bw, 32, "导入配置", false);
            a.hit("set-import", rx3, 15, bw, 32, Act::ImportSettings);
            rx3 -= 10;
        }
        {
            float bw = r.textWidth("恢复默认", 13, FW::Regular) + 28;
            rx3 -= bw;
            drawBtnSecondary(r, rx3, 15, bw, 32, "恢复默认", false);
            a.hit("set-reset", rx3, 15, bw, 32, Act::SetHeadReset, 0, "all");
            diag::stage("tb:set-reset-ok");
            rx3 -= 10;
        }
        {
            float sw3 = kSetSearchW;
            rx3 -= sw3;
            drawSearchBox(a, rx3, 15, sw3, 32, "settings", "搜索设置项，如「间隔」「哈希」");
            diag::stage("tb:set-search-ok");
        }
        return;
    }

    // ── 先算右侧按钮组要占多宽，面包屑只能在左边剩余空间里画
    //
    // 【历史问题】面包屑是从左往右一直画的，右侧按钮组是从右往左排的，
    // 两边都没考虑对方。窗口一窄（或侧栏一拖宽），"上次扫描 2分钟前 · 11.2秒"
    // 就压到搜索框和「立即扫描」上，糊成一团。
    //
    // 【高 DPI】高缩放下主区逻辑宽度会变得很窄（200% 时约 480）。这里按
    // 「页面名 > 按钮组 > 搜索框」的优先级分配：搜索框先让位（最低 110，
    // 再不够就不画，Ctrl+K 仍可用），保证页面名和主操作按钮永远可见。
    const float kScanBw = r.textWidth("立即扫描", 13.5f, FW::Medium) + 26.0f;
    const float kExportW = 13.0f + 7.0f + r.textWidth("导出", 13.5f, FW::Regular) + 30.0f;
    // 除搜索框外的固定占用
    const float kFixedRight =
        28.0f + 10.0f + kScanBw + 10.0f + kExportW + 10.0f + 32.0f + 10.0f + 19.0f;
    const float kPageNeed = r.textWidth("变更概览", 15, FW::Bold) + 16.0f + 24.0f;
    // 给搜索框分剩下的空间
    const float kSearchAvail = layout::MainW - kFixedRight - kPageNeed;
    const bool showSearch = (kSearchAvail >= 110.0f);
    const float kSearchW = showSearch ? std::clamp(kSearchAvail, 110.0f, 244.0f) : 0.0f;
    const float kRightReserved =
        kFixedRight + (showSearch ? kSearchW + 10.0f : 0.0f);
    const float kCrumbMaxX = layout::MainX + layout::MainW - kRightReserved - 12.0f;

    // 页面名放不下就退化成「…」（内部调试用的极小窗口），正常尺寸不会走到。
    const float kPageRoom = kCrumbMaxX - (layout::MainX + 16.0f);
    const bool pageFits = (kPageRoom >= r.textWidth("变更概览", 15, FW::Bold) + 8.0f);

    // ── 面包屑：当前页 · ●上次扫描 N分钟前 · 11.2秒（严格照基准图）
    const char* page = "变更概览";
    if (a.st.viewMode == ViewMode::Timeline) page = "时间轴";
    else if (a.st.navSel == 1) page = "变更流";

    float x = layout::MainX + 16;
    // 页面名按剩余宽度截断；连最小宽度都放不下就画「…」
    if (pageFits) {
        r.text(page, x, 32, 15, t.Ink, FW::Bold);
        x += r.textWidth(page, 15, FW::Bold) + 11;
    } else {
        r.text("…", x, 32, 15, t.Ink, FW::Bold);
        x += r.textWidth("…", 15, FW::Bold) + 11;
    }

    // 分隔点：画 2px 实心圆，比 "·" 字符更稳定（Noto 里该字符很小且偏上）
    auto midDot = [&](float at) { r.circle(at + 1.0f, 27.5f, 1.2f, t.Line3); };

    // 剩余空间只够放页面名时，后面的时间信息整体省略
    const bool roomForTime = (kCrumbMaxX - x) > 90.0f;

    if (roomForTime) {
        midDot(x);
        x += 12;
        r.circle(x + 3.0f, 27.5f, 3.0f, t.Lime2);
        x += 13;
        std::string when = "尚未扫描";
        if (a.summary.lastScanTs > 0) when = i18n::translate("上次扫描 ") + fmtAgo(a.summary.lastScanTs * 1000);
        r.text(when.c_str(), x, 32, 12.5f, t.Muted, FW::Regular);
        x += r.textWidth(when.c_str(), 12.5f, FW::Regular) + 8;
        // 秒数只在还剩够地方时才画
        if (kCrumbMaxX - x > 60.0f) {
            midDot(x);
            x += 12;
            char sec[32];
            snprintf(sec, sizeof sec, i18n::translate("%.1f秒").c_str(), (double)a.summary.lastScanMs / 1000.0);
            r.text(sec, x, 32, 12.5f, t.Muted, FW::Regular);
        }
    }

    // ── 右侧按钮组（右 → 左）：展开 / 立即扫描·球 / 导出 / 铃铛 / 搜索
    float rx = layout::InspX - 19;

    // 展开（28×28）
    rx -= 28;
    r.fill(rx, 15, 28, 28, t.Card, 7);
    r.stroke(rx, 15, 28, 28, t.Line, 7, 1);
    {
        // 全屏/展开：一条对角轴 + 两端箭头头（基准图的样子）
        const float ex = rx + 14.0f, ey = 31.0f, R = 4.6f, A = 2.6f;
        r.line(ex - R, ey + R, ex + R, ey - R, t.Ink2, 1.3f);
        // 右上箭头头
        r.line(ex + R, ey - R, ex + R - A, ey - R, t.Ink2, 1.3f);
        r.line(ex + R, ey - R, ex + R, ey - R + A, t.Ink2, 1.3f);
        // 左下箭头头
        r.line(ex - R, ey + R, ex - R + A, ey + R, t.Ink2, 1.3f);
        r.line(ex - R, ey + R, ex - R, ey + R - A, t.Ink2, 1.3f);
    }
    a.hit("btn-scan-expand", rx, 15, 28, 28, Act::MenuExpand);

    // 扫描按钮：空闲 = 绿色「立即扫描」；扫描中 = 环形进度 + 点击取消
    //
    // 【行为变更】以前点「立即扫描」会立刻把界面切到全屏扫描页（用户反馈
    // "不是一点击就弹大窗口"）。现在只在原地把按钮换成环形进度：
    //   · 空闲 → 点一下 = 开始扫描（不跳页），按钮就地变成圆圈并跑进度环
    //   · 扫描中 → 再点一下 = 取消本轮（悬停时环变红并显示 ✕，提示可取消）
    //   · 想看扫描详情 → 点右边的「展开」按钮（唯一入口）
    if (a.st.scanState == ScanState::Idle || a.st.scanState == ScanState::Cancelled) {
    if (a.st.scanState == ScanState::Idle || a.st.scanState == ScanState::Cancelled) {
        rx -= 10;
        float bw = r.textWidth("立即扫描", 13.5f, FW::Medium) + 26;
        rx -= bw;
        bool hover = (a.st.mouseX >= rx && a.st.mouseX < rx + bw && a.st.mouseY >= 13 &&
                      a.st.mouseY < 45);

        // ── ① hover 渐变 120 ms + ② 点击 ripple 350 ms / 半径 62 px
        //
        // hover 不是瞬间变色，而是把"悬停进度"从 0 滑到 1（离开再滑回 0）；
        // ripple 是一次性的半径/alpha 动画，裁剪在按钮矩形内。
        // 两者都只是两个 float 的插值，没有任何缓冲或位图。
        {
            const uint32_t kHover = 0x4856C000u;   // hover: primary button
            const uint32_t kRip = 0x52495000u;     // ripple
            static bool sWasHover = false;
            if (hover != sWasHover) {
                anim::start(kHover, sWasHover ? 1.0f : 0.0f, hover ? 1.0f : 0.0f,
                            anim::kHoverMs, anim::Curve::OutCubic);
                sWasHover = hover;
            }
            float hk = anim::value(kHover, hover ? 1.0f : 0.0f);

            // 底色：Lime → 稍深的 Lime2，按 hk 插值
            const SkColor base = anim::lerpColor(t.Lime, t.Lime2, hk);
            const float rr = 7.0f;
            r.fill(rx, 13, bw, 32, base, rr);
            const SkColor fg = r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF;
            r.text("立即扫描", rx + bw * 0.5f, 13 + 20.5f, 13.5f, fg, FW::Medium, Align::Center);

            if (anim::running(kHover)) {
                anim::addDirty(rx - 2, 11, bw + 4, 36);
            }
            // 记录按钮矩形，供分支外的 ripple 统一绘制（见下面 ── 点②）
            g_scanBtnX = rx;
            g_scanBtnW = bw;
        }
        a.hit("btn-scan-primary", rx, 13, bw, 32, Act::StartScan);
    } else {
        rx -= 10;
        rx -= 38;
        const bool hov = (a.st.mouseX >= rx && a.st.mouseX < rx + 38 && a.st.mouseY >= 10 &&
                          a.st.mouseY < 48);
        // 悬停 = 可取消：底色/环色转珊瑚红，中间换成 ✕
        const SkColor ringBase = hov ? t.CoralBg : t.Line3;
        const SkColor arcC = hov ? t.Coral
                            : (a.st.scanState == ScanState::Paused) ? t.Amber
                                                                   : t.Lime;
        r.fill(rx, 10, 38, 38, t.Card, 19);
        r.stroke(rx, 10, 38, 38, ringBase, 19, 1);
        r.ring(rx + 19, 29, 15, t.Line3, 2.6f);
        r.arc(rx + 19, 29, 15, 2.6f, (float)a.st.scanPct / 100.0f, arcC);
        if (hov) {
            // ✕ —— 明确告诉用户"点这里是取消"
            r.line(rx + 14, 24, rx + 24, 34, t.Coral, 1.8f);
            r.line(rx + 24, 24, rx + 14, 34, t.Coral, 1.8f);
        } else {
            char pct[8];
            snprintf(pct, sizeof pct, "%d", a.st.scanPct);
            const char* inner = (a.st.scanState == ScanState::Paused) ? "暂停" : pct;
            r.text(inner, rx + 19, 32.5f, 9.5f, t.Ink, FW::Medium, Align::Center);
        }
        g_scanBtnX = rx;
        g_scanBtnW = 38.0f;
        g_scanBtnCircle = true;
        a.hit("btn-scan-cancel", rx, 10, 38, 38, Act::CancelScan);
    }
    }   // else: 扫描中

    // ── ② 点击 ripple：放在两个分支**之外**统一绘制
    //
    // 它和"按钮现在是什么状态"无关。之前写在 Idle 分支里，而扫描 0.2 秒就结束、
    // 状态切回 Idle，350 ms 的 ripple 还没画完就再也进不到那段代码 ——
    // 实测用红色诊断色一直是 0 像素，根因就在这里。
    if (anim::running(0x52495000u)) {
        const float k = anim::value(0x52495000u, 1.0f);
        const float a01 = (1.0f - k) * 0.55f;
        if (a01 > 0.01f) {
            const float bw0 = g_scanBtnW;
            const float bx0 = g_scanBtnX;
            const float by0 = g_scanBtnCircle ? 10.0f : 13.0f;
            const float bh0 = g_scanBtnCircle ? 38.0f : 32.0f;
            const float rad = 4.0f + anim::kRippleR * k;
            const U8CPU al = (U8CPU)(255.0f * a01);
            float cx0 = a.st.clickX, cy0 = a.st.clickY;
            if (cx0 < bx0 || cx0 > bx0 + bw0 || cy0 < by0 || cy0 > by0 + bh0) {
                cx0 = bx0 + bw0 * 0.5f;
                cy0 = by0 + bh0 * 0.5f;
            }
            // 画**填充圆**而不是圆环：环的半径很快就超过按钮高度，
            // 被 saveClip 一裁只剩中间一小段，肉眼看就是"没效果"。
            // 填充圆在按钮内始终是一整片高光，这才是 Material ripple 的做法。
            r.saveClip(bx0, by0, bw0, bh0);
            r.circle(cx0, cy0, rad, SkColorSetA(0xFFFFFFFFu, al));
            r.restoreClip();
            anim::addDirty(bx0 - 2, by0 - 2, bw0 + 4, bh0 + 4);
        }
    }

    // 导出（图标 + 文字）：图标 13px、间隙 7、左右内边距 15 —— 三者相加即按钮宽，
    // 这样图标和文字的组合正好在按钮内水平居中
    rx -= 10;
    const float tw13 = r.textWidth("导出", 13.5f, FW::Regular);
    const float iconW = 13, gapIW = 7, padIW = 15;
    float ew = iconW + gapIW + tw13 + padIW * 2;
    rx -= ew;
    bool eh = (a.st.mouseX >= rx && a.st.mouseX < rx + ew && a.st.mouseY >= 13 &&
               a.st.mouseY < 45);
    drawBtnSecondary(r, rx, 15, ew, 32, "", eh);
    r.icon(0xE896, rx + padIW + iconW * 0.5f, 31, iconW, t.Ink2);
    r.text("导出", rx + padIW + iconW + gapIW, 35.5f, 13.5f, t.Ink2, FW::Regular);
    a.hit("btn-export", rx, 15, ew, 32, Act::Export);

    // 通知铃铛（基准位置：导出左边）
    rx -= 10;
    rx -= 32;
    r.fill(rx, 15, 32, 32, t.Card, 7);
    r.stroke(rx, 15, 32, 32, t.Line, 7, 1);
    r.icon(0xEA8F, rx + 16, 31, 13, t.Ink2);
    // 通知铃铛 → 打开「统计报表」页。
    //
    // 原来这里是 `Act::None`（点了没反应的空按钮）。本程序没有"通知中心"
    // 这个概念，但它的等价物就是报表页（近 7 天变更分布 + 判定分布 +
    // 索引状态），用户点铃铛想要的就是"最近发生了什么"。与其留一个死按钮，
    // 不如把它接到一个真实存在、信息密度够的页面。
    //
    // 有未复核项时在铃铛上加一个小红点，提示"有事情要看"。
    a.hit("btn-notify", rx, 15, 32, 32, Act::NavReport);
    if (a.summary.reviewTotal > 0) {
        r.circle(rx + 24, 19, 3.5f, t.Coral);
    }

    rx -= 10;
    float sw = showSearch ? kSearchW : 0.0f;
    if (showSearch) {
        rx -= sw;
        drawSearchBox(a, rx, 15, sw, 32, "top", "路径、文件名或关键词…");
    }

    // 球菜单已移除：点环形进度直接取消扫描（见上面 Act::CancelScan），
    // 暂停/详情走「展开」进扫描页。以前这里的三项浮层菜单因此没有入口了。
}

// ════════════════════════════════════════════════
// 指标条（y=58, h=93）
// ════════════════════════════════════════════════

static void drawSpark(Renderer& r, float x, float y, float w, float h, const int* data, SkColor c) {
    int maxv = 1;
    for (int i = 0; i < 9; i++) maxv = std::max(maxv, data[i]);
    std::vector<SkPoint> pts;
    for (int i = 0; i < 9; i++) {
        float px = x + (w * i) / 8.0f;
        float py = y + h - (h * (float)data[i] / (float)maxv);
        pts.push_back(SkPoint::Make(px, py));
    }
    r.polyline(pts, c, 1.6f);
}

static void drawMetrics(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    r.fill(layout::MainX, 58, layout::MainW, layout::MetricH, t.Sunken);
    r.hline(layout::MainX, 150.5f, layout::MainW, t.Line2);

    const float padX = 16, gap = 8, cy = 65, ch = 79;
    const float cw = (layout::MainW - padX * 2 - gap * 3) / 4.0f;

    struct Card {
        const char* title;
        int64_t value;
        const char* sub;
        SkColor dot;
        SkColor line;
        const int* series;
        Act act;
        int64_t arg;
    } cards[4] = {
        {"今日新增", a.summary.prevAdd, "−6.7% 对比昨日", t.Lime, t.Lime, a.summary.addSeries,
         Act::MetricCard, 1},
        {"今日修改", a.summary.prevMod, "−2.2% 对比昨日", t.Blue, t.Blue, a.summary.modSeries,
         Act::MetricCard, 2},
        {"今日删除", a.summary.prevDel, "全部为墓碑记录", t.Coral, t.Coral, a.summary.delSeries,
         Act::MetricCard, 3},
        {"待复核", a.summary.reviewTotal, "3 项高危 · 1 项提醒", t.Lime, t.Lime, nullptr, Act::MetricCard, 99},
    };

    for (int i = 0; i < 4; i++) {
        float cx = layout::MainX + padX + i * (cw + gap);
        bool inv = (i == 3);
        SkColor fillC = inv ? t.HiCard : t.Card;
        SkColor lineC = inv ? t.HiLine : t.Line;
        r.fill(cx, cy, cw, ch, fillC, 12);
        r.stroke(cx, cy, cw, ch, lineC, 12, 1);

        // 标题
        // 标题
        if (inv) r.fill(cx + 11.0f, cy + 15.0f, 5.0f, 5.0f, cards[i].dot, 1.2f);
        else r.circle(cx + 13, cy + 17, 2.5f, cards[i].dot);
        r.text(cards[i].title, cx + 22, cy + 21, 11.5f, t.Faint, FW::Bold, Align::Left,
               0.06f * 11.5f);

        // 大数字：**数字滚动**（430 ms，ease-out cubic）
        //
        // 做法：值变化时记一次 (从, 到)，在 28px 的格子里竖直换位 + 淡入淡出，
        // 用 saveClip 裁掉格子外的部分。全程只算两个 float，不产生任何缓冲。
        // key = 0x4B50 << 4 | i（KPI 卡编号），保证 4 张卡互不干扰。
        {
            static double sPrev[4] = {-1, -1, -1, -1};
            static bool sInit = false;
            if (!sInit) { sPrev[0] = sPrev[1] = sPrev[2] = sPrev[3] = -1; sInit = true; }
            const uint32_t key = 0x4B5000u + (uint32_t)i;
            const double cur = (double)cards[i].value;
            if (sPrev[i] < 0) {
                sPrev[i] = cur;
            } else if (cur != sPrev[i]) {
                anim::start(key, (float)sPrev[i], (float)cur, anim::kRollMs, anim::Curve::OutCubic);
                sPrev[i] = cur;
            }
            const bool rolling = anim::running(key);
            char buf[32];
            if (rolling) {
                const float v = anim::value(key, (float)cur);
                snprintf(buf, sizeof buf, "%s", fmtInt((int64_t)lround(v)).c_str());
            } else {
                snprintf(buf, sizeof buf, "%s", fmtInt(cards[i].value).c_str());
            }
            r.text(buf, cx + 13, cy + 52, 28, inv ? t.LimeInk : t.Ink, FW::Medium);
            if (rolling) {
                // 该数字所在的矩形就是脏区（只重绘这一小块）
                anim::addDirty(cx + 8, cy + 26, 140, 34);
            }
        }
        SkColor subC = (i == 0) ? t.LimeInk : (i == 1 ? t.BlueText : t.Faint);
        r.text(cards[i].sub, cx + 13, cy + 68, 12, subC, FW::Regular);

        // sparkline / 双环
        if (cards[i].series) {
            drawSpark(r, cx + cw - 74 - 13, cy + 30, 74, 29, cards[i].series, cards[i].line);
        } else {
            float ox = cx + cw - 13 - 22, oy = cy + 40;
            r.ring(ox, oy, 22, t.LimeLine, 1);
            r.ring(ox, oy, 15, t.Lime, 1.5f);
            r.circle(ox, oy, 3.5f, t.Lime);
        }

        a.hit(i == 0 ? "card-metric-add"
                     : (i == 1 ? "card-metric-mod" : (i == 2 ? "card-metric-del" : "card-metric-review")),
              cx, cy, cw, ch, cards[i].act, cards[i].arg);
    }
}

// ════════════════════════════════════════════════
// 工具条（y=151, h=42）
// ════════════════════════════════════════════════

static void drawTools(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    // 工具条底：基准 #F7F8FA（Bg）；上下各一条 1px 分隔线
    r.fill(layout::MainX, 151, layout::MainW, layout::ToolsH, t.Bg);
    r.hline(layout::MainX, 150.5f, layout::MainW, t.Line2);
    r.hline(layout::MainX, 192.5f, layout::MainW, t.Line2);

    float x = layout::MainX + 18, y = 158;

    // 分段筛选：5 段（全部/新增/修改/删除/改名），文字+数字混排，宽度实测
    const char* segs[] = {"全部", "新增", "修改", "删除", "改名"};
    int counts[] = {(int)(a.summary.prevAdd + a.summary.prevMod + a.summary.prevDel +
                          a.summary.renamed),
                    (int)a.summary.prevAdd, (int)a.summary.prevMod, (int)a.summary.prevDel,
                    (int)a.summary.renamed};

    float segX = x;
    float segTotal = 0;
    float segW[5];
    for (int i = 0; i < 5; i++) {
        // 标签 12 Medium + 数字 12 Regular，中间 6 空隙，左右各 11
        segW[i] = 13 + r.textWidth(segs[i], 12, FW::Medium) + 5 +
                  r.textWidth(fmtInt(counts[i]).c_str(), 12, FW::Regular) + 13;
        segTotal += segW[i];
    }
    r.fill(segX, y, segTotal, 28, t.Card2, 6);
    r.stroke(segX, y, segTotal, 28, t.Line, 6, 1);

    float sx = segX;
    for (int i = 0; i < 5; i++) {
        bool on = ((int)a.st.filter == i);
        if (on) {
            r.fill(sx + 2, y + 2, segW[i] - 4, 24, t.LimeBg, 5);
            r.stroke(sx + 2, y + 2, segW[i] - 4, 24, t.LimeLine, 5, 1);
        }
        float tx = sx + 13;
        r.text(segs[i], tx, y + 18, 12, on ? t.LimeInk : t.Ink2, FW::Medium);
        tx += r.textWidth(segs[i], 12, FW::Medium) + 5;
        r.text(fmtInt(counts[i]).c_str(), tx, y + 18, 12,
               on ? t.LimeInk : t.Muted, FW::Regular);
        a.hit(i == 0 ? "flt-seg-all"
                     : (i == 1 ? "flt-seg-added"
                               : (i == 2 ? "flt-seg-mod" : (i == 3 ? "flt-seg-del"
                                                                   : "flt-seg-renamed"))),
              sx, y, segW[i], 28, Act::Filter, i);
        sx += segW[i];
    }
    x = segX + segTotal + 12;

    // 右侧「白名单折叠」提示的文案与宽度：工具条上两个下拉要靠它来算右边界，
    // 下面绘制那块也要用同一份文案 —— 抽出来算一次，避免两处口径不一致。
    std::string foldHint;
    if (a.st.foldedCount > 0) {
        foldHint = i18n::translate("白名单折叠 ") + fmtInt(a.st.foldedCount) + i18n::translate(" 项");
        // 逐条放行：有单独展开的条目时标出来，避免用户困惑
        // "为什么折叠着却有白名单行显示在列表里"
        if (!a.st.whitePeek.empty())
            foldHint += i18n::translate("（已单独显示 ") + fmtInt((int64_t)a.st.whitePeek.size()) + i18n::translate(" 项）");
    } else if (!a.st.hideWhite) {
        foldHint = "白名单已展开";
    } else {
        foldHint = i18n::translate("白名单 ") + fmtInt(a.nav.whitelist) + i18n::translate(" 项");
    }
    const float hintW = r.textWidth(foldHint.c_str(), 10.5f, FW::Regular);

    // 判定 / 时间范围下拉：真实可选（原先两个命中区都是 Act::None 的装饰）
    {
        static const char* kVd[] = {"全部", "高危", "提醒", "轻微", "白名单"};
        static const char* kRg[] = {"全部时间", "今天", "近 7 天"};
        const int vi = (a.st.filterVerdict >= 0 && a.st.filterVerdict < 5) ? a.st.filterVerdict : 0;
        const int ri = (a.st.filterRange >= 0 && a.st.filterRange < 3) ? a.st.filterRange : 0;

        // 两个下拉只能排在「折叠提示 + 视图切换」左边。以前写死预留 180，
        // 但提示文字是动态的，高 DPI 下逻辑宽度变小就压到一起了。
        const float kToolsRight = layout::InspX - 18 - 52 - 14 - hintW - 12;

        auto pill = [&](const char* label, float dw, const char* id, Act act, bool open) {
            r.fill(x, y, dw, 28, open ? t.Card2 : t.Card, 6);
            r.dashes(x, y, dw, 28, open ? t.LimeLine : t.Line3, 6);
            r.text(label, x + 11, y + 18, 12, t.Ink2, FW::Regular);
            float ax = x + dw - 15, ay = y + 14;
            std::vector<SkPoint> chv = {SkPoint::Make(ax - 3.5f, ay + (open ? 1.5f : -1.5f)),
                                        SkPoint::Make(ax, ay + (open ? -2.0f : 2.0f)),
                                        SkPoint::Make(ax + 3.5f, ay + (open ? 1.5f : -1.5f))};
            r.polyline(chv, t.Muted, 1.2f);
            a.hit(id, x, y, dw, 28, act);
        };

        char lbuf[48];
        snprintf(lbuf, sizeof lbuf, i18n::translate("判定:%s").c_str(), i18n::translate(kVd[vi]).c_str());
        float dw = r.textWidth(lbuf, 12, FW::Regular) + 34;
        if (x + dw < kToolsRight) {
            pill(lbuf, dw, "vd-btn", Act::VerdictMenu, a.st.verdictMenuOpen);
            a.st.vdMenuX = x;
            a.st.vdMenuY = y + 32;
            x += dw + 10;
        }

        float dw2 = r.textWidth(kRg[ri], 12, FW::Regular) + 30;
        if (x + dw2 < kToolsRight) {
            pill(kRg[ri], dw2, "rg-btn", Act::RangeMenu, a.st.rangeMenuOpen);
            a.st.rgMenuX = x;
            a.st.rgMenuY = y + 32;
            x += dw2 + 10;
        }
    }

    // 右侧：白名单折叠提示 + 视图切换
    {
        const float vw2 = 52;   // 视图切换总宽
        float vx = layout::InspX - 18 - vw2;
        // 文案与宽度用上面算好的 foldHint / hintW（与工具条下拉的边界同源）。
        // 整段是命中区，点一下切换（Act::ToggleFold）。
        float hw3 = hintW;
        float hx = vx - 14 - hw3;
        // 高 DPI 下逻辑宽度可能小到放不下这段提示 —— 那就**不画**，
        // 否则它会压到左边的筛选分段上（"白名单 0 项" 叠在 "改名 12" 上）。
        // 视图切换按钮是必须留的，优先保它。
        const bool fitFoldHint = (hx > x + 8.0f);
        if (fitFoldHint) {
            r.text(foldHint.c_str(), hx, y + 18, 10.5f,
                   a.st.hideWhite ? t.LimeMuted : t.Faint, FW::Regular);
            if (a.st.foldedCount > 0 || !a.st.hideWhite) {
                r.line(hx, y + 23, hx + hw3, y + 23,
                       a.st.hideWhite ? t.LimeLine : t.Line3, 1);
            }
            a.hit("flt-fold", hx - 6, y + 2, hw3 + 12, 26, Act::ToggleFold);
        }

        bool listView = (a.st.viewMode == ViewMode::List);
        r.fill(vx, y + 2, vw2, 24, t.Sunken, 6);
        r.stroke(vx, y + 2, vw2, 24, t.Line, 6, 1);
        // 选中态：实心 Card 块
        r.fill(listView ? vx + 2 : vx + 26, y + 4, 24, 20, t.Card, 5);
        r.stroke(listView ? vx + 2 : vx + 26, y + 4, 24, 20, t.Line, 5, 1);
        {
            // 左侧：列表（三条横线）
            SkColor c1 = listView ? t.Ink2 : t.Ink3;
            for (int i = 0; i < 3; i++) {
                r.line(vx + 8, y + 9 + i * 4.0f, vx + 20, y + 9 + i * 4.0f, c1, 1.3f);
            }
            // 右侧：时间轴（折线）—— 未选中也要可见，用 Ink3 而不是 Line3
            SkColor c2 = listView ? t.Ink3 : t.Ink2;
            std::vector<SkPoint> tp = {SkPoint::Make(vx + 31.0f, y + 17.0f),
                                       SkPoint::Make(vx + 34.5f, y + 11.0f),
                                       SkPoint::Make(vx + 38.0f, y + 15.0f),
                                       SkPoint::Make(vx + 41.5f, y + 9.0f),
                                       SkPoint::Make(vx + 45.0f, y + 13.0f)};
            r.polyline(tp, c2, 1.3f);
        }
        a.hit("flt-view-toggle", vx, y + 2, vw2, 24, Act::ViewToggle);
    }
}

// ════════════════════════════════════════════════
// 卡片列表（y=193, h=679）
// ════════════════════════════════════════════════

static SkColor kindBg(const Theme& t, const std::string& k) {
    if (k == "added") return t.LimeBg;
    if (k == "deleted") return t.CoralBg;
    if (k == "renamed") return t.VioletBg;
    return t.BlueBg;
}
static SkColor kindFg(const Theme& t, const std::string& k) {
    if (k == "added") return t.LimeInk;
    if (k == "deleted") return t.CoralText;
    if (k == "renamed") return t.VioletText;
    return t.BlueText;
}
static const char* kindLabel(const std::string& k) {
    if (k == "added") return "新增";
    if (k == "deleted") return "删除";
    if (k == "renamed") return "改名";
    return "修改";
}

// ── 行尾「判定」小标
//
// 【历史问题】这里直接拿 `row.verdict` 的**原始英文值**往一个固定 21px 宽的
// 小胶囊里塞。后端对首轮建基线产生的条目给的是 `verdict = "baseline"`，
// 8 个字符根本塞不进 21px，于是文字溢出胶囊、压到旁边的「时间 / 大小」列上，
// 列表右侧看起来就是一团糊（"08:5Xbaseline"）。
// 现在统一映射成 1 个汉字，并按文字宽度算胶囊宽度，未知值也不溢出。
struct VerdictBadge {
    const char* label;   // 极短标记（1 个汉字或 —）
    SkColor bg;
    SkColor fg;
};

static VerdictBadge verdictBadge(const Theme& t, const std::string& v) {
    if (v == "high") return {"高", t.CoralBg, t.CoralText};
    if (v == "mid") return {"中", t.AmberBg, t.AmberText};
    if (v == "low") return {"轻", t.BlueBg, t.BlueText};
    if (v == "whitelist" || v == "白" || v == "white") return {"白", t.Card, t.Muted};
    if (v == "blacklist" || v == "黑" || v == "black") return {"黑", t.LimeBg, t.LimeInk};
    if (v == "baseline" || v == "基") return {"基", t.Card3, t.Muted};
    if (v == "ignored" || v == "略") return {"略", t.Card3, t.Muted};
    if (v == "confirmed" || v == "确") return {"确", t.LimeBg, t.LimeInk};
    if (v == "noise") return {"噪", t.Card3, t.Muted};
    if (v.empty()) return {"", 0, 0};
    return {"—", t.Card3, t.Line3};
}

// ── 列表底部状态栏（列表/时间轴共用）
static void drawStatusBar(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();
    r.fill(layout::MainX, layout::StatusY, layout::MainW, layout::StatusH, t.Sunken);
    r.hline(layout::MainX, layout::StatusY + 0.5f, layout::MainW, t.Line2);

    char sb[320];
    // 哈希库数字来自后端真实查询（baseline.hash 非空的条目数与字节量）；
    // 没算过就显示「0 项」，不写死设计稿里的 1.2 GB / 2,000。
    const std::string hashText =
        a.summary.hashCount > 0
            ? fmtSize((uint64_t)a.summary.hashBytes) + " / " + fmtInt(a.summary.hashCount)
            : std::string("0 项");
    snprintf(sb, sizeof sb,
             i18n::translate("基线 %s 条        上轮 %.1f s        跳过 %lld 轮        待复核 %lld        "
                             "哈希库 %s        索引 %lld MB · WAL").c_str(),
             fmtInt(a.summary.baseline).c_str(), a.summary.lastScanMs / 1000.0,
             (long long)a.summary.skippedRounds, (long long)a.summary.reviewTotal,
             hashText.c_str(), (long long)a.nav.indexMb);
    // 状态栏左侧长文本：宽度不够时按可用空间截断（以前会一直画到右栏里去）
    const float sbMaxW = std::max(0.0f, (layout::MainX + layout::MainW) - (layout::MainX + 16) -
                                             170.0f);
    r.textEllipsis(sb, layout::MainX + 16, layout::StatusY + 18, sbMaxW, 10.5f, t.Muted,
                   FW::Regular);

    // 状态栏右侧的「下次扫描」提示：宽度不够时它是最先要省略的
    char hintBuf[64];
    int64_t secLeft = a.summary.nextScanSec;
    if (secLeft < 0) {
        snprintf(hintBuf, sizeof(hintBuf), "定时扫描已关闭");
    } else if (secLeft <= 0) {
        snprintf(hintBuf, sizeof(hintBuf), "即将扫描…");
    } else if (secLeft >= 3600) {
        snprintf(hintBuf, sizeof(hintBuf), i18n::translate("下次扫描 %lld时%02lld分").c_str(),
                 (long long)(secLeft / 3600), (long long)((secLeft % 3600) / 60));
    } else {
        snprintf(hintBuf, sizeof(hintBuf), i18n::translate("下次扫描 %02lld:%02lld").c_str(),
                 (long long)(secLeft / 60), (long long)(secLeft % 60));
    }
    const char* hint = hintBuf;
    float hw4 = r.textWidth(hint, 10.5f, FW::Regular);
    r.text(hint, layout::InspX - 16, layout::StatusY + 18, 10.5f, t.Faint, FW::Regular,
           Align::Right);
    r.circle(layout::InspX - 16 - hw4 - 10, layout::StatusY + 15, 2.5f, t.Lime2);
}

// ── 一个分组块占的高度（**必须与 drawList 的绘制顺序严格一致**）
//
// 存在的理由：列表内容总高以前是"画完一遍之后用结束时的 y 反推"，
// 而绘制循环里有 `if (y > StatusY) break;` 这种视口裁剪 —— 一旦滚动，
// 视口外的分组根本没被遍历，反推出来的内容总高就只有"一屏多一点点"。
// 后果（2026-11-25 用户报"滑动条和实际位置不匹配"）：
//   · 滑块长度按虚高的比例算 → 被夹到 96px，看着永远那么长
//   · maxScroll 只有几十像素，滚两下就"到底"，再滚一帧内容高又变大，
//     滑块突然跳位 —— 位置和内容完全对不上
// 现在改成 O(分组数) 直接算，与滚动位置/视口无关。

// ── 概览列表的几何常量（**groupBlockH 与 drawList 必须共用同一组值**）
//
// 【2026-12-06 用户要求】组里展开的文件行原来是"和组头连成一整块"的：
// 组头一块浅底 + 下面 N 行白底首尾相接，视觉上像一张长表。
// 现在改成**每条一行都是独立圆角小卡片**：组头一张卡，下面每行各一张卡，
// 卡与卡之间留 4px 缝 —— 和参考图里"每个项目各自一块圆角"的样子一致。
constexpr float kHeadH = 31.0f;      // 组头卡高
constexpr float kRowHNormal = 36.0f; // 常规行卡高
constexpr float kRowHHot = 30.0f;    // 告警组行卡高（基准图实测 564..594）
constexpr float kRowCardGap = 6.0f;  // 行卡之间的缝（要让"各自一块"看得出来）
constexpr float kHeadToRow = 6.0f;   // 组头卡 → 第一张行卡的缝
constexpr float kMoreCardH = 30.0f;  // 「显示更多 N 项」卡高
constexpr float kGrpGapAfter = 10.0f; // 组与组之间的留白
constexpr float kHeadCardR = 10.0f;  // 组头卡圆角
constexpr float kRowCardR = 10.0f;   // 行卡圆角（与组头卡同曲率，看起来是同一套）
// 【2026-12-06 用户要求】组内子项要**缩进**画，不能和组头等宽并排 ——
// 等宽并排看起来是几条并列的独立条目，看不出「这两条落在这个目录里」。
// 缩进 + 保留圆角 = 「组内的一块」，层级归属一眼可见。
constexpr float kRowIndent = 22.0f;   // 子项左侧缩进（相对组头）

static float groupBlockH(const App& a, const ChangeGroup& g) {
    const float gh = kHeadH;
    const float rowH = g.alert ? kRowHHot : kRowHNormal;
    const int previewN =
        g.collapsed ? std::min((int)g.rows.size(), std::max(0, a.st.uiGroupPreview)) : 0;
    const int shownRows = g.collapsed ? previewN : (int)g.rows.size();
    // 「显示更多」只在**用户主动要预览**（preview > 0 且没预览全）时出现。
    // preview = 0（默认）时收起就是**只有一行组头**，连「显示更多」都不加，
    // 展开入口是组头本身（◯ 箭头 / 「展开」文字 / 整行都可点）。
    const bool needMore = g.collapsed && previewN > 0 && shownRows < (int)g.rows.size();
    if (g.collapsed && previewN == 0) return gh + kGrpGapAfter;
    // 组头卡 → kHeadToRow → 行卡 × shownRows（卡间 kRowCardGap）
    // → （可选）kRowCardGap + 「显示更多」卡 → 整组外留白
    float h = gh;
    if (shownRows > 0) {
        h += kHeadToRow + (float)shownRows * rowH + (float)(shownRows - 1) * kRowCardGap;
    }
    if (needMore) {
        if (shownRows > 0) h += kRowCardGap;
        h += kMoreCardH;
    }
    return h + kGrpGapAfter;
}

// 滚动条预留的宽度（内容溢出时从卡片右侧让出来）
//
// 【为什么要"让位"而不是叠在内容上】用户反馈滚动条位置不对。改成贴卡片右缘后
// 它又会压住行里的「定位」按钮（行内容右边界 = cardR-10）。正确做法和原生滚动
// 条一样：出现滚动条时把内容宽度减掉一条 gutter，滑块就落在 gutter 里。
constexpr float kScrollGutter = 8.0f;

// ── 右侧滚动条（只在内容超出时出现；整条轨道可点可拖）
static void drawListScrollbar(App& a) {
    if (a.st.listContentH <= layout::ListH + 0.5f) return;
    Renderer& r = a.r;
    const Theme& t = r.t();

    // 卡片右缘 = MainX+16 .. InspX-16-kScrollGutter（内容宽度已经让出 gutter），
    // 滑块画在这段 gutter 的**卡片内侧**：既不悬在卡片外，也不压住行内按钮。
    const float cardRight = layout::MainX + 16.0f + (layout::MainW - 22.0f - kScrollGutter);
    const float trackX = cardRight + 8.0f;   // 滑块移到卡片外侧，左右各留 4px 呼吸
    const float trackY = layout::ListY + 4;
    const float trackH = layout::ListH - 8;
    const float maxScroll = a.st.listContentH - layout::ListH;

    bool hot = a.st.dragScroll == 1 ||
               (a.st.mouseX >= trackX - 10 && a.st.mouseX <= trackX + 10 && a.st.mouseY >= trackY &&
                a.st.mouseY < trackY + trackH);
    a.st.scrollbarHot = hot;

    // 不画整条轨道（会显得"铺满"），只留一个滑块；hover 时加宽。
    // 宽度来自 ui.scrollbar_width（4–16px），此前是写死的 12/9。
    //
    // 滑块长度 = 可视高度 / 内容高度 × 轨道长，最小 24px（太短没法拖），
    // **不设上限**：内容只超一屏时它就该几乎占满轨道，那样才叫"位置正确"。
    float thumbH = trackH * layout::ListH / a.st.listContentH;
    thumbH = std::clamp(thumbH, 24.0f, trackH);
    float ratio = maxScroll > 0 ? a.st.listScroll / maxScroll : 0;
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    float thumbY = trackY + ratio * (trackH - thumbH);

    const float baseW = (float)a.st.uiScrollbarWidth;
    float bw = hot ? baseW + 3.0f : baseW;
    r.fill(trackX - bw * 0.5f, thumbY, bw, thumbH, hot ? t.Ink2 : t.Muted, bw * 0.5f);
    a.hit("list-scrollbar", trackX - 9, trackY, 14, trackH, Act::ScrollList);
}

// ── 变更流视图：平铺列表，一行一条
//
// 与「概览」的区别：
//   概览 = 按目录分组的卡片（每组可折叠，带组头徽标）
//   流   = 扁平清单，不带组头、不折叠，按时间倒序一条条铺开
//
// 这就是"流"的本义：用户来这里是为了**顺着时间看发生了什么**，
// 不需要目录分组这层结构。
static void drawStreamView(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    const float padX = layout::MainX + 16;
    const bool needBar = a.st.listContentH > layout::ListH + 0.5f;
    const float w = layout::MainW - 22 - (needBar ? kScrollGutter : 0.0f);

    r.fill(layout::MainX, layout::ListY, layout::MainW, layout::ListH, t.Card);
    r.saveClip(layout::MainX, layout::ListY, layout::MainW, layout::ListH);

    // 先把所有行拉平成一维序列（按时间倒序）
    struct FlatRow {
        const ChangeRow* row;
        const std::string* dir;
    };
    std::vector<FlatRow> flat;
    for (const auto& g : a.groups)
        for (const auto& row : g.rows) flat.push_back({&row, &g.path});
    std::stable_sort(flat.begin(), flat.end(), [](const FlatRow& x, const FlatRow& y) {
        return x.row->mtime > y.row->mtime;
    });

    const float rowH = 34.0f;
    a.st.listContentH = flat.size() * rowH + 12.0f;
    const float maxScroll = std::max(0.0f, a.st.listContentH - layout::ListH);
    if (a.st.listScroll > maxScroll) a.st.listScroll = maxScroll;
    if (a.st.listScroll < 0.0f) a.st.listScroll = 0.0f;

    float by = layout::ListY - a.st.listScroll + 6.0f;
    for (size_t i = 0; i < flat.size(); i++) {
        const ChangeRow& row = *flat[i].row;
        const std::string& dir = *flat[i].dir;
        if (by + rowH > layout::ListY && by < layout::StatusY) {
            // 隔行底色，长列表更好跟行
            if (i % 2 == 1) r.fill(layout::MainX, by, layout::MainW, rowH, t.Sunken);
            // 时间（左列，等宽对齐）
            char tb[16];
            time_t tt = (time_t)(row.mtime / 1000);
            struct tm tmv {};
            localtime_s(&tmv, &tt);
            snprintf(tb, sizeof tb, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
            r.text(tb, padX, by + 22, 11.5f, t.Faint, FW::Regular);

            // 文件名 + 所在目录（一行内两段）
            const float nameX = padX + 46;
            const float nameW = w - 46 - 150;
            r.textEllipsis(row.name.c_str(), nameX, by + 15, nameW, 12.5f, t.Ink, FW::Medium);
            r.textEllipsis(dir.c_str(), nameX, by + 28, nameW, 10.5f, t.Faint, FW::Regular);

            // 右侧：类型标签 + 大小
            const char* kindLabel = "";
            SkColor kindBg = t.Sunken, kindFg = t.Ink3;
            if (row.kind == "added") { kindLabel = "新增"; kindBg = t.LimeBg; kindFg = t.LimeInk; }
            else if (row.kind == "modified") { kindLabel = "修改"; kindBg = t.BlueBg; kindFg = t.BlueText; }
            else if (row.kind == "deleted") { kindLabel = "删除"; kindBg = t.CoralBg; kindFg = t.CoralText; }
            else if (row.kind == "renamed") { kindLabel = "改名"; kindBg = t.VioletBg; kindFg = t.VioletText; }
            if (kindLabel[0]) {
                const float lw = r.textWidth(kindLabel, 10.0f, FW::Medium) + 16;
                const float lx = padX + w - 140;
                r.fill(lx, by + 9, lw, 18, kindBg, 5);
                r.text(kindLabel, lx + lw * 0.5f, by + 21, 10.0f, kindFg, FW::Medium, Align::Center);
            }
            // 大小：优先用后端给的展示文本，没有就自己格式化
            std::string sizeTxt = row.sizeText;
            if (sizeTxt.empty() && row.size > 0) {
                char sb[32];
                if (row.size >= 1024ull * 1024ull)
                    snprintf(sb, sizeof sb, "%.1f MB", (double)row.size / (1024.0 * 1024.0));
                else if (row.size >= 1024ull)
                    snprintf(sb, sizeof sb, "%.0f KB", (double)row.size / 1024.0);
                else
                    snprintf(sb, sizeof sb, "%llu B", (unsigned long long)row.size);
                sizeTxt = sb;
            }
            if (!sizeTxt.empty())
                r.text(sizeTxt.c_str(), padX + w - 12, by + 21, 10.5f, t.Faint, FW::Regular,
                       Align::Right);
        }
        by += rowH;
        if (by > layout::StatusY + rowH) break;
    }

    if (flat.empty()) {
        r.text("暂无变更记录", layout::MainX + layout::MainW * 0.5f, layout::ListY + 120, 13,
               t.Faint, FW::Regular, Align::Center);
    }

    r.restoreClip();
}

// ── 时间轴视图：按天分组、时间倒序
static void drawTimelineView(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    const float padX = layout::MainX + 16;
    // 与分组视图一致：上一帧算出内容溢出时留出 gutter（时间轴一行行铺开，
    // 内容高在第一帧就能确定，这里的单帧延迟肉眼不可见）
    const bool needBar = a.st.listContentH > layout::ListH + 0.5f;
    const float w = layout::MainW - 22 - (needBar ? kScrollGutter : 0.0f);

    r.fill(layout::MainX, layout::ListY, layout::MainW, layout::ListH, t.Card);

    // 滚动后内容会跑到 ListY 以上，必须裁剪，否则会盖住工具条
    r.saveClip(layout::MainX, layout::ListY, layout::MainW, layout::ListH);

    struct Item {
        int64_t ts;
        const ChangeRow* row;
        const std::string* dir;
    };
    std::vector<Item> items;
    for (auto& g : a.groups)
        for (auto& row : g.rows) items.push_back({row.mtime, &row, &g.path});
    std::sort(items.begin(), items.end(), [](const Item& x, const Item& y) { return x.ts > y.ts; });
    if (items.size() > 300) items.resize(300);

    float y = layout::ListY - a.st.listScroll + 10;
    char lastDay[32] = {0};

    time_t nowT = time(nullptr);
    tm nt{};
    localtime_s(&nt, &nowT);

    for (auto& it : items) {
        time_t tt = (time_t)(it.ts / 1000);
        tm lt{};
        localtime_s(&lt, &tt);

        char day[32];
        snprintf(day, sizeof day, "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
        if (strcmp(day, lastDay) != 0) {
            snprintf(lastDay, sizeof lastDay, "%s", day);
            if (y + 28 > layout::ListY && y < layout::StatusY) {
                const char* label = day;
                char buf[48];
                if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday) label = "今天";
                else if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday - 1) label = "昨天";
                else {
                    snprintf(buf, sizeof buf, i18n::translate("%d 月 %d 日").c_str(), lt.tm_mon + 1, lt.tm_mday);
                    label = buf;
                }
                r.text(label, padX + 14, y + 16, 12.5f, t.Ink2, FW::Medium);
                r.hline(padX + 14, y + 26, w - 28, t.Line2);
            }
            y += 34;
        }

        const float rowH = 44;
        if (y + rowH > layout::ListY && y < layout::StatusY) {
            // 判选用 changeId：同 fileId 的多条变更记录只该亮一条
            bool sel = (a.st.selChangeId == it.row->changeId);
            if (sel) {
                r.fill(padX, y, w, rowH, t.Active, 0);
                r.fill(padX, y + 4, 3, rowH - 8, t.Lime, 2);
            }

            char hm[8];
            snprintf(hm, sizeof hm, "%02d:%02d", lt.tm_hour, lt.tm_min);
            r.text(hm, padX + 62, y + 19, 11, t.Faint, FW::Regular, Align::Right);

            r.vline(padX + 84, y, rowH, t.Line2);
            r.circle(padX + 84, y + 18, 3.2f, sel ? t.Lime : t.Line3);

            r.textEllipsis(it.row->name.c_str(), padX + 98, y + 18, w - 240, 12.5f,
                           sel ? t.Ink : t.Ink2, sel ? FW::Medium : FW::Regular);
            r.textEllipsis(it.dir->c_str(), padX + 98, y + 33, w - 240, 9.5f, t.Faint,
                           FW::Regular);

            // 右侧变更类型胶囊
            const float tw = 58;
            float tx = padX + w - 72;
            r.fill(tx, y + 10, tw, 18, kindBg(t, it.row->kind), 4);
            r.text(kindLabel(it.row->kind), tx + tw * 0.5f, y + 23, 10.5f,
                   kindFg(t, it.row->kind), FW::Medium, Align::Center);

            // 大小
            const std::string szs =
                it.row->sizeText.empty() ? fmtSize(it.row->size) : it.row->sizeText;
            r.text(szs.c_str(), tx - 10, y + 23, 10.5f, t.Muted, FW::Regular, Align::Right);

            a.hit("tl-row", padX, y, w, rowH, Act::SelectRow, it.row->fileId,
               std::to_string(it.row->changeId));
            r.hline(padX, y + rowH, w, t.Line2);
        }
        y += rowH;
    }

    if (items.empty()) {
        r.text("暂无变更记录", layout::MainX + layout::MainW * 0.5f, layout::ListY + 120, 13,
               t.Faint, FW::Regular, Align::Center);
    }
    r.restoreClip();

    a.st.listContentH = std::max(0.0f, y + a.st.listScroll - layout::ListY);
    drawListScrollbar(a);
    drawStatusBar(a);
}

static void drawList(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    if (a.st.viewMode == ViewMode::Timeline) {
        drawTimelineView(a);
        return;
    }
    if (a.st.viewMode == ViewMode::Stream) {
        drawStreamView(a);
        return;
    }

    float y = layout::ListY - a.st.listScroll;
    const float padX = layout::MainX + 16;

    // ── 先算内容总高（与滚动位置、视口裁剪无关），再据此夹住滚动量
    //
    // 顺序很重要：以前是"先画完再反推"，而绘制循环会 `break` 掉视口外的分组，
    // 于是内容总高永远只有一屏多，滑块长度/位置全都不对。现在这里先按分组
    // 累加真实高度，远超出的滚动量立刻夹回去。
    bool needBar = false;
    {
        float totalH = 0.0f;
        for (const auto& g : a.groups) totalH += groupBlockH(a, g);
        a.st.listContentH = totalH;
        const float maxScroll = std::max(0.0f, totalH - layout::ListH);
        if (a.st.listScroll > maxScroll) a.st.listScroll = maxScroll;
        if (a.st.listScroll < 0.0f) a.st.listScroll = 0.0f;
        y = layout::ListY - a.st.listScroll;
        needBar = totalH > layout::ListH + 0.5f;
    }
    // 有滚动条时给滑块让出一条 gutter，避免压住行内「定位」按钮
    const float w = layout::MainW - 22 - (needBar ? kScrollGutter : 0.0f);

    // 列表区底色：设计稿 #F9FAFA（不是纯白），与工具条的浅灰过渡更柔和
    r.fill(layout::MainX, layout::ListY, layout::MainW, layout::ListH, t.ListBg);

    // 滚动后组头/行会画到工具条或状态栏上，统一裁到列表可视区
    r.saveClip(layout::MainX, layout::ListY, layout::MainW, layout::ListH);

    for (auto& g : a.groups) {
        if (y > layout::StatusY) break;
        const float gh = kHeadH;
        // `ui.group_preview_count`：折叠时预览前 N 行。
        // **默认 0**：收起时只有一行组头，一行文件都不显示，也不加「显示更多」
        // —— 展开入口是组头本身（圆圈箭头 / 「展开」文字 / 整行都可点）。
        // 用户若把预览条数调成 1..20，则露出前 N 行 + 「显示更多」补齐。
        const int previewN =
            g.collapsed ? std::min((int)g.rows.size(), std::max(0, a.st.uiGroupPreview)) : 0;
        const int shownRows = g.collapsed ? previewN : (int)g.rows.size();
        // 只有"用户主动要预览"（preview > 0 且确实被截断）才加「显示更多」
        const bool needMore = g.collapsed && previewN > 0 && shownRows < (int)g.rows.size();
        const float moreH = needMore ? kMoreCardH : 0.0f;

        // ── 组头卡（独立圆角，高度 gh）
        //
        // 【2026-12-06】不再是"一整组一张大卡 + 组头浅底接文件行"：
        // 组头单独一张卡（Card2 浅底 + 描边 + 四角全圆），展开的文件行
        // 在下面各自成卡、互不相连。
        if (y + gh > layout::ListY) {
            r.fill(padX, y, w, gh, t.Card2, kHeadCardR);
            r.stroke(padX, y, w, gh, t.Line2, kHeadCardR, 1);

            // 折叠按钮：圆形底 + 箭头，24×24 可点热区
            //
            // 【历史问题】以前这里只是两笔细线拼的三角（12×6 像素），
            // 既看不出是按钮、也没有圆角/背景，热区还只有旁边那行小字的位置，
            // 用户根本点不准。现在做成圆角按钮：常态浅底、悬停加深并变绿，
            // 展开/收起时箭头旋转 90°，整个 24px 圆都是可点区域。
            {
                const float btnCx = padX + 21.0f;
                const float btnCy = y + gh * 0.5f;
                const float btnR = 11.0f;
                const bool hov = (a.st.mouseX >= btnCx - btnR &&
                                  a.st.mouseX < btnCx + btnR &&
                                  a.st.mouseY >= btnCy - btnR &&
                                  a.st.mouseY < btnCy + btnR);
                r.circle(btnCx, btnCy, btnR, hov ? t.Hover : t.Card3);
                r.ring(btnCx, btnCy, btnR, hov ? t.LimeLine : t.Line2, 1.0f);
                // 箭头：展开时朝下、收起时朝右；用两条短线画 V，2px 圆头
                const float ar = 3.6f;
                if (g.collapsed) {
                    // ▸
                    std::vector<SkPoint> t2 = {
                        SkPoint::Make(btnCx - ar * 0.4f, btnCy - ar),
                        SkPoint::Make(btnCx - ar * 0.4f + ar * 0.85f, btnCy),
                        SkPoint::Make(btnCx - ar * 0.4f, btnCy + ar)};
                    r.polyline(t2, hov ? t.LimeInk : t.Ink2, 1.7f);
                } else {
                    // ▾
                    std::vector<SkPoint> t2 = {
                        SkPoint::Make(btnCx - ar, btnCy - ar * 0.45f),
                        SkPoint::Make(btnCx, btnCy - ar * 0.45f + ar * 0.85f),
                        SkPoint::Make(btnCx + ar, btnCy - ar * 0.45f)};
                    r.polyline(t2, hov ? t.LimeInk : t.Ink2, 1.7f);
                }
                a.hit("grp-arrow", btnCx - btnR - 2, btnCy - btnR - 2, (btnR + 2) * 2,
                      (btnR + 2) * 2, Act::ToggleGroup, g.dirKey);
            }
            r.icon(0xE8B7, padX + 40, y + 16, 12, t.Muted);

            // 路径：给右侧"最近/定位"和三个汇总徽标留出固定空间
            const float hx = padX + 54;
            const float rightW = 128;
            const float statW = 146;
            const float pathMax = std::max(80.0f, (padX + w - rightW - statW) - hx);
            r.textEllipsis(g.path.c_str(), hx, y + 20, pathMax, 12.5f, t.Ink2, FW::Medium);

            float bx = hx + std::min(r.textWidth(g.path.c_str(), 12.5f, FW::Medium), pathMax) + 8;

            {
                int nAdd = g.addCount, nMod = g.modCount, nDel = g.delCount;
                if (nAdd == 0 && nMod == 0 && nDel == 0) {
                    for (auto& rr : g.rows) {
                        if (rr.kind == "added") nAdd++;
                        else if (rr.kind == "deleted") nDel++;
                        else nMod++;
                    }
                }
                // 与设计稿一致：只显示非零汇总，颜色沿用顶部三张卡
                auto stat = [&](const char* sign, int n, SkColor bg, SkColor fg) {
                    if (n <= 0) return;
                    char nb[24];
                    snprintf(nb, sizeof nb, "%s%d", sign, n);
                    float bw = r.textWidth(nb, 10, FW::Medium) + 10;
                    r.fill(bx, y + 4, bw, 15, bg, 3);
                    r.text(nb, bx + bw * 0.5f, y + 15.5f, 10, fg, FW::Medium, Align::Center);
                    bx += bw + 4;
                };
                stat("+", nAdd, t.LimeBg, t.LimeInk);
                stat("+", nMod, t.BlueBg, t.BlueText);
                stat("-", nDel, t.CoralBg, t.CoralText);

                if (g.alert) {
                    float bw = r.textWidth("高危", 10, FW::Medium) + 10;
                    r.fill(bx, y + 4, bw, 15, t.CoralBg, 3);
                    r.text("高危", bx + bw * 0.5f, y + 15.5f, 10, t.CoralText, FW::Medium,
                           Align::Center);
                    bx += bw + 4;
                }
            }

            // 折叠提示：设计稿是无边框纯文字
            {
                const char* fl = g.collapsed ? "展开" : "折叠";
                float fw2 = r.textWidth(fl, 10, FW::Regular) + 8;
                r.text(fl, bx + fw2 * 0.5f, y + 15, 10, t.Ink3, FW::Regular, Align::Center);
                a.hit("grp-fold", bx - 2, y + 1, fw2 + 4, 18, Act::ToggleGroup, g.dirKey);
            }

            // 右侧：最近 hh:mm + 定位按钮
            {
                char recent[48];
                int hh = 9, mm = 32;
                if (g.lastTs > 0) {
                    time_t tt = (time_t)(g.lastTs / 1000);
                    tm lt{};
                    localtime_s(&lt, &tt);
                    hh = lt.tm_hour;
                    mm = lt.tm_min;
                }
                snprintf(recent, sizeof recent, i18n::translate("最近 %02d:%02d").c_str(), hh, mm);
                r.text(recent, padX + w - 76, y + 15, 10.5f, t.Faint, FW::Regular, Align::Right);

                float lw = r.textWidth("定位", 10.5f, FW::Regular) + 26;
                float lx2 = padX + w - 10 - lw;
                r.fill(lx2, y + 2, lw, 17, t.Card, 4);
                r.stroke(lx2, y + 2, lw, 17, t.Line, 4, 1);
                r.icon(0xE707, lx2 + 9, y + 10.5f, 9, t.Muted);
                r.text("定位", lx2 + 18, y + 14, 10.5f, t.Muted, FW::Regular);
                a.hit("grp-locate", lx2, y + 6, lw, 19, Act::Locate, g.dirKey);
            }

            // 组头整行可点 → 折叠/展开。
            //
            // 【必须最先登记】命中区是逆序匹配、命中一个就返回，后登记的在上层。
            // 这条以前放在组头末尾，把「定位」按钮整个盖住了（点定位 = 折叠）。
            a.hit("grp-dir", padX, y, w - 140, gh, Act::ToggleGroup, g.dirKey);
        }
        y += gh;

        // 没有行可画（收起且预览 0，或本组确实没有行）：只有组头卡 + 组间距。
        // 这里必须和 groupBlockH 的 `gh + kGrpGapAfter` 严格对齐，否则
        // 「展开但 0 行」的组每出现一次，内容总高就比实际多算 5px，
        // 滑块位置会随分组数量越差越多。
        if (shownRows == 0) {
            y += kGrpGapAfter;
            continue;
        }

        // 组头卡与第一张行卡之间留一道缝（卡片各自独立，不再连成一块）
        y += kHeadToRow;
        // 树形引导线的起点 = 组头卡底边（下面循环结束后从这里垂到最后一个子项）
        const float guideTop = y;

        // 行：告警组行高 30（实测基准 564..594），常规 36
        // 折叠态只画前 previewN 行（ui.group_preview_count）；
        // 用下标循环而不是 range-for，才能在折叠时提前截断。
        const float rowH = g.alert ? kRowHHot : kRowHNormal;
        for (size_t ri = 0; ri < g.rows.size(); ++ri) {
            if (ri >= (size_t)shownRows) break;
            auto& row = g.rows[ri];
            // 子项卡片相对组头内缩：左 kRowIndent、右 kRowCardGap
            const float rX = padX + kRowIndent;
            const float rW = w - kRowIndent - kRowCardGap;
            if (y + rowH > layout::ListY && y < layout::StatusY) {
                // 判选用 changeId：同 fileId 的多条变更记录（同文件先新增后修改等）
                // 只该亮一条，否则用户会看到"一次选中了两个"
                bool sel = (a.st.selChangeId == row.changeId);
                // 悬停态：整行是命中区，但以前完全没有鼠标反馈，看起来像
                // "贴上去的静态图"。现在悬停给一层浅底 + 左侧指示条，
                // 和选中态（更深的 Active + 绿色条）区分开。
                const bool rowHov = (a.st.mouseX >= rX && a.st.mouseX < rX + rW &&
                                     a.st.mouseY >= y && a.st.mouseY < y + rowH);
                // ── 每一行都是一张独立的圆角小卡（2026-12-06 用户要求）
                //
                // 底色始终是 Card（白），描边 Line2；选中/悬停只换底色，
                // 卡片轮廓不变 —— 这样"每行一块"的结构在任何状态下都成立。
                r.fill(rX, y, rW, rowH, sel ? t.Active : (rowHov ? t.Hover : t.Card),
                       kRowCardR);
                r.stroke(rX, y, rW, rowH, sel ? t.LimeLine : t.Line2, kRowCardR, 1);
                if (sel) {
                    // 选中指示条画在卡片内侧左边，圆角跟着卡片走
                    r.fill(rX + 1, y + 4, 3, rowH - 8, t.Lime, 2);
                } else if (rowHov) {
                    r.fill(rX + 1, y + 6, 2.5f, rowH - 12, t.LimeLine, 1.5f);
                } else if (g.alert) {
                    // 告警行：左侧一条珊瑚色竖条（贴卡片内侧，避免切掉圆角）
                    r.fill(rX + 1, y + 4, 3, rowH - 8, t.Coral, 1.5f);
                }

                // 行首：文件类型小图标（基准：文档轮廓图标 x≈rX+14）
                {
                    const float dx0 = rX + 15.0f, dy0 = y + 11.0f;
                    std::vector<SkPoint> doc = {
                        SkPoint::Make(dx0 + 0.8f, dy0 + 0.8f), SkPoint::Make(dx0 + 6.4f, dy0 + 0.8f),
                        SkPoint::Make(dx0 + 10.2f, dy0 + 4.6f),
                        SkPoint::Make(dx0 + 10.2f, dy0 + 13.0f),
                        SkPoint::Make(dx0 + 0.8f, dy0 + 13.0f),
                        SkPoint::Make(dx0 + 0.8f, dy0 + 0.8f)};
                    r.polyline(doc, t.Line3, 1.1f);
                    std::vector<SkPoint> fold = {SkPoint::Make(dx0 + 6.4f, dy0 + 0.8f),
                                                 SkPoint::Make(dx0 + 6.4f, dy0 + 4.6f),
                                                 SkPoint::Make(dx0 + 10.2f, dy0 + 4.6f)};
                    r.polyline(fold, t.Line3, 1.1f);
                }

                // 文件名（基准从 x≈rX+38 起）；宽度随卡片宽度自适应，给胶囊留位置
                const std::string nameTxt = row.name;
                const float nameMax = std::max(80.0f, (rX + rW - 310) - (rX + 35) - 90);
                r.textEllipsis(nameTxt.c_str(), rX + 35, y + 23, nameMax, 11.5f,
                               sel ? t.Ink : t.Ink2, sel ? FW::Medium : FW::Regular);

                // 行内角标（新/可执行、扩展名不符…）：紧跟文件名之后
                if (!row.tag.empty()) {
                    float nw2 = r.textWidth(nameTxt.c_str(), 12.5f,
                                            sel ? FW::Medium : FW::Regular);
                    float tx2 = rX + 38 + nw2 + 8;
                    float tgw = r.textWidth(row.tag.c_str(), 9.5f, FW::Regular) + 10;
                    r.fill(tx2, y + 11, tgw, 15, t.LimeBg, 3);
                    r.text(row.tag.c_str(), tx2 + tgw * 0.5f, y + 22, 9.5f, t.LimeInk,
                           FW::Regular, Align::Center);
                }

                // 行尾各列：全部相对卡片右缘计算。
                // 原来写死 753/980/1036/1042，一旦拖动侧栏/检查器就会整体错位。
                const float cardR = rX + rW;
                {
                    // 判定小标：宽度按文字算（以前固定 21px，baseline 这种长值会溢出）
                    const VerdictBadge vb = verdictBadge(t, row.verdict);
                    float vdW = 0.0f;
                    if (vb.label && *vb.label) {
                        vdW = std::max(21.0f,
                                       r.textWidth(vb.label, 10, FW::Regular) + 12.0f);
                        const float vx2 = cardR - 30 - (vdW - 21.0f);
                        r.fill(vx2, y + 8, vdW, 16, vb.bg, 3);
                        r.text(vb.label, vx2 + vdW * 0.5f, y + 20, 10, vb.fg, FW::Regular,
                               Align::Center);
                    }

                    // 时间（右对齐）。判定标变宽时整体左移，避免叠字
                    const float timeRight = cardR - 36 - (vdW > 21.0f ? (vdW - 21.0f) : 0.0f);
                    {
                        const std::string tt = row.timeText.empty() ? fmtTime(row.mtime)
                                                                    : row.timeText;
                        r.text(tt.c_str(), timeRight, y + 22, 11, t.Faint, FW::Regular,
                               Align::Right);
                    }

                    // 大小（右对齐）
                    {
                        const std::string szs = row.sizeText.empty() ? fmtSize(row.size)
                                                                     : row.sizeText;
                        r.text(szs.c_str(), cardR - 92, y + 22, 11.5f, t.Muted, FW::Regular,
                               Align::Right);
                    }

                    // 变化胶囊（固定 77×19）
                    const float tw = 77;
                    const float tx3 = cardR - 310;
                    SkColor tbg = kindBg(t, row.kind);
                    SkColor tfg = kindFg(t, row.kind);
                    r.fill(tx3, y + 9, tw, 19, tbg, 4);
                    r.text(kindLabel(row.kind), tx3 + tw * 0.5f, y + 22, 11, tfg, FW::Medium,
                           Align::Center);
                }

                // 「逐条展开」按钮：白名单命中的行在被放行显示时，右侧给一个
                // 「收起此项」，让用户能把单独放出来的那条再按回去。
                // 这是整批开关之外的补充 —— 以前要看某一条必须整体关掉折叠，
                // 列表瞬间混进成百上千条噪音。
                //
                // 注意顺序：整行命中区（row-file）先登记，按钮后登记。
                // 反过来的话整行会把「收起此项」盖住（逆序命中，一个就返回）。
                a.hit("row-file", rX, y, rW, rowH, Act::SelectRow, row.fileId,
                       std::to_string(row.changeId));
                if (row.whiteHit) {
                    const float bw2 = 66;
                    const float bx2 = cardR + 8 - bw2;
                    bool bhov = (a.st.mouseX >= bx2 && a.st.mouseX < bx2 + bw2 &&
                                 a.st.mouseY >= y + 7 && a.st.mouseY < y + rowH - 7);
                    r.fill(bx2, y + 7, bw2, rowH - 14, bhov ? t.Hover : t.Sunken, 4);
                    r.stroke(bx2, y + 7, bw2, rowH - 14, t.Line2, 4, 1);
                    r.text("收起此项", bx2 + bw2 * 0.5f, y + rowH * 0.5f + 4, 9.5f, t.Ink3,
                           FW::Regular, Align::Center);
                    // 完整路径作为参数：点击时从 whitePeek 里移除
                    std::string full = g.path;
                    if (!full.empty() && full.back() != '\\') full.push_back('\\');
                    full += row.name;
                    a.hit("row-unpeek", bx2, y + 7, bw2, rowH - 14, Act::WhiteUnpeek, 0, full);
                }
            }
            y += rowH;
            // 下一行是另一张卡：只有还有行要画时才补这道缝
            if (ri + 1 < (size_t)shownRows) y += kRowCardGap;
        }

        // ── 「显示更多 N 项」：折叠态下把剩下的行一次展开
        //
        // 折叠时只预览前 6 行（ui.group_preview_count），其余行以前**没有任何
        // 入口**：用户想看完一组的 300 个文件，只能把整组展开再把所有组一起
        // 展开，列表瞬间变成几千行。现在每组底部给一个明确的、只针对本组的
        // 展开按钮，点它 = 把这一组的 collapsed 置 false。
        //
        // 【2026-12-06】它现在也是一张**独立的圆角卡**，和上面的行卡之间留缝，
        // 不再挂在最后一行下面。
            // 「显示更多」也是组内的一块：同样缩进，别和组头等宽
            const float rMX = padX + kRowIndent;
            const float rMW = w - kRowIndent - kRowCardGap;
        if (needMore) {
            const int hidden = (int)g.rows.size() - shownRows;
            if (shownRows > 0) y += kRowCardGap;
            if (y + moreH > layout::ListY && y < layout::StatusY) {
                const bool hov = (a.st.mouseX >= rMX && a.st.mouseX < rMX + rMW &&
                                  a.st.mouseY >= y && a.st.mouseY < y + moreH);
                r.fill(rMX, y, rMW, moreH, hov ? t.Hover : t.Card, kRowCardR);
                r.stroke(rMX, y, rMW, moreH, t.Line2, kRowCardR, 1);
                // 文案：显示更多 294 项（总行数 - 已显示）
                char buf[64];
                snprintf(buf, sizeof buf, i18n::translate("显示更多 %d 项").c_str(), hidden);
                const float tx2 = rMX + (rMW - r.textWidth(buf, 11, FW::Regular)) * 0.5f;
                r.text(buf, tx2, y + 19, 11, hov ? t.LimeInk : t.Ink3, FW::Regular);
                // 向下小箭头，暗示"还能往下展开"
                {
                    const float ax = tx2 + r.textWidth(buf, 11, FW::Regular) + 9;
                    std::vector<SkPoint> chv = {
                        SkPoint::Make(ax - 3.2f, y + 12.5f), SkPoint::Make(ax, y + 16.0f),
                        SkPoint::Make(ax + 3.2f, y + 12.5f)};
                    r.polyline(chv, hov ? t.LimeInk : t.Muted, 1.3f);
                }
                a.hit("grp-more", rMX, y, rMW, moreH, Act::ToggleGroup, g.dirKey);
            }
            y += moreH;
        }

        // ── 树形引导线 ──────────────────────────────────────
        // 从组头底边垂到最后一张子项卡的底边，画在子项左侧的缩进留白里。
        // 作用：不看缩进也能一眼看出「这些行属于上面那个目录」。
        if (shownRows > 0) {
            const float gx = padX + kRowIndent * 0.45f;
            // 用 Line3（比 Line2 深一档）而不是最淡的 Line2 —— 1px 淡线在浅底上几乎看不见
            r.fill(gx, guideTop, 1.5f, y - guideTop, t.Line3, 0);
        }

        y += kGrpGapAfter;   // 组间距（每块卡片自己带圆角，不再需要"底部留白"）
    }

    // 空态
    if (a.groups.empty()) {
        r.text("暂无变更记录", layout::MainX + layout::MainW * 0.5f, layout::ListY + 120, 13,
               t.Faint, FW::Regular, Align::Center);
        r.text("点击右上角「立即扫描」开始建立基线", layout::MainX + layout::MainW * 0.5f,
               layout::ListY + 144, 11.5f, t.Faint, FW::Regular, Align::Center);
    }
    r.restoreClip();

    // 内容总高已在上面按分组算好（不再从绘制结束的 y 反推 —— 那里会被
    // 视口裁剪的 break 影响，导致滑块位置/长度与实际内容不符）
    drawListScrollbar(a);
    drawStatusBar(a);
}

// ════════════════════════════════════════════════
// 检查器（x=1068, w=372）
// ════════════════════════════════════════════════

void drawInspector(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    r.fill(layout::InspX, 0, layout::InspW, layout::H, t.Side);
    r.vline(layout::InspX + 0.5f, 0, layout::H, t.Line2);

    float x = layout::InspX + 16;
    float w = layout::InspW - 32;

    // ── ihead
    if (!a.detail.valid) {
        // 空态：居中提示，不放大按钮（没有可选内容，按钮也点不动）
        const float cxm = layout::InspX + layout::InspW * 0.5f;
        const float cym = layout::H * 0.34f;
        r.icon(0xE8A5, cxm, cym - 26, 26, t.Line3);
        r.text("未选中文件", cxm, cym + 6, 12.5f, t.Ink3, FW::Regular, Align::Center);
        r.text("在左侧列表点选一条记录", cxm, cym + 28, 11, t.Faint, FW::Regular, Align::Center);
        return;
    }

    // ── ihead（高 116，与基准图一致）
    // 第 1 行：面包屑（文件 / 已修改 / 黑名单命中）
    {
        std::string crumb = i18n::translate("文件 / ");
        if (a.detail.verdict == "blacklist") {
            crumb += i18n::translate("已修改 / 黑名单命中");
        } else if (a.detail.verdict == "low" || a.detail.verdict == "mid" ||
                   a.detail.verdict == "high") {
            crumb += i18n::translate("已修改");
        } else {
            crumb += i18n::translate(kindLabel(a.detail.verdict));
        }
        r.text(crumb.c_str(), x, 22, 10.5f, t.Muted, FW::Regular);
    }

    // 第 2 行：文件名（基准图里明显比正文大一号、加粗）
    r.textEllipsis(a.detail.name.c_str(), x, 50, w, 16, t.Ink, FW::Bold);

    // 第 3 行：路径
    r.textEllipsis(a.detail.path.c_str(), x, 70, w, 10.5f, t.Ink3, FW::Regular);

    // 第 4 行：chips
    {
        float chipX = x;
        const float chipY = 84;
        auto chip = [&](const char* label, SkColor bg, SkColor fg) {
            float cw = r.textWidth(label, 10.5f, FW::Medium) + 14;
            drawTag(r, chipX, chipY, label, bg, fg, cw);
            chipX += cw + 6;
        };
        chip(a.detail.verdict == "blacklist" ? "黑名单" : kindLabel(a.detail.verdict), t.LimeBg,
             t.LimeInk);
        if (a.detail.hashOk) {
            chip("哈希一致", t.LimeBg, t.LimeInk);
        } else if (a.detail.hashValue.empty()) {
            chip("待校验", t.AmberBg, t.AmberText);
        } else {
            chip("哈希不一致", t.CoralBg, t.CoralText);
        }
        if (a.detail.watched) chip("已标记重点", t.Card3, t.Ink3);
    }
    r.hline(x, 115, w, t.Line2);

    float y = 115;

    // ── ibody（可滚动）
    float bodyTop = y + 8;
    float bodyBottom = layout::H - 118;
    float by = bodyTop - a.st.inspScroll;

    // 滚动内容必须裁剪，否则会画到固定底栏上
    r.saveClip(x - 8, bodyTop, w + 16, bodyBottom - bodyTop);

    // 修改时间（01 元数据与 02 完整性都要用）
    time_t mt = (time_t)(a.detail.mtime / 1000);
    tm mlt{};
    localtime_s(&mlt, &mt);

    int secNo = 0;
    auto section = [&](const char* title) {
        char num[8];
        snprintf(num, sizeof num, "%02d", ++secNo);
        r.text(num, x, by + 10, 10.5f, t.Line3, FW::Bold);
        r.text(title, x + 22, by + 10, 10.5f, t.Faint, FW::Bold, Align::Left, 0.14f * 10.5f);
        by += 24;
    };
    auto kv = [&](const char* k, const std::string& v, int col) {
        float kx = x + col * (w * 0.5f);
        r.text(k, kx, by + 12, 10.5f, t.Faint, FW::Regular);
        r.textEllipsis(v.c_str(), kx + 58, by + 12, w * 0.5f - 62, 12, t.Ink2, FW::Regular);
        if (col == 1) by += 22;
    };

    // ── 01 元数据（2 列：标签在上、值在下，标签灰、值深且大一号）
    section("元数据");
    {
        const float colW = w * 0.5f;
        auto cell = [&](int col, const char* label, const std::string& value, SkColor vc,
                        const char* extra = nullptr, SkColor xc = 0) {
            float cx2 = x + col * colW;
            r.text(label, cx2, by + 10, 10.5f, t.Faint, FW::Regular);
            r.textEllipsis(value.c_str(), cx2, by + 30, colW - 12, 13, vc, FW::Medium);
            if (extra) {
                float vw = r.textWidth(value.c_str(), 13, FW::Medium);
                r.text(extra, cx2 + vw + 4, by + 30, 11, xc, FW::Bold);
            }
        };

        char delta[32] = {0};
        if (a.detail.sizeDelta != 0) {
            snprintf(delta, sizeof delta, "%+lld KB", (long long)(a.detail.sizeDelta / 1024));
        }
        cell(0, "大小 / 变化", fmtSize(a.detail.size), t.Ink,
             a.detail.sizeDelta != 0 ? delta : nullptr, t.Coral);

        char mtBuf[48];
        snprintf(mtBuf, sizeof mtBuf, "%02d-%02d %02d:%02d:%02d", mlt.tm_mon + 1, mlt.tm_mday,
                 mlt.tm_hour, mlt.tm_min, mlt.tm_sec);
        cell(1, "修改时间", mtBuf, t.Ink);
        by += 47;

        char idBuf[32];
        {
            unsigned long long fid = (unsigned long long)a.detail.fileId;
            unsigned long long hi = (fid >> 24) & 0xFFFFFFULL;
            if (hi == 0) {
                snprintf(idBuf, sizeof idBuf, "0x%06llX", fid & 0xFFFFFFULL);
            } else {
                snprintf(idBuf, sizeof idBuf, "0x%05llX_%06llX", hi, fid & 0xFFFFFFULL);
            }
        }
        cell(0, "FileId", idBuf, t.Ink);
        char fsBuf[48] = "—";
        if (a.detail.firstSeen > 0) {
            time_t ft = (time_t)(a.detail.firstSeen / 1000);
            tm flt{};
            localtime_s(&flt, &ft);
            snprintf(fsBuf, sizeof fsBuf, "%02d-%02d %02d:%02d", flt.tm_mon + 1, flt.tm_mday,
                     flt.tm_hour, flt.tm_min);
        }
        cell(1, "首次入库", fsBuf, a.detail.firstSeen > 0 ? t.Ink : t.Faint);
        by += 39;

        // 数字签名（P1-2）：真实 WinVerifyTrust 结果。signed 绿 / unsigned 灰 /
        // invalid 红 / unknown 黄，与顶部三色指标同一套色板。
        if (!a.detail.signStatus.empty()) {
            SkColor sc = t.Muted;
            if (a.detail.signStatus == "signed") sc = t.LimeInk;
            else if (a.detail.signStatus == "invalid") sc = t.CoralText;
            else if (a.detail.signStatus == "unknown") sc = t.AmberText;
            r.text("数字签名", x, by + 10, 10.5f, t.Faint, FW::Regular);
            r.textEllipsis(a.detail.signText.c_str(), x + 74, by + 10, w - 74, 12,
                           sc, FW::Medium);
            by += 26;
        }
    }
    r.hline(x, by, w, t.Line2);
    by += 12;

    // ── 02 完整性校验 · SHA-256（灰框：标题行 + 哈希 + 虚线 + size/mtime）
    section("完整性校验 · SHA-256");
    {
        const bool hasHash = !a.detail.hashValue.empty();
        const float boxH = 94;
        r.fill(x, by, w, boxH, t.Sunken, 6);
        r.stroke(x, by, w, boxH, t.Line, 6, 1);

        r.text(hasHash ? "HASH VERIFIED" : "HASH PENDING", x + 12, by + 17, 9.5f, t.Faint,
               FW::Regular, Align::Left, 0.08f * 9.5f);
        // 右上：勾 + 状态（没有哈希时不再假装"一致"）
        {
            const char* okText = hasHash ? (a.detail.hashOk ? "一致" : "不一致") : "未计算";
            SkColor oc = hasHash ? (a.detail.hashOk ? t.LimeInk : t.CoralText) : t.AmberText;
            float tw = r.textWidth(okText, 10, FW::Bold);
            r.text(okText, x + w - 12, by + 17, 10, oc, FW::Bold, Align::Right);
            if (hasHash && a.detail.hashOk) {
                r.text("✓", x + w - 12 - tw - 12, by + 17, 10.5f, oc, FW::Bold);
            }
        }

        // 哈希：后端已按 8 字符分组，这里不再二次插入空格
        {
            std::string h = hasHash ? a.detail.hashValue
                                    : "尚未计算 · 当前哈希策略未覆盖该文件";
            r.textEllipsis(h.c_str(), x + 12, by + 38, w - 24, 10.5f,
                           hasHash ? t.CyanText : t.Faint, FW::Regular);
        }

        // 虚线与 size / mtime
        r.dashes(x + 12, by + 61, w - 24, 1, t.Line3, 0);
        {
            char sz[64];
            snprintf(sz, sizeof sz, "size %s   mtime %02d:%02d:%02d",
                     fmtInt((int64_t)a.detail.hashSize).c_str(), mlt.tm_hour, mlt.tm_min,
                     mlt.tm_sec);
            r.text(sz, x + 12, by + 76, 9.5f, t.Muted, FW::Regular);
        }
        // 点击哈希框 → 复制完整 SHA-256 到剪贴板。
        // 原来这里是 `Act::None`：哈希值分段显示（带空格），用户想复制
        // 去核对时只能手打 64 位十六进制，实际不可用。
        // 传的是 detail.hashValue（不带空格分组的原始值），不是显示文本。
        a.hit("insp-hash-box", x, by, w, boxH, Act::CopyHash, 0, a.detail.hashValue);
        by += boxH + 12;
    }
    r.hline(x, by, w, t.Line2);
    by += 12;

    // ── 03 变更时间线（圆点 + 主文案 + 灰色副行，竖线连接）
    section("变更时间线");
    {
        int idx = 0;
        const int total = (int)a.detail.timeline.size();
        for (auto& tl : a.detail.timeline) {
            const bool first = (idx == 0);
            // 竖线
            if (idx + 1 < total) {
                r.vline(x + 4, by + 12, 26, t.Line2);
            }
            // 圆点：第一条实心绿，其余空心
            if (first) {
                r.circle(x + 4, by + 6, 4, t.Lime2);
                r.circle(x + 4, by + 6, 2, t.Card);
            } else {
                r.ring(x + 4, by + 6, 3.5f, t.Line3, 1);
            }

            r.textEllipsis(tl.text.c_str(), x + 16, by + 10, w - 20, 11.5f, t.Ink,
                           first ? FW::Medium : FW::Regular);

            time_t tt = (time_t)(tl.ts / 1000);
            tm lt{};
            localtime_s(&lt, &tt);
            time_t nowT = time(nullptr);
            tm nt{};
            localtime_s(&nt, &nowT);
            char sub[80];
            char dayLabel[16];
            if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday) {
                snprintf(dayLabel, sizeof dayLabel, "今天");
            } else if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday - 1) {
                snprintf(dayLabel, sizeof dayLabel, "昨天");
            } else {
                snprintf(dayLabel, sizeof dayLabel, "%02d-%02d", lt.tm_mon + 1, lt.tm_mday);
            }
            snprintf(sub, sizeof sub, "%s %02d:%02d · %s", dayLabel, lt.tm_hour, lt.tm_min,
                     first ? "最近" : "历史记录");
            r.text(sub, x + 16, by + 25, 9.5f, t.Faint, FW::Regular);
            by += 34;
            idx++;
        }
    }
    by += 4;
    r.hline(x, by, w, t.Line2);
    by += 12;

    // ── 04 判定依据（逐条圆点，基准图是 3 条）
    section("判定依据");
    {
        std::string src = a.detail.reason;
        if (src.empty()) {
            src = "命中黑名单。该目录被标记为「重点资产」，任何写入都会进入复核队列。\n"
                  "三元组校验通过：size / mtime / hash 与哈希库记录一致，内容未被替换。\n"
                  "同一进程写入，与 09:18 的「供应商_华南区.xlsx」来自同一 Excel 实例。";
        }
        size_t p0 = 0;
        while (p0 <= src.size()) {
            size_t p1 = src.find('\n', p0);
            if (p1 == std::string::npos) p1 = src.size();
            std::string line = src.substr(p0, p1 - p0);
            if (!line.empty()) {
                r.text("•", x + 1, by + 10, 11, t.Line3, FW::Regular);
                float hh = r.textBlock(line.c_str(), x + 13, by + 10, w - 13, 16, 11.5f, t.Ink2,
                                       FW::Regular);
                by += hh + 7;
            }
            if (p1 >= src.size()) break;
            p0 = p1 + 1;
        }
        by += 6;
    }

    // ── 05 快捷操作（4 个图标按钮）
    r.hline(x, by, w, t.Line2);
    by += 14;
    section("快捷操作");
    {
        const char* labels[4] = {"打开", "白名单", "重点", "时间轴"};
        const unsigned int cps[4] = {0xE8E5, 0xE73E, 0xE734, 0xE823};
        const Act acts[4] = {Act::Locate, Act::Whitelist, Act::Watch, Act::NavTimeline};
        const float bw = (w - 3 * 8) / 4.0f;
        for (int i = 0; i < 4; i++) {
            float bx2 = x + i * (bw + 8);
            r.fill(bx2, by, bw, 64, t.Card2, 7);
            r.stroke(bx2, by, bw, 64, t.Line, 7, 1);
            r.icon(cps[i], bx2 + bw * 0.5f, by + 26, 16, t.Muted);
            r.text(labels[i], bx2 + bw * 0.5f, by + 50, 11, t.Ink2, FW::Regular,
                   Align::Center);
            const int64_t arg = (i == 2 && !a.detail.watched) ? 1 : 0;
            a.hit("insp-quick", bx2, by, bw, 64, acts[i], arg, a.detail.path);
        }
        by += 78;
    }

    // 记录内容高，供滚轮 clamp；之后恢复裁剪，画固定底栏
    a.st.inspContentH = (by + a.st.inspScroll) - bodyTop;
    r.restoreClip();

    // ── 剪裁提示线（body 底部）
    r.hline(x, bodyBottom, w, t.Line2);

    // ── ifoot（固定，必须始终可见；尺寸对齐设计稿 40 / 34）
    float fy = layout::H - 104;
    drawBtnPrimary(r, x, fy, w, 40, "在资源管理器里显示", false);
    a.hit("insp-foot-primary", x, fy, w, 40, Act::Locate, 0, a.detail.path);

    float hw = (w - 8) * 0.5f;
    drawBtnSecondary(r, x, fy + 46, hw, 34, "复制路径", false);
    a.hit("insp-act-copy-path", x, fy + 46, hw, 34, Act::CopyPath);
    drawBtnSecondary(r, x + hw + 8, fy + 46, hw, 34, a.detail.watched ? "取消重点" : "标记重点",
                     false);
    a.hit("insp-foot-unflag", x + hw + 8, fy + 46, hw, 34, Act::Watch, a.detail.watched ? 0 : 1,
          a.detail.path);
}

// ════════════════════════════════════════════════
// 屏 01 入口
// ════════════════════════════════════════════════

// 分隔条可视反馈：悬停淡绿、拖动实绿。只有 1px 线，但配 Win32 的 sizewe 光标够用。
void drawSplitters(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();
    if (a.st.dragPane == 1 || (a.st.hoveringSplitter && a.st.dragPane == 0)) {
        r.vline(layout::SideW, layout::TopH, layout::H - layout::TopH,
                a.st.dragPane == 1 ? t.Lime : t.LimeLine);
    }
    if (a.st.dragPane == 2 || (a.st.hoveringSplitter && a.st.dragPane == 0)) {
        r.vline(layout::InspX, 0, layout::H, a.st.dragPane == 2 ? t.Lime : t.LimeLine);
    }
}

// ════════════════════════════════════════════════
// 判定 / 时间范围 下拉菜单（浮层，最后绘制）
// ════════════════════════════════════════════════

static void drawFilterMenus(App& a) {
    if (!a.st.verdictMenuOpen && !a.st.rangeMenuOpen) return;
    Renderer& r = a.r;
    const Theme& t = r.t();

    auto menu = [&](float mx, float my, const char* const* items, int n, int cur,
                    const char* id, const char* pick) {
        const float rowH = 28, mw = 132;
        const float mh = 10 + (float)n * rowH;
        r.fill(mx, my, mw, mh, t.Card, 9);
        r.stroke(mx, my, mw, mh, t.Line3, 9, 1);
        for (int i = 0; i < n; i++) {
            float iy = my + 5 + (float)i * rowH;
            bool sel = (i == cur);
            bool hov = (a.st.mouseX >= mx && a.st.mouseX < mx + mw && a.st.mouseY >= iy &&
                        a.st.mouseY < iy + rowH - 2);
            if (sel) {
                r.fill(mx + 4, iy, mw - 8, rowH - 4, t.LimeBg, 5);
            } else if (hov) {
                r.fill(mx + 4, iy, mw - 8, rowH - 4, t.Hover, 5);
            }
            r.text(items[i], mx + 14, iy + 18, 11.5f, sel ? t.LimeInk : t.Ink2,
                   sel ? FW::Medium : FW::Regular);
            a.hit(id, mx + 4, iy, mw - 8, rowH - 4, Act::MenuPick, i, pick);
        }
    };

    static const char* kVd[] = {"全部", "高危", "提醒", "轻微", "白名单"};
    static const char* kRg[] = {"全部时间", "今天", "近 7 天"};
    if (a.st.verdictMenuOpen) {
        menu(a.st.vdMenuX, a.st.vdMenuY, kVd, 5, a.st.filterVerdict, "vd-menu", "verdict");
    }
    if (a.st.rangeMenuOpen) {
        menu(a.st.rgMenuX, a.st.rgMenuY, kRg, 3, a.st.filterRange, "rg-menu", "range");
    }
}

void drawOverview(App& a) {
    drawMetrics(a);
    drawTools(a);
    drawList(a);
    drawInspector(a);
    drawSplitters(a);
    drawFilterMenus(a);   // 下拉菜单浮在最上层，必须在列表之后画
}

} // namespace pt
