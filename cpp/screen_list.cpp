// 屏 05 列表页：侧栏「监控名单 / 判定规则 / 索引库」+ 归档，共用一套渲染
//
// 之前这三个入口只是跳到设置页的对应分组 —— 白名单条目和判定规则在界面上
// 根本看不见、也改不了。现在由 `pt_get_list_page(kind,...)` 提供真实数据：
//   kind 0 = 监控名单（watch_list）      行操作：移除
//   kind 1 = 判定规则（rules）           行操作：启用/停用、删除
//   kind 2 = 归档（verdict ∈ whitelist/noise/ignored）行操作：定位文件
//   kind 3 = 索引库统计（分页无意义）     页操作：立即回收
#include "app.h"
#include "i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pt {

namespace {

constexpr int kPageRows = 11;

struct KindMeta {
    const char* title;
    const char* subtitle;
    const char* empty;
};

KindMeta metaOf(int kind) {
    switch (kind) {
        case 1:
            return {"判定规则", "按匹配模式给变更打风险级别；停用的规则不参与判定",
                    "还没有判定规则。规则由黑名单/学习生成，也可以在设置里手动调整。"};
        case 2:
            return {"归档", "已确认、已忽略或判定为噪声的变更记录", "归档为空：暂时没有已处理的历史变更。"};
        case 3:
            return {"索引库", "本地 SQLite 索引的实时统计，全部数据在软件根 data\\ 下",
                    "索引尚未建立。"};
        default:
            return {"监控名单", "命中白名单的变更不再进入复核队列", "名单为空：在待复核页点「加入白名单」会出现在这里。"};
    }
}

std::string verdictLabel(const std::string& v) {
    if (v == "high") return "高危";
    if (v == "mid") return "提醒";
    if (v == "low") return "轻微";
    if (v == "whitelist") return "白名单";
    if (v == "noise") return "噪声";
    if (v == "ignored") return "已忽略";
    // 复核终态："确认正确"（用户明确认定这是正常变更）
    if (v == "confirmed") return "已确认";
    // 首轮建基线产生的条目：不是"变化"，只是"第一次被看到"
    if (v == "baseline") return "基线";
    return v.empty() ? "未判定" : v;
}

SkColor verdictColor(const Theme& t, const std::string& v) {
    if (v == "high") return t.Coral;
    if (v == "mid") return t.Amber;
    if (v == "whitelist") return t.Cyan;
    if (v == "noise" || v == "ignored") return t.Line3;
    if (v == "confirmed") return t.Lime;
    if (v == "baseline") return t.Line3;
    return t.Blue;
}

} // namespace

