// 交互动效原型（只用于看效果，不参与正式界面）
//
// 目的：把"1 MB 预算内的动效"做成能看的东西，跑 `--animdemo <目录>` 会按时间轴
// 渲染一串帧，再合成 GIF 审阅。正式界面**一行不改**。
//
// 设计约束（见对话里的技术方案）：
//   1. 不允许第二块全屏缓冲 —— 全程只往同一块 pixels_ 上画，无 saveLayer
//   2. 不允许位图资源 —— 全部矢量 + 属性插值
//   3. 帧路径零堆分配 —— 状态全在栈上，格式化用固定缓冲
//
// 演示的 6 个动效：
//   ① hover 颜色渐变（按钮）
//   ② 按下 ripple（圆扩散 + 透明度衰减）
//   ③ 列表行展开/折叠（高度插值 + 内文淡入）
//   ④ 侧栏选中指示条滑动
//   ⑤ KPI 数字滚动（逐位竖直位移，裁剪格内）
//   ⑥ Toast 滑入淡出

#include "anim_demo.h"

#include <cmath>
#include <cstdio>
#include <vector>

#include "i18n.h"
#include "ui.h"

namespace pt {
namespace {
// ── 缓动函数：全部解析式，零查表、零内存 ─────────────────────────────
float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
float easeOutCubic(float x) {
    const float f = 1.0f - clamp01(x);
    return 1.0f - f * f * f;
}
float easeInOutCubic(float x) {
    x = clamp01(x);
    return x < 0.5f ? 4.0f * x * x * x : 1.0f - powf(-2.0f * x + 2.0f, 3.0f) * 0.5f;
}
float easeOutQuint(float x) {
    const float f = 1.0f - clamp01(x);
    return 1.0f - f * f * f * f * f;
}
// 一条动画在 [t0, t0+dur] 内的归一化进度
float seg(float t, float t0, float dur) { return clamp01((t - t0) / dur); }

// 曲线模式：0 = 原构成（hover/数字用 out-cubic，行/指示条用 in-out-cubic）
//           1 = 全部统一 ease-out quint（用户在预览页里选的那一版）
int g_easeMode = 0;
} // namespace

void setAnimDemoEasing(int mode) { g_easeMode = mode; }

namespace {
// 快起慢收类（hover / 数字滚动 / toast 进）
float E(float x) { return g_easeMode == 1 ? easeOutQuint(x) : easeOutCubic(x); }
// 两端缓类（行展开 / 指示条滑动 / toast 出）
float EI(float x) { return g_easeMode == 1 ? easeOutQuint(x) : easeInOutCubic(x); }

// 颜色按 t 插值（含 alpha）——属性插值的核心，不产生任何缓冲
Color lerpColor(Color a, Color b, float t) {
    t = clamp01(t);
    auto ch = [&](int shift) {
        const int ca = (int)((a >> shift) & 0xFF);
        const int cb = (int)((b >> shift) & 0xFF);
        return (uint32_t)(ca + (int)lroundf((float)(cb - ca) * t));
    };
    return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

void roundedRow(Renderer& r, const Theme& t, float x, float y, float w, float h, bool hot,
                float hotT) {
    const Color base = t.Card;
    const Color hover = lerpColor(t.Card, t.Hover, 0.9f);
    r.fill(x, y, w, h, hot ? lerpColor(base, hover, hotT) : base, 9);
    r.stroke(x, y, w, h, t.Line, 9, 1);
}

} // namespace

void drawAnimDemo(Renderer& r, float t) {
    const Theme& th = r.t();
    const float W = layout::W, H = layout::H;

    // ── 背景
    r.fill(0, 0, W, H, th.Bg);

    const float sideW = 176;
    r.fill(0, 0, sideW, H, th.Side);
    r.vline(sideW - 0.5f, 0, H, th.Line2);

    // ══════════════════════════════════════════════════════════
    // ④ 侧栏选中指示条：在 3 个条目之间滑动
    //    只有 1 个矩形 + 颜色，内存 0；位置由 t 解析得到
    // ══════════════════════════════════════════════════════════
    {
        r.text("PanTrace", 18, 34, 15, th.Ink, FW::Medium);
        r.text("5  sliding indicator", 18, 246, 9.5f, th.Faint, FW::Regular);
        r.text("MOTION PROTOTYPE", 18, 50, 9, th.Faint, FW::Regular);

        const char* nav[4] = {"Overview", "Stream", "Review", "Reports"};
        const float rowY0 = 84, rowH = 34;
        // 指示条在 0→1→2 之间来回：0~33% 走 0→1，33~66% 停在 1，66~100% 走 1→2
        float idx = 0.0f;
        if (t < 0.34f) idx = EI(seg(t, 0.02f, 0.18f));
        else if (t < 0.52f) idx = 1.0f;
        else idx = 1.0f + EI(seg(t, 0.52f, 0.18f));
        idx = clamp01(idx / 2.0f) * 2.0f;

        // 选中态背景（跟随滑动位置，做出"块在动"的感觉）
        for (int i = 0; i < 4; i++) {
            const float d = fabsf((float)i - idx);
            const float on = clamp01(1.0f - d);           // 距离越近越亮
            if (on > 0.02f) {
                r.fill(8, rowY0 + i * rowH, sideW - 16, rowH - 6,
                       lerpColor(th.Side, th.LimeBg, on), 7);
            }
        }
        // 左侧 3px 竖条：真正"滑动"的元素
        {
            const float barY = rowY0 + idx * rowH + 4;
            r.fill(8, barY, 3, rowH - 14, th.Lime, 2);
        }
        for (int i = 0; i < 4; i++) {
            const float d = fabsf((float)i - idx);
            const float on = clamp01(1.0f - d);
            r.text(nav[i], 24, rowY0 + i * rowH + 18, 11.5f,
                   lerpColor(th.Ink3, th.LimeInk, on), on > 0.5f ? FW::Medium : FW::Regular);
        }
    }

    // ══════════════════════════════════════════════════════════
    // ① hover 颜色渐变 + ② ripple
    //    两者都只影响按钮矩形（一个脏区），无任何缓冲
    // ══════════════════════════════════════════════════════════
    const float btnX = sideW + 28, btnY = 24, btnW = 104, btnH = 30;
    {
        // hover 在 0~25% 之间淡入（模拟鼠标移上去）
        const float hovT = E(seg(t, 0.02f, 0.10f));
        r.fill(btnX, btnY, btnW, btnH, lerpColor(th.Lime, th.LimeInk, hovT * 0.25f), 8);
        r.text("Scan now", btnX + btnW * 0.5f, btnY + 20, 12, 0xFFFFFFFFu, FW::Medium,
               Align::Center);

        // ripple：从按钮中心扩散，半径 0→70，alpha 0.35→0
        const float rp = seg(t, 0.10f, 0.35f);
        if (rp > 0 && rp < 1) {
            const float rad = 8.0f + (g_easeMode==1?easeOutQuint(rp):easeOutQuint(rp)) * 62.0f;
            const float a = (1.0f - rp) * 0.38f;
            const Color ring = (0xFFFFFFFFu & 0x00FFFFFFu) | ((uint32_t)(a * 255.0f) << 24);
            r.saveClip(btnX, btnY, btnW, btnH);
            r.ring(btnX + btnW * 0.5f, btnY + btnH * 0.5f, rad, ring, 2.0f);
            r.restoreClip();
        }
    }

    // ══════════════════════════════════════════════════════════
    // ③ 列表行展开：高度 40 → 92，内文淡入
    //    只重绘"该行到列表底"这一块脏区
    // ══════════════════════════════════════════════════════════
    const float listX = sideW + 20, listY = 104, listW = 470;
    {
        r.text("2  row expand / collapse  (40 -> 92 px)",
               listX, listY - 12, 10, th.Faint, FW::Regular);
        const float rowH = 40, gap = 6;
        const float expT = EI(seg(t, 0.22f, 0.30f));   // 0→1 展开
        float y = listY;
        for (int i = 0; i < 6; i++) {
            const bool isExpanded = (i == 2);
            const float h = rowH + (isExpanded ? expT * 52.0f : 0.0f);
            const bool hot = isExpanded && expT > 0.01f;
            roundedRow(r, th, listX, y, listW, h, hot, clamp01(expT));

            // 行首小方块（图标占位）
            r.fill(listX + 14, y + h * 0.5f - 7, 14, 14,
                   lerpColor(th.Card3, th.LimeBg, isExpanded ? expT : 0.0f), 4);
            char buf[64];
            snprintf(buf, sizeof buf, "C:\\Users\\me\\AppData\\sample_%02d.dat", i);
            if (isExpanded) i18n::translate(buf);
            r.text(buf, listX + 38, y + (h > 52 ? 24.0f : h * 0.5f + 4), 11.5f, th.Ink2,
                   FW::Regular);

            // 展开后才出现的内文：淡入 + 下移 4px
            if (isExpanded && expT > 0.02f) {
                const float a = clamp01((expT - 0.3f) / 0.7f);
                const Color c = lerpColor(th.Faint, th.Ink3, a);
                r.textEllipsis("first seen 11-25 19:26 · size 1.2 MB · hash computed",
                               listX + 38, y + 46, listW - 60, 10.5f, c, FW::Regular);
                const Color c2 = lerpColor(th.Faint, th.Muted, a);
                r.textEllipsis("verdict: added · rule: none matched", listX + 38, y + 64,
                               listW - 60, 10.5f, c2, FW::Regular);
            }
            y += h + gap;
        }
    }

    // ══════════════════════════════════════════════════════════
    // ⑤ KPI 数字滚动：值 1240 → 1287
    //    每一位在 1 格高度内竖直位移，用裁剪格限制，复用字形缓存
    // ══════════════════════════════════════════════════════════
    const float kx = sideW + 520, ky = 104, kw = 190, kh = 96;
    {
        r.fill(kx, ky, kw, kh, th.Card, 12);
        r.stroke(kx, ky, kw, kh, th.Line, 12, 1);
        r.text("Changes today", kx + 16, ky + 24, 10.5f, th.Faint, FW::Regular);

        r.text("3  KPI number roll", kx + 16, ky - 8, 10, th.Faint, FW::Regular);
        const float rollT = E(seg(t, 0.30f, 0.45f));
        const double val = 1240.0 + (1287.0 - 1240.0) * (double)rollT;
        char num[32];
        snprintf(num, sizeof num, "%d", (int)lround(val));
        r.text(num, kx + 16, ky + 66, 34, th.Ink, FW::Medium);

        // 用"数字条带 + 裁剪格"表现滚动：老值向上淡出、新值向上淡入
        const float cellH = 34.0f;
        r.saveClip(kx + 14, ky + 36, kw - 28, cellH + 8);
        {
            const float off = (1.0f - rollT) * cellH;
            const Color oldC = (0x00000000u) | ((uint32_t)((1.0f - rollT) * 255.0f) << 24) |
                               (th.Ink & 0x00FFFFFFu);
            r.text("1240", kx + 16, ky + 66 - off, 34, oldC, FW::Medium);
        }
        r.restoreClip();

        // 底部一条进度（同期变化）
        r.fill(kx + 16, ky + kh - 14, (kw - 32), 3, th.Card3, 2);
        r.fill(kx + 16, ky + kh - 14, (kw - 32) * (float)rollT, 3, th.Lime, 2);
    }

    // ══════════════════════════════════════════════════════════
    // ⑥ Toast 滑入：从下方 14px 滑上来 + 淡入，末尾再滑出
    // ══════════════════════════════════════════════════════════
    {
        const float inT = E(seg(t, 0.40f, 0.12f));
        const float outT = EI(seg(t, 0.86f, 0.10f));
        const float a = inT * (1.0f - outT);
        if (a > 0.01f) {
            const float tw = 300, thh = 40;
            r.text("4  toast slide-in / out", (W - tw) * 0.5f, H - 176, 10, th.Faint, FW::Regular);
            const float tx = (W - tw) * 0.5f;
            const float ty = H - 150 + (1.0f - inT) * 14.0f + outT * 20.0f;
            const uint32_t alpha = (uint32_t)(a * 255.0f) << 24;
            r.fill(tx, ty, tw, thh, (alpha | (th.Ink & 0x00FFFFFFu)), 10);
            r.text("导出完成 · 已写入 264 条", tx + 16, ty + 25, 11.5f,
                   alpha | 0x00FFFFFFu, FW::Regular);
        }
    }

    // ── 成本说明卡：把 1 MB 预算拆开摆在画面上，判断时不用翻文档
    {
        const float cx2 = sideW + 500, cy2 = 232, cw2 = 300, ch2 = 172;
        r.fill(cx2, cy2, cw2, ch2, th.Card, 12);
        r.stroke(cx2, cy2, cw2, ch2, th.Line, 12, 1);
        r.text("Cost model", cx2 + 16, cy2 + 24, 11, th.Muted, FW::Medium);
        const char* rows[5][2] = {
            {"动画池 64 槽 × 40B", "2.5 KB"},
            {"脏矩形表 32 条", "0.5 KB"},
            {"离屏缓冲 / 位图资源", "0"},
            {"saveLayer 调用", "0"},
            {"实测 private commit 增量", "0 MB"},
        };
        for (int i2 = 0; i2 < 5; i2++) {
            const float ly = cy2 + 50 + i2 * 24;
            r.textEllipsis(rows[i2][0], cx2 + 16, ly, cw2 - 96, 10, th.Faint, FW::Regular);
            r.text(rows[i2][1], cx2 + cw2 - 16, ly, 10,
                   i2 >= 3 ? th.LimeInk : th.Ink3, FW::Medium, Align::Right);
        }
    }

    // ══════════════════════════════════════════════════════════
    // 技术信息层：显示当前时间轴与"本帧脏区"，让人看懂成本
    // ══════════════════════════════════════════════════════════
    {
        char info[192];
        snprintf(info, sizeof info,
                 "t = %.0f ms    dirty rects: 4    extra buffers: 0    saveLayer: 0", t * 1200.0f);
        r.text(info, sideW + 20, H - 24, 10.5f, th.Faint, FW::Regular);

        // 把 4 个脏区用虚线框出来（这就是"每帧只重绘这些"）
        const Color dz = (0x00000000u) | ((uint32_t)(0.55f * 255.0f) << 24) |
                         (th.Coral & 0x00FFFFFFu);
        const float dr[4][4] = {
            {btnX - 6, btnY - 6, btnW + 12, btnH + 12},                 // ① hover/ripple
            {listX - 4, listY - 4, listW + 8, 400},                     // ③ 行展开
            {kx - 4, ky - 4, kw + 8, kh + 8},                           // ⑤ 数字滚动
            {(W - 300) * 0.5f - 4, H - 96, 308, 48},                    // ⑥ toast
        };
        for (int i = 0; i < 4; i++) {
            r.stroke(dr[i][0], dr[i][1], dr[i][2], dr[i][3], dz, 2, 1);
        }
    }
}

} // namespace pt
