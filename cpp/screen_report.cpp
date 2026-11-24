// 屏 06 统计报表：14 天趋势 + 类型分布 + 判定分布 + 存储指标
//
// 之前点侧栏「统计报表」直接弹导出框，没有页面。现在由 `pt_get_report()`
// 提供真实统计数据（trend14 / 近 7 天类型分布 / 判定分布 / 存储指标）。
#include "app.h"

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
    return t.Line3;
}

} // namespace

void drawReport(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();

    const float x0 = layout::MainX;
    const float w0 = layout::W - x0 - 16;

    // ── 标题区
    r.fill(x0, 58, w0, 44, t.Bg);
    r.text("统计报表", x0 + 18, 84, 16, t.Ink, FW::Bold);
    {
        char sub[96];
        snprintf(sub, sizeof sub, "近 %d 天变更分布与索引状况", a.report.days);
        r.text(sub, x0 + 18 + r.textWidth("统计报表", 16, FW::Bold) + 14, 84, 11.5f, t.Muted,
               FW::Regular);
    }
    {
        float bw = r.textWidth("导出报告", 11, FW::Medium) + 26;
        float bx = x0 + w0 - 18 - bw;
        bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= 66 &&
                    a.st.mouseY < 94);
        drawBtnPrimary(r, bx, 66, bw, 28, "导出报告", hov);
        a.hit("report-export", bx, 66, bw, 28, Act::Export);
    }

    // ── 四张指标卡（近 N 天）
    const float my = 112, mh = 88, gap = 12;
    const float mw = (w0 - gap * 3) / 4.0f;
    struct Metric {
        const char* label;
        int64_t value;
    } mets[4] = {{"新增", a.report.kinds[0]},
                 {"修改", a.report.kinds[1]},
                 {"删除", a.report.kinds[2]},
                 {"改名", a.report.kinds[3]}};
    for (int i = 0; i < 4; i++) {
        float mx = x0 + (mw + gap) * (float)i;
        r.fill(mx, my, mw, mh, t.Card, 12);
        r.stroke(mx, my, mw, mh, t.Line, 12, 1);
        r.text(mets[i].label, mx + 16, my + 28, 11, t.Muted, FW::Medium);
        r.text(fmtInt(mets[i].value).c_str(), mx + 16, my + 62, 26, t.Ink, FW::Bold);
    }

    // ── 左列：14 天趋势（w 60%）
    const float leftW = (w0 - 12) * 0.6f;
    const float trendY = my + mh + 14;
    const float trendH = 236;
    r.fill(x0, trendY, leftW, trendH, t.Card, 12);
    r.stroke(x0, trendY, leftW, trendH, t.Line, 12, 1);
    r.text("近 14 天变更趋势", x0 + 16, trendY + 26, 12, t.Ink2, FW::Medium);

    {
        int mx = 1;
        for (int i = 0; i < 14; i++) mx = std::max(mx, a.report.trend14[i]);
        const float baseY = trendY + trendH - 40;
        const float chartTop = trendY + 46;
        const float chartH = baseY - chartTop;
        const float bw = (leftW - 64) / 14.0f;
        for (int i = 0; i < 14; i++) {
            float h = chartH * (float)a.report.trend14[i] / (float)mx;
            if (h < 2) h = 2;
            float bx = x0 + 24 + bw * (float)i + bw * 0.18f;
            float bwi = bw * 0.64f;
            SkColor c = (i == 13) ? t.Lime : t.Card3;
            r.fill(bx, baseY - h, bwi, h, c, 2);
        }
        r.hline(x0 + 24, baseY, leftW - 48, t.Line);
        r.text("最近一次", x0 + leftW - 24, baseY + 18, 9.5f, t.Faint, FW::Regular, Align::Right);
        r.text("14 天前", x0 + 24, baseY + 18, 9.5f, t.Faint, FW::Regular);
    }

    // ── 右列：判定分布 + 存储
    const float rightX = x0 + leftW + 12;
    const float rightW = w0 - leftW - 12;

    // 判定分布
    const float vdY = trendY;
    const float vdH = 132;
    r.fill(rightX, vdY, rightW, vdH, t.Card, 12);
    r.stroke(rightX, vdY, rightW, vdH, t.Line, 12, 1);
    r.text("判定分布", rightX + 16, vdY + 26, 12, t.Ink2, FW::Medium);
    {
        int64_t total = 0;
        for (auto& kv : a.report.verdicts) total += kv.second;
        int shown = 0;
        float ly = vdY + 44;
        for (auto& kv : a.report.verdicts) {
            if (shown >= 4) break;
            float ratio = total > 0 ? (float)kv.second / (float)total : 0.0f;
            r.text(verdictName(kv.first), rightX + 16, ly + 10, 10.5f, t.Muted, FW::Regular);
            r.fill(rightX + 76, ly + 4, rightW - 150, 6, t.Card3, 3);
            if (ratio > 0) {
                r.fill(rightX + 76, ly + 4, (rightW - 150) * ratio, 6,
                       verdictColor(t, kv.first), 3);
            }
            char n[24];
            snprintf(n, sizeof n, "%lld", (long long)kv.second);
            r.text(n, rightX + rightW - 16, ly + 10, 10.5f, t.Ink3, FW::Regular, Align::Right);
            ly += 21;
            shown++;
        }
        if (a.report.verdicts.empty()) {
            r.text("暂无判定数据", rightX + 16, vdY + 58, 11, t.Faint, FW::Regular);
        }
    }

    // 存储指标
    const float stY = vdY + vdH + 12;
    const float stH = trendY + trendH - stY;
    r.fill(rightX, stY, rightW, stH, t.Card, 12);
    r.stroke(rightX, stY, rightW, stH, t.Line, 12, 1);
    r.text("索引与存储", rightX + 16, stY + 26, 12, t.Ink2, FW::Medium);
    {
        struct KV {
            const char* k;
            std::string v;
        } rows[5] = {
            {"索引大小", fmtInt(a.report.dbMb) + " MB"},
            {"基线条目", fmtInt(a.report.baseline)},
            {"变更记录", fmtInt(a.report.changes)},
            {"已算哈希", fmtInt(a.report.hashCount) + " 个 / " + fmtSize((uint64_t)a.report.hashBytes)},
            {"数据位置", "<软件根>\\data\\index.db"},
        };
        float ly = stY + 44;
        for (int i = 0; i < 5; i++) {
            r.text(rows[i].k, rightX + 16, ly + 10, 10.5f, t.Faint, FW::Regular);
            r.textEllipsis(rows[i].v.c_str(), rightX + rightW - 16 - 170, ly + 10, 170, 10.5f,
                           t.Ink3, FW::Regular, Align::Right);
            ly += 24;
        }
        float bw = r.textWidth("立即回收内存", 10.5f, FW::Regular) + 26;
        bool hov = (a.st.mouseX >= rightX + 16 && a.st.mouseX < rightX + 16 + bw &&
                    a.st.mouseY >= ly && a.st.mouseY < ly + 24);
        drawBtnSecondary(r, rightX + 16, ly, bw, 24, "立即回收内存", hov);
        a.hit("report-reclaim", rightX + 16, ly, bw, 24, Act::ReclaimNow);
    }

    // 底部提示
    r.text("报表数据来自本地索引的实时聚合，不上传任何内容。", x0 + 18, layout::StatusY - 20,
           10.5f, t.Faint, FW::Regular);
}

} // namespace pt
