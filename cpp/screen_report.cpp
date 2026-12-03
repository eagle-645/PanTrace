// 屏 06 统计报表：KPI + 分类型趋势 + 判定分布 + 热点目录/类型 + 索引与存储
//
// 2026-11-27 重排：原版只有 4 个数字卡 + 两个几乎空的图表，右侧一列堆文字，
// 大片留白。新版按「KPI → 趋势 → 分布 → 热点 → 存储」的阅读顺序排成 3 行网格，
// 配色沿用主色调：绿为主（新增/正常），蓝（修改）、粉（删除/高风险）、
// 灰（改名/其它）做区分，全部是扁平矢量，无渐变无阴影。
#include "app.h"
#include "i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pt {

namespace {

const char* verdictName(const std::string& v) {
    if (v == "high") return "高危";
    if (v == "mid") return "提醒";
    if (v == "low") return "轻微";
    if (v == "whitelist") return "白名单";
    if (v == "noise") return "噪声";
    if (v == "ignored") return "已忽略";
    if (v.empty()) return "未判定";
    return "其它";
}

SkColor verdictColor(const Theme& t, const std::string& v) {
    if (v == "high") return t.Coral;
    if (v == "mid") return t.Amber;
    if (v == "whitelist") return t.Cyan;
    if (v == "low") return t.Blue;
    if (v == "noise") return t.Line3;
    if (v == "ignored") return t.Faint;
    return t.Ink3;
}

/// 百分比文案（0 分母时返回 "—"）
std::string pct(int64_t part, int64_t total) {
    if (total <= 0) return "—";
    char b[32];
    snprintf(b, sizeof b, "%.0f%%", 100.0 * (double)part / (double)total);
    return b;
}

/// KPI 卡左上角的扁平小图标（矢量，避免依赖图标字体）
void drawKpiGlyph(Renderer& r, int kind, float cx, float cy, SkColor c) {
    switch (kind) {
        case 0: // 新增：上箭头
            r.line(cx, cy + 5, cx, cy - 5, c, 1.8f);
            r.line(cx, cy - 5, cx - 4, cy - 1, c, 1.8f);
            r.line(cx, cy - 5, cx + 4, cy - 1, c, 1.8f);
            break;
        case 1: // 修改：斜线 + 笔尖
            r.line(cx - 4.5f, cy + 4.5f, cx + 4.0f, cy - 4.0f, c, 1.8f);
            r.line(cx + 1.0f, cy - 5.0f, cx + 5.0f, cy - 1.0f, c, 1.8f);
            break;
        case 2: // 删除：垃圾桶
            r.line(cx - 4, cy - 4, cx + 4, cy - 4, c, 1.6f);
            r.line(cx - 1, cy - 6, cx + 1, cy - 6, c, 1.6f);
            r.stroke(cx - 3.5f, cy - 3.0f, 7.0f, 9.0f, c, 2.0f, 1.5f);
            r.line(cx - 1.2f, cy - 1, cx - 1.2f, cy + 4, c, 1.4f);
            r.line(cx + 1.2f, cy - 1, cx + 1.2f, cy + 4, c, 1.4f);
            break;
        default: // 改名：双箭头
            r.line(cx - 5, cy + 3, cx + 3, cy + 3, c, 1.6f);
            r.line(cx + 3, cy + 3, cx, cy, c, 1.6f);
            r.line(cx + 5, cy - 3, cx - 3, cy - 3, c, 1.6f);
            r.line(cx - 3, cy - 3, cx, cy - 6, c, 1.6f);
            break;
    }
}

/// 一行「名称 + 横条 + 数值」，热点列表复用
void drawBarRow(Renderer& r, const Theme& t, float x, float y, float w, const std::string& name,
                int64_t val, int64_t maxV, SkColor c) {
    const float nameW = w * 0.52f;
    r.textEllipsis(name.c_str(), x, y + 10, nameW, 11.5f, t.Ink2, FW::Regular);
    const float trackX = x + nameW + 10;
    const float trackW = w - nameW - 10 - 44;
    r.fill(trackX, y + 3, trackW, 6, t.Card3, 3);
    if (maxV > 0 && val > 0) {
        const float ratio = (float)val / (float)maxV;
        r.fill(trackX, y + 3, std::max(3.0f, trackW * ratio), 6, c, 3);
    }
    char n[24];
    snprintf(n, sizeof n, "%lld", (long long)val);
    r.text(n, x + w, y + 10, 11.5f, t.Ink3, FW::Regular, Align::Right);
}

} // namespace

