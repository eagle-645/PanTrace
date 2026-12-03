// 屏 04 首次扫描（全屏，无侧栏）
#include "app.h"
#include "i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace pt {

void drawScan(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    // ── 背景
    if (t.dark) {
        // 径向光晕用同心圆近似（避免 gradient shader 依赖）
        r.fill(0, 0, layout::W, layout::H, t.Bg);
        for (int i = 6; i >= 1; i--) {
            float rad = 220.0f * (float)i;
            r.circle(layout::W * 0.5f, 380, rad, 0x06B6F59A);
        }
        r.fill(0, 0, layout::W, layout::H, t.Bg);
        for (int i = 6; i >= 1; i--) {
            float rad = 200.0f * (float)i;
            r.circle(layout::W * 0.5f, 380, rad, 0x08B6F59A);
        }
    } else {
        // 基准是自上而下渐变：y=60 处 #FFFFFF → y=880 处 #F0F2F5。
        // 用 64 条水平细带近似（Skia 的 shader 在这套精简构建里没打开）。
        const int kBand = 64;
        for (int i = 0; i < kBand; i++) {
            float tpos = (float)i / (float)(kBand - 1);
            // 255,255,255 → 240,242,245
            int rr = (int)lroundf(255.0f - 15.0f * tpos);
            int gg = (int)lroundf(255.0f - 13.0f * tpos);
            int bb = (int)lroundf(255.0f - 10.0f * tpos);
            SkColor c = (SkColor)(0xFF000000u | ((uint32_t)rr << 16) | ((uint32_t)gg << 8) |
                                  (uint32_t)bb);
            float y0 = layout::H * (float)i / (float)kBand;
            float h0 = layout::H / (float)kBand + 1.0f;
            r.fill(0, y0, layout::W, h0, c);
        }
    }

    // ── 顶栏（h=52）
    r.hline(0, 51.5f, layout::W, t.Line2);
    {
        float x = 22;
        r.fill(x, 14, 24, 24, t.Card3, 7);
        r.line(x + 7, 32, x + 17, 18, t.Lime, 1.8f);
        r.text("盘迹 PanTrace", x + 34, 30, 12.5f, t.Ink, FW::Medium);
        r.text("SCANNING C://", x + 34 + r.textWidth("盘迹 PanTrace", 12.5f, FW::Medium) + 10, 30,
               10, t.Faint, FW::Regular);

        // 右侧步骤
        float rx = layout::W - 22;
        char step[32];
        snprintf(step, sizeof step, i18n::translate("第 %d / %d 步").c_str(), a.summary.stepNow, a.summary.stepTotal);
        rx -= r.textWidth(step, 10, FW::Regular);
        r.text(step, rx, 32, 10, t.Muted, FW::Regular);
        rx -= 12 + 52;
        r.fill(rx, 25, 52, 2, t.Card3, 1);
        // 顶栏细进度条跟随真实百分比（之前固定画 26/52，等于 50% 不动）
        {
            float w = 52.0f * (float)a.summary.pct / 100.0f;
            if (w > 0.5f) r.fill(rx, 25, w, 2, t.Lime2, 1);
        }

        // 收起
        rx -= 12 + 64;
        drawBtnSecondary(r, rx, 13, 64, 26, "收起", false);
        a.hit("scan-collapse", rx, 13, 64, 26, Act::CollapseScan);
    }

    // ── 主区：整体按窗口高度自适应
    //
    // 以前这一屏全是写死的 900 高坐标（环心 390、标题 702、统计 808…），
    // 窗口拉高只是上下多出留白、拉矮就把底部步骤条裁掉。现在底部区块
    // 锚定窗口下沿，环与标题占中间剩余空间，圆环半径随可用高度收缩。
    const float colC = layout::W * 0.5f;   // 标题/说明/路径/统计/步骤条的共同中心线

    // 底部区块（从下往上排）
    const float stepsY = layout::H - 28;
    const float statsY = layout::H - 92;
    const float hashY = layout::H - 108;
    const float pathY = layout::H - 130;
    const float desc2Y = layout::H - 154;
    const float desc1Y = layout::H - 174;
    const float titleY = layout::H - 198;

    // 圆环：取中间可用高度，半径据此收缩（下限 120 保证百分比数字还放得下）
    const float ringTop = 78;                         // 顶栏下方
    const float ringBottom = titleY - 34;             // 标题上方
    const float availH = std::max(200.0f, ringBottom - ringTop);
    const float ringR = std::clamp(availH * 0.5f - 8.0f, 110.0f, 218.0f);
    const float ringW = std::max(10.0f, ringR * 0.078f);
    const float cx = colC;
    const float cy = ringTop + availH * 0.5f;
    // 大号数字按圆环同比例缩（原来固定 92，窗口小的时候会顶出圆环）
    const float numSize = std::max(40.0f, ringR * 0.42f);

    r.ring(cx, cy, ringR, t.Card3, ringW);
    {
        // 只画真实进度。pct=0 时 arc() 直接返回，环是空的 —— 这是正确的
        // 「刚开始，还没走」的表示。之前这里塞了 `if (pct<=0) pct=0.63f`，
        // 于是无论真实进度多少，圆环永远停在 63% 不动。
        float pct = (float)a.summary.pct / 100.0f;
        if (pct > 0.0f) {
            r.arc(cx, cy, ringR, ringW, pct, t.dark ? t.Lime : t.Lime2, true);
        }
    }

    // 环内：大号百分比 + SCANNING 小标
    {
        const bool done = (a.summary.pct >= 100);
        char num[8];
        int shown = a.summary.pct;
        snprintf(num, sizeof num, "%d", shown);
        float nw = r.textWidth(num, numSize, FW::Medium);
        float pctW = numSize * 0.33f;
        float total = nw + pctW;
        float nx = cx - total * 0.5f;
        // 基线上移：数字垂直居中于环心
        r.text(num, nx, cy + numSize * 0.28f, numSize, t.Ink, FW::Medium);
        r.text("%", nx + nw + 4, cy + numSize * 0.28f, numSize * 0.28f, t.LimeInk, FW::Medium);
        r.text(done ? "C O M P L E T E" : "S C A N N I N G", cx, cy + numSize * 0.68f,
               9.5f, t.Faint, FW::Regular, Align::Center, 0.3f * 9.5f);
    }

    // 标题 / 说明（居中）
    {
        const bool done = (a.summary.pct >= 100);
        const char* title = done ? "基线已建立" : "第一次要把它看一遍";
        r.text(title, colC, titleY, 19, t.Ink, FW::Bold, Align::Center);
        // 文案里的文件数用真实基线条目数；还没扫过（0）时给一句不承诺具体数字的说法
        std::string d1;
        if (done) {
            d1 = "已为 " + fmtInt(a.summary.baseline) +
                 " 个文件建立基线。之后每轮只比对差异，不再整盘重扫。";
        } else if (a.summary.baseline > 0) {
            d1 = "正在为 " + fmtInt(a.summary.baseline) +
                 " 个文件建立基线快照。这一遍只读不写，不会改动任何文件。";
        } else {
            d1 = "正在建立基线快照。这一遍只读不写，不会改动任何文件。";
        }
        r.text(d1.c_str(), colC, desc1Y, 11.5f, t.Muted, FW::Regular, Align::Center);
        const char* d2 = done ? "点右上角「收起」回到概览，或直接关掉这个页面。"
                              : "往后每轮只需比对差异，通常 11 秒完成。";
        r.text(d2, colC, desc2Y, 11.5f, done ? t.Faint : t.Muted, FW::Regular, Align::Center);
    }

    // 当前路径框（居中，宽度跟随窗口，最多 560）
    {
        const char* path = a.summary.currentPath.empty()
                               ? "正在枚举根目录…"
                               : a.summary.currentPath.c_str();
        const float pw = std::min(560.0f, layout::W - 120.0f);
        float px = colC - pw * 0.5f;
        float py2 = pathY;
        r.fill(px, py2, pw, 28, t.Sunken, 6);
        r.stroke(px, py2, pw, 28, t.Line2, 6, 1);
        r.circle(px + 15, py2 + 14, 5.0f, t.Lime);
        r.textEllipsis(path, px + 28, py2 + 18, pw - 40, 10, t.Muted, FW::Regular);
    }

    // 扫描期哈希进度（`pt_scan_hashed`）
    //
    // 场景：hash.mode=changed/full 时，扫描主遍历结束后还会算一批哈希
    // （每轮预算 400 文件 / 256 MB）。这段时间进度条已经接近 100% 但扫描
    // 还没结束，用户会以为卡死。这里把"已哈希 N 个"显示出来，让它在动。
    //
    // 只在真的算过哈希时显示（0 个就不占位，避免干扰）。
    if (a.summary.stHashed > 0) {
        const float hy = hashY;
        char hbuf[64];
        snprintf(hbuf, sizeof hbuf, i18n::translate("正在计算文件哈希… 已算 %lld 个").c_str(),
                 (long long)a.summary.stHashed);
        float hw = r.textWidth(hbuf, 10.5f, FW::Regular);
        float hx = colC - hw * 0.5f;
        r.circle(hx - 10, hy - 4, 3.0f, t.Lime);
        r.text(hbuf, hx, hy, 10.5f, t.Muted, FW::Regular);
    }

    // 四列统计（居中，整体 408 宽）
    {
        const float cellW = 102, gw = cellW * 4 + 4;
        float gx = colC - gw * 0.5f;
        float gy = statsY;
        r.fill(gx, gy, gw, 52, t.Card, 8);
        r.stroke(gx, gy, gw, 52, t.Line, 8, 1);
        const char* keys[] = {"已扫描文件", "已用时长", "预计剩余", "已跳过"};
        char vals[4][24];
        snprintf(vals[0], sizeof vals[0], "%lld", (long long)a.summary.stEntries);
        snprintf(vals[1], sizeof vals[1], "%.1fs", a.summary.elapsedSec);

        // 预计剩余：按已用时 / 已完成比例的线性外推。数据不足时显示 "—"
        if (a.summary.pct > 0 && a.summary.elapsedSec > 0.2f) {
            float rem = a.summary.elapsedSec * (100.0f - (float)a.summary.pct) / (float)a.summary.pct;
            snprintf(vals[2], sizeof vals[2], "%ds", (int)lroundf(rem));
        } else {
            snprintf(vals[2], sizeof vals[2], "—");
        }
        snprintf(vals[3], sizeof vals[3], "%lld", (long long)a.summary.stSkipped);

        for (int i = 0; i < 4; i++) {
            float bxx = gx + i * cellW + cellW * 0.5f + 2;
            r.text(keys[i], bxx, gy + 17, 9.5f, t.Faint, FW::Regular, Align::Center);
            r.text(vals[i], bxx, gy + 39, 17, t.Ink, FW::Medium, Align::Center);
            if (i > 0) r.vline(gx + i * cellW + 2, gy + 10, 32, t.Line2);
        }
    }

    // 步骤条（居中，三段）
    {
        const float sy = stepsY;
        struct Step {
            const char* label;
            int state;   // 0 未开始 1 当前 2 已完成
        } steps[3] = {{"选择范围", 2}, {"建立基线索引", 1}, {"进入后台监控", 0}};
        // 真实进度到 100% 时，第二步已完成、第三步变成当前
        if (a.summary.pct >= 100) {
            steps[1].state = 2;
            steps[2].state = 1;
        }
        const float segW = 180;
        float sx = colC - (segW * 3) * 0.5f + 40;
        for (int i = 0; i < 3; i++) {
            float px = sx + i * segW;
            if (steps[i].state == 2) {
                r.circle(px, sy, 8.5f, t.Lime);
                std::vector<SkPoint> ck = {SkPoint::Make(px - 3.5f, sy),
                                           SkPoint::Make(px - 0.8f, sy + 2.8f),
                                           SkPoint::Make(px + 4.0f, sy - 3.0f)};
                r.polyline(ck, r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF, 1.6f);
            } else if (steps[i].state == 1) {
                r.circle(px, sy, 8.5f, t.LimeBg);
                r.stroke(px, sy - 8.5f, 17, 17, t.Lime, 8.5f, 1.2f);
                char no[4];
                snprintf(no, sizeof no, "%d", i + 1);
                r.text(no, px, sy + 3.5f, 9.5f, t.LimeInk, FW::Bold, Align::Center);
            } else {
                r.circle(px, sy, 8.5f, t.Card3);
                char no[4];
                snprintf(no, sizeof no, "%d", i + 1);
                r.text(no, px, sy + 3.5f, 9.5f, t.Muted, FW::Bold, Align::Center);
            }
            r.text(steps[i].label, px + 15, sy + 3.5f, 11,
                   steps[i].state == 1 ? t.Ink : t.Muted,
                   steps[i].state == 1 ? FW::Medium : FW::Regular);
            if (i < 2) {
                r.line(px + 96, sy, px + segW - 46, sy, steps[i].state == 2 ? t.Lime : t.Line2, 1);
            }
        }
    }

    // 基准图底部没有日志流和独立底栏（只在右下角有一个"取消本轮"文本按钮），
    // 之前那块 96px 灰带把正文全遮住了 —— 删掉。
    // 扫完/取消之后这个按钮没有意义，换成"回到概览"。
    {
        const bool running = (a.st.scanState == ScanState::Running ||
                              a.st.scanState == ScanState::Paused);
        const char* lbl = running ? "取消本轮" : "回到概览";
        Act act = running ? Act::CancelScan : Act::CollapseScan;
        float bx2 = layout::W - 110;
        float by2 = layout::H - 22;
        float bw2 = r.textWidth(lbl, 10.5f, FW::Regular) + 16;
        bool hov = (a.st.mouseX >= bx2 && a.st.mouseX < bx2 + bw2 && a.st.mouseY >= by2 - 12 &&
                    a.st.mouseY < by2 + 6);
        r.text(lbl, bx2, by2, 10.5f, hov ? t.Ink2 : t.Muted, FW::Regular);
        a.hit("scan-cancel", bx2 - 6, by2 - 12, bw2 + 6, 18, act);
    }
}

} // namespace pt