void drawList(App& a) {
    Renderer& r = a.r;
    const Theme& t = r.t();
    const KindMeta m = metaOf(a.st.listKind);

    const float x0 = layout::MainX;
    const float w0 = layout::W - x0 - 16;
    const float cardY = 108;
    const float cardH = layout::StatusY - cardY - 44;
    const float rowH = 52;

    // ── 标题区
    r.fill(x0, 58, w0, 44, t.Bg);
    r.text(m.title, x0 + 18, 84, 16, t.Ink, FW::Bold);
    r.text(m.subtitle, x0 + 18 + r.textWidth(m.title, 16, FW::Bold) + 14, 84, 11.5f, t.Muted,
           FW::Regular);

    // 右侧动作
    float rx = x0 + w0 - 18;
    if (a.st.listKind == 3) {
        float bw = r.textWidth("立即回收内存", 11, FW::Medium) + 26;
        rx -= bw;
        bool hov = (a.st.mouseX >= rx && a.st.mouseX < rx + bw && a.st.mouseY >= 66 &&
                    a.st.mouseY < 94);
        drawBtnSecondary(r, rx, 66, bw, 28, "立即回收内存", hov);
        a.hit("list-reclaim", rx, 66, bw, 28, Act::ReclaimNow);
        rx -= 10;
    }
    {
        float bw = r.textWidth("导出", 11, FW::Regular) + 26;
        rx -= bw;
        bool hov = (a.st.mouseX >= rx && a.st.mouseX < rx + bw && a.st.mouseY >= 66 &&
                    a.st.mouseY < 94);
        drawBtnSecondary(r, rx, 66, bw, 28, "导出", hov);
        a.hit("list-export", rx, 66, bw, 28, Act::Export);
    }

    // ── 列表卡
    r.fill(x0, cardY, w0, cardH, t.Card, 12);
    r.stroke(x0, cardY, w0, cardH, t.Line, 12, 1);

    const float ix = x0 + 14;
    const float iw = w0 - 28;
    float cy = cardY + 12;

    if (a.listRows.empty()) {
        float ex = x0 + w0 * 0.5f;
        r.circle(ex, cardY + cardH * 0.38f, 20, t.Card3);
        r.text(m.empty, ex, cardY + cardH * 0.38f + 42, 11.5f, t.Muted, FW::Regular, Align::Center);
        r.text("检索到的条目会实时出现在这里。", ex, cardY + cardH * 0.38f + 64, 11, t.Faint,
               FW::Regular, Align::Center);
    }

    for (size_t i = 0; i < a.listRows.size() && i < (size_t)kPageRows; i++) {
        const ListRowUI& row = a.listRows[i];
        const float ry = cy;
        const bool hov = (a.st.mouseX >= x0 + 8 && a.st.mouseX < x0 + w0 - 8 &&
                          a.st.mouseY >= ry && a.st.mouseY < ry + rowH);
        if (hov) r.fill(x0 + 8, ry, w0 - 16, rowH - 2, t.Hover, 8);
        r.hline(x0 + 14, ry + rowH - 1, w0 - 28, t.Divider45);

        // 主文本 + 次文本
        r.textEllipsis(row.a.c_str(), ix, ry + 22, iw - 260, 12.5f, t.Ink, FW::Medium);
        if (!row.b.empty() && a.st.listKind != 3) {
            r.textEllipsis(row.b.c_str(), ix, ry + 40, iw - 260, 10.5f, t.Faint, FW::Regular);
        }

        // 右侧
        float ax = x0 + w0 - 18;

        if (a.st.listKind == 0) {
            // 名单：时间 + 移除
            if (!row.c.empty()) {
                r.text(fmtTime((int64_t)atoll(row.c.c_str())).c_str(), ax - 84, ry + 30, 10.5f,
                       t.Faint, FW::Regular, Align::Right);
            }
            float bw = 52;
            bool bhov = (a.st.mouseX >= ax - bw && a.st.mouseX < ax && a.st.mouseY >= ry + 14 &&
                         a.st.mouseY < ry + 38);
            drawBtnQuiet(r, ax - bw, ry + 14, bw, 24, "移除", bhov);
            char sarg[16];
            snprintf(sarg, sizeof sarg, "0:1");
            a.hit("list-del-watch", ax - bw, ry + 14, bw, 24, Act::ListAction, row.id, sarg);
        } else if (a.st.listKind == 1) {
            // 规则：判定标签 + 开关 + 删除
            if (!row.b.empty()) {
                drawTag(r, ax - 152, ry + 16, verdictLabel(row.b).c_str(), t.Card3,
                        verdictColor(t, row.b), 40);
            }
            float sw = 34;
            drawSwitch(r, ax - sw, ry + 14, row.enabled == 1, false);
            a.hit("list-rule-toggle", ax - sw - 4, ry + 10, sw + 8, 30, Act::ListAction, row.id,
                  row.enabled == 1 ? "1:0" : "1:1");
            float bw = 44;
            bool bhov = (a.st.mouseX >= ax - sw - 12 - bw && a.st.mouseX < ax - sw - 12 &&
                         a.st.mouseY >= ry + 14 && a.st.mouseY < ry + 38);
            drawBtnQuiet(r, ax - sw - 12 - bw, ry + 14, bw, 24, "删除", bhov);
            a.hit("list-del-rule", ax - sw - 12 - bw, ry + 14, bw, 24, Act::ListAction, row.id,
                  "1:2");
        } else if (a.st.listKind == 2) {
            // 归档：判定 + 移除 + 定位
            //
            // 「移除」是 2026-11-22 新增：归档页以前只能定位，用户看到一条
            // 不想再留的记录没有任何办法处理。移除 = 把 verdict 置为 ignored
            // 并从归档视图隐藏（不删 changes 记录，保留审计线索）。
            if (!row.b.empty()) {
                drawTag(r, ax - 216, ry + 16, verdictLabel(row.b).c_str(), t.Card3,
                        verdictColor(t, row.b), 40);
            }
            if (!row.c.empty()) {
                r.text(fmtTime((int64_t)atoll(row.c.c_str())).c_str(), ax - 120, ry + 30, 10.5f,
                       t.Faint, FW::Regular, Align::Right);
            }
            float bw = 52;
            {
                bool bhov = (a.st.mouseX >= ax - 120 && a.st.mouseX < ax - 68 &&
                             a.st.mouseY >= ry + 14 && a.st.mouseY < ry + 38);
                drawBtnQuiet(r, ax - 120, ry + 14, bw, 24, "定位", bhov);
                a.hit("list-locate", ax - 120, ry + 14, bw, 24, Act::Locate, 0, row.a);
            }
            {
                float rx2 = ax - 60;
                bool rhov = (a.st.mouseX >= rx2 && a.st.mouseX < rx2 + bw &&
                             a.st.mouseY >= ry + 14 && a.st.mouseY < ry + 38);
                drawBtnQuiet(r, rx2, ry + 14, bw, 24, "移除", rhov);
                char sarg[16];
                snprintf(sarg, sizeof sarg, "2:1");
                a.hit("list-remove-archive", rx2, ry + 14, bw, 24, Act::ListAction, row.id, sarg);
            }
        } else {
            // 索引库统计：值右对齐
            r.text(row.b.c_str(), ax, ry + 30, 12, t.Ink2, FW::Medium, Align::Right);
        }

        cy += rowH;
    }

    // ── 分页 / 计数
    const float fy = layout::StatusY - 32;
    if (a.st.listKind != 3) {
        char buf[96];
        int64_t from = a.listRows.empty() ? 0 : (int64_t)a.st.listOffset + 1;
        int64_t to = (int64_t)a.st.listOffset + (int64_t)a.listRows.size();
        snprintf(buf, sizeof buf, i18n::translate("共 %lld 条 · 第 %lld-%lld 条").c_str(), (long long)a.listTotal,
                 (long long)from, (long long)to);
        r.text(buf, x0 + 18, fy + 12, 10.5f, t.Muted, FW::Regular);

        float bw = 56;
        float bx = x0 + w0 - 18;
        bool prevOk = a.st.listOffset > 0;
        bool nextOk = (int64_t)a.st.listOffset + kPageRows < a.listTotal;
        if (nextOk) {
            bx -= bw;
            bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= fy &&
                        a.st.mouseY < fy + 24);
            drawBtnSecondary(r, bx, fy, bw, 24, "下一页", hov);
            a.hit("list-next", bx, fy, bw, 24, Act::ListPage, 1);
            bx -= 8;
        }
        if (prevOk) {
            bx -= bw;
            bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= fy &&
                        a.st.mouseY < fy + 24);
            drawBtnSecondary(r, bx, fy, bw, 24, "上一页", hov);
            a.hit("list-prev", bx, fy, bw, 24, Act::ListPage, -1);
        }
    } else {
        r.text("数据全部落在软件根，卸载 = 删目录；回收只压缩内存与缓存，不删记录。", x0 + 18,
               fy + 12, 10.5f, t.Faint, FW::Regular);
    }
}

} // namespace pt