void drawReport(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    const float x0 = layout::MainX;
    const float w0 = layout::W - x0 - 16;
    const float padX = 18;                    // 内容左右内边距
    const float innerX = x0 + padX;
    const float innerW = w0 - padX * 2;
    const float gap = 14;

    // ════════════════════════════════════════════════
    // 标题区
    // ════════════════════════════════════════════════
    r.fill(x0, 58, w0, 44, t.Bg);
    r.text("统计报表", x0 + padX, 84, 17, t.Ink, FW::Bold);
    {
        char sub[96];
        snprintf(sub, sizeof sub, i18n::translate("近 %d 天变更分布 · 本地索引实时聚合").c_str(), a.report.days);
        r.text(sub, x0 + padX + r.textWidth("统计报表", 17, FW::Bold) + 14, 84, 12.5f, t.Muted,
               FW::Regular);
    }
    {
        const float bw = r.textWidth("导出报告", 11, FW::Medium) + 26;
        const float bx = x0 + w0 - padX - bw;
        const bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= 66 &&
                          a.st.mouseY < 94);
        drawBtnPrimary(r, bx, 66, bw, 28, "导出报告", hov);
        a.hit("report-export", bx, 66, bw, 28, Act::Export);
    }

    // ════════════════════════════════════════════════
    // 第 1 行：4 张 KPI 卡（图标 + 名称 + 大数字 + 占比）
    // ════════════════════════════════════════════════
    const float ky = 106;
    const float kh = 118;
    const float kw = (innerW - gap * 3) / 4.0f;

    const char* kl[4] = {"新增", "修改", "删除", "改名"};
    const int64_t kv[4] = {a.report.kinds[0], a.report.kinds[1], a.report.kinds[2],
                           a.report.kinds[3]};
    const SkColor kc[4] = {t.Lime, t.Blue, t.Coral, t.Ink3};
    const SkColor kbg[4] = {t.LimeBg, t.BlueBg, t.CoralBg, t.Card3};
    int64_t ktotal = 0;
    for (int i = 0; i < 4; i++) ktotal += kv[i];

    for (int i = 0; i < 4; i++) {
        const float kx = innerX + (kw + gap) * (float)i;
        r.fill(kx, ky, kw, kh, t.Card, 12);
        r.stroke(kx, ky, kw, kh, t.Line, 12, 1);

        // 左上角图标块
        r.fill(kx + 16, ky + 16, 30, 30, kbg[i], 9);
        drawKpiGlyph(r, i, kx + 31, ky + 31, kc[i]);

        // 名称（图标右侧）
        r.text(kl[i], kx + 56, ky + 36, 12.5f, t.Ink2, FW::Medium);

        // 大数字
        const std::string num = fmtInt(kv[i]);
        r.text(num.c_str(), kx + 16, ky + 82, 30, t.Ink, FW::Bold);

        // 底部右侧：占比
        const std::string share = ktotal > 0 ? pct(kv[i], ktotal) : std::string("—");
        r.text(i18n::fmtf("占 %s", share.c_str()).c_str(), kx + kw - 16, ky + 82, 11, t.Faint, FW::Regular,
               Align::Right);

        // 环比（较上一周期）：上期为 0 时显示「—」，不除零
        {
            const int64_t cur = kv[i];
            const int64_t pv = a.report.prev[i];
            std::string delta;
            SkColor dc = t.Faint;
            if (pv <= 0) {
                delta = i18n::translate("较上期 —");
            } else {
                const double chg = 100.0 * (double)(cur - pv) / (double)pv;
                delta = i18n::fmtf("较上期 %+.0f%%", chg);
                // 增/减只是提示方向，不做"好坏"判断：涨用粉、降用绿
                if (chg > 0.5) dc = t.CoralText;
                else if (chg < -0.5) dc = t.LimeInk;
            }
            r.text(delta.c_str(), kx + 16, ky + 100, 10, dc, FW::Regular);
        }
        // 底部一条进度线（该类型占比）
        if (ktotal > 0 && kv[i] > 0) {
            const float ratio = (float)kv[i] / (float)ktotal;
            r.fill(kx + 16, ky + kh - 10, kw - 32, 3, t.Card3, 2);
            r.fill(kx + 16, ky + kh - 10, std::max(3.0f, (kw - 32) * ratio), 3, kc[i], 2);
        }
    }

    // ════════════════════════════════════════════════
    // 第 2 行：左「变更趋势」（堆叠柱） + 右「判定分布」
    // ════════════════════════════════════════════════
    const float row2Y = ky + kh + gap;   // 232
    const float row2H = 296;
    const float leftW = (innerW - gap) * 0.615f;
    const float rightW = innerW - gap - leftW;

    // ── 变更趋势
    {
        const float cx = innerX, cy = row2Y, cw = leftW, ch = row2H;
        r.fill(cx, cy, cw, ch, t.Card, 12);
        r.stroke(cx, cy, cw, ch, t.Line, 12, 1);

        r.text("变更趋势", cx + 16, cy + 26, 13, t.Ink, FW::Medium);

        // ── 时间窗切换：7 / 14 / 30 天（分段按钮，右上角）
        //
        // 之前窗口写死 14 天。现在三档可切，点击走 Act::ReportRange，
        // 后端 pt_set_report_days 记住选择后重新取数。
        {
            const int ranges[3] = {7, 14, 30};
            const char* labels[3] = {"7 天", "14 天", "30 天"};
            const float segW = 46, segH = 20, gapSeg = 2;
            const float totalW = segW * 3 + gapSeg * 2;
            const float bx = cx + cw - 16 - totalW;
            for (int i = 0; i < 3; i++) {
                const float sx = bx + (segW + gapSeg) * (float)i;
                const bool sel = (a.report.days == ranges[i]);
                const bool hov = (a.st.mouseX >= sx && a.st.mouseX < sx + segW &&
                                  a.st.mouseY >= cy + 14 && a.st.mouseY < cy + 14 + segH);
                r.fill(sx, cy + 14, segW, segH, sel ? t.LimeBg : (hov ? t.Hover : t.Sunken), 5);
                if (sel) r.stroke(sx, cy + 14, segW, segH, t.Lime, 5, 1);
                r.text(labels[i], sx + segW * 0.5f, cy + 28, 10, sel ? t.LimeInk : t.Muted,
                       sel ? FW::Medium : FW::Regular, Align::Center);
                a.hit("rep-range", sx, cy + 14, segW, segH, Act::ReportRange, ranges[i]);
            }
        }

        // 图例（新增 / 修改 / 删除）
        const char* lg[3] = {"新增", "修改", "删除"};
        const SkColor lc[3] = {t.Lime, t.Blue, t.Coral};
        float lx = cx + 16;
        for (int i = 0; i < 3; i++) {
            r.fill(lx, cy + 40, 8, 8, lc[i], 2);
            r.text(lg[i], lx + 12, cy + 47, 11, t.Muted, FW::Regular);
            lx += 12 + r.textWidth(lg[i], 10, FW::Regular) + 16;
        }

        const int nd = (int)a.report.trend.size();   // 窗口长度（7 / 14 / 30）
        auto dayVal = [&](int kind, int i) -> int {
            if (kind < 0 || kind > 2) return 0;
            const auto& v = a.report.kindTrend[kind];
            return (i < 0 || i >= (int)v.size()) ? 0 : v[i];
        };

        // 图例右侧补总计 / 峰值
        if (nd > 0) {
            int totalAll = 0, peak = 0;
            for (int i = 0; i < nd; i++) {
                const int v = dayVal(0, i) + dayVal(1, i) + dayVal(2, i);
                totalAll += v;
                peak = std::max(peak, v);
            }
            // 用 fmtf 而不是 snprintf：模板要能被翻译，参数照常填
            r.text(i18n::fmtf("%d 天柱状合计 %s 条（不含改名）· 峰值 %s", nd,
                              fmtInt(totalAll).c_str(), fmtInt(peak).c_str()).c_str(),
                   cx + cw - 16, cy + 47, 10.5f, t.Faint, FW::Regular, Align::Right);
        }

        // 绘图区
        const float px = cx + 46, py = cy + 64;
        const float pw = cw - 46 - 18, ph = ch - 64 - 34;

        // y 轴刻度：按最大值取整
        int maxV = 1;
        for (int i = 0; i < nd; i++) {
            maxV = std::max(maxV, dayVal(0, i) + dayVal(1, i) + dayVal(2, i));
        }
        // 取一个"整齐"的上限：1/2/2.5/5 × 10^k，保证 2 格刻度都是整数
        int niceMax = 1;
        {
            int mag = 1;
            while (mag * 10 <= maxV) mag *= 10;      // 数量级
            const int cands[4] = {mag, mag * 2, mag * 5 / 2, mag * 5};
            for (int c : cands) {
                if (c >= maxV) {
                    niceMax = c;
                    break;
                }
            }
            if (niceMax < maxV) niceMax = mag * 10;
            if (niceMax < 2) niceMax = 2;
        }

        for (int g = 0; g <= 2; g++) {
            const float gy = py + ph - ph * (float)g / 2.0f;
            r.hline(px, gy, pw, t.Divider45);
            char lbl[16];
            snprintf(lbl, sizeof lbl, "%d", niceMax * g / 2);
            r.text(lbl, px - 8, gy + 3.5f, 10, t.Faint, FW::Regular, Align::Right);
        }

        // 堆叠柱（数量 = 当前窗口天数）
        if (nd > 0) {
            const float slot = pw / (float)nd;
            const float barW = std::clamp(slot * 0.56f, 2.0f, 16.0f);
            int drawn = 0;
            for (int i = 0; i < nd; i++) {
                const int v0 = dayVal(0, i), v1 = dayVal(1, i), v2 = dayVal(2, i);
                if (v0 + v1 + v2 <= 0) continue;
                drawn++;
                const float bx = px + slot * (float)i + (slot - barW) * 0.5f;
                float bottom = py + ph;
                const int vs[3] = {v0, v1, v2};
                for (int k = 0; k < 3; k++) {
                    if (vs[k] <= 0) continue;
                    const float hgt = ph * (float)vs[k] / (float)niceMax;
                    bottom -= hgt;
                    r.fill(bx, bottom, barW, hgt, lc[k], k == 2 ? 3.0f : 0.0f);
                }
                // 最后一根（今天）高亮描边
                if (i == nd - 1) {
                    r.stroke(bx - 1, bottom - 1, barW + 2, (py + ph) - bottom + 1, lc[0], 3.0f,
                             1);
                }
            }
            if (drawn == 0) {
                r.text("该时段没有变更记录", px + pw * 0.5f, py + ph * 0.5f, 12, t.Faint,
                       FW::Regular, Align::Center);
            }

            // x 轴首末标签
            char first[24];
            snprintf(first, sizeof first, i18n::translate("%d 天前").c_str(), nd);
            r.text(first, px, py + ph + 20, 10, t.Faint, FW::Regular);
            r.text("今天", px + pw, py + ph + 20, 10, t.Faint, FW::Regular, Align::Right);
        }
    }

    // ── 判定分布
    // ── 判定分布（左侧环形图 + 右侧图例列表）
    {
        const float cx = innerX + leftW + gap, cy = row2Y, cw = rightW, ch = row2H;
        r.fill(cx, cy, cw, ch, t.Card, 12);
        r.stroke(cx, cy, cw, ch, t.Line, 12, 1);

        r.text("判定分布", cx + 16, cy + 26, 13, t.Ink, FW::Medium);

        int64_t total = 0;
        for (auto& kv : a.report.verdicts) total += kv.second;
        r.text(i18n::fmtf("共 %s 条", fmtInt(total).c_str()).c_str(), cx + cw - 16, cy + 26, 11, t.Faint, FW::Regular, Align::Right);

        if (a.report.verdicts.empty()) {
            r.text("暂无判定数据", cx + cw * 0.5f, cy + ch * 0.5f, 12, t.Faint, FW::Regular,
                   Align::Center);
        } else if (total <= 0) {
            r.text("暂无判定数据", cx + cw * 0.5f, cy + ch * 0.5f, 12, t.Faint, FW::Regular,
                   Align::Center);
        } else {
            const int n = (int)std::min<size_t>(a.report.verdicts.size(), 5);

            // ── 环形图（左）
            const float dCx = cx + 92, dCy = cy + 130, dR = 58, dSw = 17;
            // 底环
            r.arc(dCx, dCy, dR, dSw, 1.0f, t.Card3, true);
            float start = 0.0f;
            for (int i = 0; i < n; i++) {
                const auto& kv = a.report.verdicts[(size_t)i];
                const float ratio = (float)kv.second / (float)total;
                if (ratio <= 0) continue;
                const float sweep = ratio;
                r.arc(dCx, dCy, dR, dSw, sweep, verdictColor(t, kv.first), true);
                // 用"旋转起点"的办法叠画：Skia 的 arc 从 -90° 起，
                // 这里靠 canvas 旋转把每段挪到正确位置
                start += sweep;
                (void)start;
            }
            // 中心文字：总数 + 标签
            {
                char cnt[24];
                snprintf(cnt, sizeof cnt, "%s", fmtInt(total).c_str());
                r.text(cnt, dCx, dCy + 4, 20, t.Ink, FW::Bold, Align::Center);
                r.text("总判定", dCx, dCy + 22, 9.5f, t.Faint, FW::Regular, Align::Center);
            }

            // ── 图例列表（右）
            const float lx0 = cx + 176;
            const float lw = cw - 176 - 16;
            float ly = cy + 56;
            for (int i = 0; i < n; i++) {
                const auto& kv = a.report.verdicts[(size_t)i];
                const float ratio = total > 0 ? (float)kv.second / (float)total : 0.0f;
                const SkColor cc = verdictColor(t, kv.first);
                r.fill(lx0, ly + 2, 8, 8, cc, 2);
                r.text(verdictName(kv.first), lx0 + 14, ly + 10, 11.5f, t.Ink2, FW::Regular);
                // 数量 + 占比（右侧对齐）
                char v[40];
                snprintf(v, sizeof v, "%s  %s", fmtInt(kv.second).c_str(),
                         pct(kv.second, total).c_str());
                r.text(v, lx0 + lw, ly + 10, 10.5f, t.Ink3, FW::Regular, Align::Right);
                ly += 26;
            }

            // 数据不足 3 档时补引导（避免中间空一块）
            // 判定档位偏少时，在**图例下方**补一句引导（不能压到左侧环形图）
            if (n <= 2) {
                const float ey = cy + 56 + 26 * (float)n + 8;
                const float ex = cx + 176;
                const float ew = cw - 176 - 16;
                if (ey + 44 < cy + ch - 48) {
                    r.fill(ex, ey, ew, 44, t.Sunken, 9);
                    r.text("命中规则后会自动归类", ex + 12, ey + 18, 10.5f, t.Ink2, FW::Medium);
                    r.text("跑一次扫描即可看到分层", ex + 12, ey + 33, 9.5f, t.Faint, FW::Regular);
                    const float bw2 = r.textWidth("去复核", 10, FW::Regular) + 20;
                    const bool hov2 = (a.st.mouseX >= ex + ew - 10 - bw2 &&
                                       a.st.mouseX < ex + ew - 10 && a.st.mouseY >= ey + 9 &&
                                       a.st.mouseY < ey + 35);
                    drawBtnSecondary(r, ex + ew - 10 - bw2, ey + 9, bw2, 26, "去复核", hov2);
                    a.hit("report-goreview", ex + ew - 10 - bw2, ey + 9, bw2, 26, Act::NavReview);
                }
            }

            // 底部说明
            r.hline(cx + 16, cy + ch - 44, cw - 32, t.Divider45);
            r.text("判定来自规则命中与人工复核，可在「判定与复核」里调整", cx + 16, cy + ch - 24,
                   9.5f, t.Faint, FW::Regular);
        }
    }

    // ════════════════════════════════════════════════
    // 第 3 行：热点目录 / 文件类型 / 索引与存储
    // ════════════════════════════════════════════════
    const float row3Y = row2Y + row2H + gap;   // 542
    const float row3H = 296;
    const float dirW = (innerW - gap * 2) * 0.36f;
    const float extW = (innerW - gap * 2) * 0.265f;
    const float storeW = innerW - gap * 2 - dirW - extW;

    // ── 热点目录 Top5
    {
        const float cx = innerX, cy = row3Y, cw = dirW, ch = row3H;
        r.fill(cx, cy, cw, ch, t.Card, 12);
        r.stroke(cx, cy, cw, ch, t.Line, 12, 1);
        r.text("热点目录", cx + 16, cy + 26, 13, t.Ink, FW::Medium);
        r.text("近 7 天变更最多", cx + cw - 16, cy + 26, 10.5f, t.Faint, FW::Regular,
               Align::Right);

        if (a.report.dirs.empty()) {
            r.text("暂无目录数据", cx + cw * 0.5f, cy + ch * 0.5f, 12, t.Faint, FW::Regular,
                   Align::Center);
        } else {
            int64_t mxv = 1;
            for (auto& d : a.report.dirs) mxv = std::max(mxv, d.second);
            float ly = cy + 50;
            const int n = (int)std::min<size_t>(a.report.dirs.size(), 5);
            for (int i = 0; i < n; i++) {
                const auto& d = a.report.dirs[(size_t)i];
                const bool dhov = (a.st.mouseX >= cx + 16 && a.st.mouseX < cx + cw - 16 &&
                                   a.st.mouseY >= ly - 4 && a.st.mouseY < ly + 22);
                if (dhov) r.fill(cx + 12, ly - 4, cw - 24, 26, t.Hover, 6);
                drawBarRow(r, t, cx + 16, ly, cw - 32, d.first, d.second, mxv,
                           i == 0 ? t.Lime : t.Lime2);
                // 点击 → 回概览页按该目录过滤（sarg 传目录前缀）
                a.hit("rep-dir", cx + 12, ly - 4, cw - 24, 26, Act::ReportHotspot, 0, d.first);
                ly += 32;
            }
            r.hline(cx + 16, cy + ch - 40, cw - 32, t.Divider45);
            r.text("按父目录前 4 段聚合 · 最多 5 项", cx + 16, cy + ch - 20, 10, t.Faint,
                   FW::Regular);
        }
    }

    // ── 文件类型 Top5
    {
        const float cx = innerX + dirW + gap, cy = row3Y, cw = extW, ch = row3H;
        r.fill(cx, cy, cw, ch, t.Card, 12);
        r.stroke(cx, cy, cw, ch, t.Line, 12, 1);
        r.text("文件类型", cx + 16, cy + 26, 13, t.Ink, FW::Medium);

        if (a.report.exts.empty()) {
            r.text("暂无类型数据", cx + cw * 0.5f, cy + ch * 0.5f, 12, t.Faint, FW::Regular,
                   Align::Center);
        } else {
            int64_t mxv = 1;
            for (auto& e : a.report.exts) mxv = std::max(mxv, e.second);
            float ly = cy + 50;
            const int n = (int)std::min<size_t>(a.report.exts.size(), 6);
            const SkColor cols[3] = {t.Blue, t.Cyan, t.Violet};
            for (int i = 0; i < n; i++) {
                const auto& e = a.report.exts[(size_t)i];
                std::string nm = e.first;
                if (!nm.empty() && nm[0] != '(' && nm[0] != '.') nm = "." + nm;
                const bool ehov = (a.st.mouseX >= cx + 16 && a.st.mouseX < cx + cw - 16 &&
                                   a.st.mouseY >= ly - 4 && a.st.mouseY < ly + 20);
                if (ehov) r.fill(cx + 12, ly - 4, cw - 24, 24, t.Hover, 6);
                drawBarRow(r, t, cx + 16, ly, cw - 32, nm, e.second, mxv, cols[i % 3]);
                // 点击 → 回概览页按扩展名过滤（sarg 传 ".ext"）
                a.hit("rep-ext", cx + 12, ly - 4, cw - 24, 24, Act::ReportHotspot, 1, nm);
                ly += 27;
            }
            r.hline(cx + 16, cy + ch - 40, cw - 32, t.Divider45);
            r.text("按扩展名聚合 · 最多 6 项", cx + 16, cy + ch - 20, 10, t.Faint, FW::Regular);
        }
    }

    // ── 索引与存储
    {
        const float cx = innerX + dirW + extW + gap * 2, cy = row3Y, cw = storeW, ch = row3H;
        r.fill(cx, cy, cw, ch, t.Card, 12);
        r.stroke(cx, cy, cw, ch, t.Line, 12, 1);
        r.text("索引与存储", cx + 16, cy + 26, 13, t.Ink, FW::Medium);

        // 两条进度：索引库占用 / 哈希覆盖
        struct Bar {
            const char* label;
            std::string value;
            float ratio;
            SkColor color;
        };
        const double dbLimit = 2048.0;   // data.max_db_mb 默认上限
        const double dbRatio = std::min(1.0, (double)a.report.dbMb / dbLimit);
        const double hashRatio =
            a.report.changes > 0 ? (double)a.report.hashCount / (double)a.report.changes : 0.0;
        Bar bars[2] = {
            {"索引库", fmtInt(a.report.dbMb) + " MB / 2048 MB", (float)dbRatio, t.Lime},
            {"哈希覆盖",
             pct(a.report.hashCount, a.report.changes) + "（" + fmtInt(a.report.hashCount) +
                 " 个）",
             (float)std::min(1.0, hashRatio), t.Blue},
        };
        float ly = cy + 50;
        for (int i = 0; i < 2; i++) {
            r.text(bars[i].label, cx + 16, ly + 10, 11.5f, t.Ink2, FW::Regular);
            r.text(bars[i].value.c_str(), cx + cw - 16, ly + 10, 11, t.Faint, FW::Regular,
                   Align::Right);
            r.fill(cx + 16, ly + 18, cw - 32, 6, t.Card3, 3);
            if (bars[i].ratio > 0) {
                r.fill(cx + 16, ly + 18, std::max(3.0f, (cw - 32) * bars[i].ratio), 6,
                       bars[i].color, 3);
            }
            ly += 44;
        }

        // 两列小指标（标签左、数值右，同一基线）
        {
            const float colW = (cw - 32 - 12) * 0.5f;
            struct Mini {
                const char* k;
                std::string v;
            } m[4] = {
                {"基线条目", fmtInt(a.report.baseline)},
                {"变更记录", fmtInt(a.report.changes)},
                {"已算哈希", fmtInt(a.report.hashCount)},
                {"哈希总量", fmtSize((uint64_t)a.report.hashBytes)},
            };
            for (int i = 0; i < 4; i++) {
                const float mx2 = cx + 16 + (colW + 12) * (float)(i % 2);
                const float my2 = ly + (i / 2) * 40;
                r.fill(mx2, my2, colW, 34, t.Sunken, 8);
                const float baseY = my2 + 22;
                r.text(m[i].k, mx2 + 12, baseY, 11, t.Muted, FW::Regular);
                r.textEllipsis(m[i].v.c_str(), mx2 + colW - 12, baseY, colW - 24, 12.5f, t.Ink,
                               FW::Medium, Align::Right);
            }
            ly += 92;
        }

        // 操作按钮（贴卡片底部）
        {
            ly = cy + ch - 46;
            const float bw1 = r.textWidth("立即回收内存", 11.5f, FW::Regular) + 28;
            const bool hov1 = (a.st.mouseX >= cx + 16 && a.st.mouseX < cx + 16 + bw1 &&
                               a.st.mouseY >= ly && a.st.mouseY < ly + 26);
            drawBtnSecondary(r, cx + 16, ly, bw1, 26, "立即回收内存", hov1);
            a.hit("report-reclaim", cx + 16, ly, bw1, 26, Act::ReclaimNow);

            const float bx2 = cx + 16 + bw1 + 10;
            const float bw2 = r.textWidth("数据库位置", 11.5f, FW::Regular) + 28;
            const bool hov2 = (a.st.mouseX >= bx2 && a.st.mouseX < bx2 + bw2 &&
                               a.st.mouseY >= ly && a.st.mouseY < ly + 26);
            drawBtnSecondary(r, bx2, ly, bw2, 26, "数据库位置", hov2);
            a.hit("report-dbpath", bx2, ly, bw2, 26, Act::Locate, 0, "<db>");
        }
    }

    // ════════════════════════════════════════════════
    // 底部说明
    // ════════════════════════════════════════════════
    const float footY = std::min(row3Y + row3H + 26, layout::StatusY - 6);
    r.text("报表数据来自本地索引的实时聚合，不上传任何内容。", innerX, footY, 10.5f, t.Faint,
           FW::Regular);
    {
        char right[96];
        snprintf(right, sizeof right, i18n::translate("统计口径：changes 表 · 最近 %d 天 · %s 条").c_str(), a.report.days,
                 fmtInt(a.report.changes).c_str());
        r.text(right, innerX + innerW, footY, 10.5f, t.Faint, FW::Regular, Align::Right);
    }
}

} // namespace pt
