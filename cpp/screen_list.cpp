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

// 前置声明：drawList 末尾要调它，定义在文件后面
void drawAddDialog(App& a);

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
    // 「添加」：监控名单和判定规则都支持（归档/索引库没有可添加的东西）
    if (a.st.listKind == 0 || a.st.listKind == 1) {
        const float bw = r.textWidth("添加", 11, FW::Medium) + 26;
        rx -= bw;
        const bool hov = (a.st.mouseX >= rx && a.st.mouseX < rx + bw && a.st.mouseY >= 66 &&
                          a.st.mouseY < 94);
        // 主操作按钮用绿色实底，和「导出」的次级样式区分开
        r.fill(rx, 66, bw, 28, hov ? t.Lime2 : t.Lime, 5);
        r.text("添加", rx + bw * 0.5f, 86, 11, r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF,
               FW::Medium, Align::Center);
        a.hit("list-add", rx, 66, bw, 28, Act::AddOpen, a.st.listKind);
        // 「测试」：只对判定规则页显示 —— 写规则时最需要"试试看会判成什么"
        if (a.st.listKind == 1) {
            const float tw2 = r.textWidth("测试", 11, FW::Regular) + 26;
            rx -= tw2;
            const bool thov = (a.st.mouseX >= rx && a.st.mouseX < rx + tw2 &&
                              a.st.mouseY >= 66 && a.st.mouseY < 94);
            drawBtnSecondary(r, rx, 66, tw2, 28, "测试", thov);
            a.hit("list-test", rx, 66, tw2, 28, Act::AddTest);
        }
        rx -= 10;
    }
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
            float bw = 44;
            bool bhov = (a.st.mouseX >= ax - bw && a.st.mouseX < ax && a.st.mouseY >= ry + 14 &&
                         a.st.mouseY < ry + 38);
            drawBtnQuiet(r, ax - bw, ry + 14, bw, 24, "删除", bhov);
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
            float bw = 44;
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

    // 弹层必须画在列表之后（盖住所有列表内容）
    drawAddDialog(a);
}

// ════════════════════════════════════════════════
// 「添加」弹层
// ════════════════════════════════════════════════
//
// 自绘 modal。为什么不用系统对话框：Win32 没有 InputBox，而且规则需要
// "输入匹配模式 + 选风险等级"两步，用文件对话框反而拼不出来。
//
// 交互：Esc / 「取消」关闭；回车 / 「确定」提交；等级三个小按钮切换。
// 输入复用 handleTextChar 那条路径（弹层打开时 onKey 优先喂给它）。
void drawAddDialog(App& a) {
    if (!a.st.addDlgOpen) return;
    Renderer& r = a.r;
    const Theme& t = r.t();

    // 半透明遮罩：压暗底层，明确"现在只能操作这个弹层"
    r.fill(0, 0, layout::W, layout::H, SkColorSetA(t.dark ? 0xFF000000u : 0xFF0E1A12u, 96));

    // 高度：测试模式要显示命中列表，给到 400
    const float dw = 520;
    const float dh = (a.st.addDlgKind == 2) ? 400.0f
                     : (a.st.addDlgKind == 1) ? 250.0f
                     : (a.st.addDlgKind >= 3) ? 210.0f
                                              : 196.0f;
    const float dx = (layout::W - dw) * 0.5f;
    const float dy = (layout::H - dh) * 0.45f;

    r.fill(dx, dy, dw, dh, t.Card, 12);
    r.stroke(dx, dy, dw, dh, t.Line3, 12, 1);

    const float px = dx + 24;
    const float pw = dw - 48;
    float cy = dy + 24;

    // 标题与说明：三种模式（0 名单 / 1 规则 / 2 测试）
    const char* title = (a.st.addDlgKind == 0)   ? "添加到监控名单"
                        : (a.st.addDlgKind == 1) ? "添加判定规则"
                        : (a.st.addDlgKind == 2) ? "测试判定规则"
                        : (a.st.addDlgKind == 3) ? "添加扫描根"
                                                 : "添加排除路径";
    r.text(title, px, cy, 15, t.Ink, FW::Bold);
    cy += 26;
    const char* hint =
        (a.st.addDlgKind == 0)
            ? "填一个文件或目录路径，命中的变更会被标记为重点。"
            : (a.st.addDlgKind == 1)
                  ? "填一个匹配模式（支持 * 通配），命中后按所选等级判定。"
                  : (a.st.addDlgKind == 2)
                        ? "填一个完整路径，看它会命中哪些规则、最终判定成什么等级。"
                        : (a.st.addDlgKind == 3)
                              ? "填要监控的目录绝对路径（如 D:\\Data），加进扫描根列表。"
                              : "填要排除的目录绝对路径，加进排除列表后不再扫描。";
    r.text(hint, px, cy, 11, t.Muted, FW::Regular);
    cy += 24;

    // 输入框
    const float fh = 36;
    const bool fhov = (a.st.mouseX >= px && a.st.mouseX < px + pw && a.st.mouseY >= cy &&
                       a.st.mouseY < cy + fh);
    r.fill(px, cy, pw, fh, t.Sunken, 6);
    // 弹层里输入框是唯一焦点，边框恒为激活色（不用 hover 才变色）
    r.stroke(px, cy, pw, fh, t.Lime, 6, 1);
    {
        const std::string& s = a.st.addDlgBuf;
        if (s.empty()) {
            const char* ph = (a.st.addDlgKind == 0) ? "C:\\Users\\...\\某个文件或目录"
                                                    : "C:\\Windows\\Temp\\*";
            r.textEllipsis(ph, px + 12, cy + 23, pw - 24, 12, t.Faint, FW::Regular);
        } else {
            r.textEllipsis(s.c_str(), px + 12, cy + 23, pw - 24, 12, t.Ink, FW::Regular);
        }
        // ── 插入光标：**空输入时也要画** ──────────────────────────
        // 之前这段写在 else（有文字）分支里，弹层刚打开时只有一个灰色
        // 占位符、没有任何"可以打字了"的提示 —— 用户看不出输入框是活的。
        {
            const int caret = std::clamp(a.st.addDlgCaret, 0, (int)s.size());
            const std::string pre = s.substr(0, (size_t)caret);
            float cx = px + 12 + r.textWidth(pre.c_str(), 12, FW::Regular);
            if (cx > px + pw - 12) cx = px + pw - 12;
            // 记给 IME 定位：弹层输入框的光标位置
            a.st.caretX = cx;
            a.st.caretY = cy + 9;
            a.st.caretH = fh - 18;
            a.st.caretValid = true;
            if (((GetTickCount() / 450) & 1) == 0)
                r.fill(cx, cy + 9, 1.5f, fh - 18, t.Ink, 1);
        }
        // 点输入框 = 聚焦到末尾（弹层里没有多框切换，直接给末尾最省事）
        a.hit("add-dlg-input", px, cy, pw, fh, Act::None);
    }
    cy += fh + 16;

    // 等级选择（只有「添加规则」需要；测试模式显示结果）
    if (a.st.addDlgKind == 2 && a.st.testHasResult) {
        // ── 测试结果 ──
        // 先给结论（大字 + 颜色），再列命中明细，最后列辅助判定。
        // 用户最想知道的是"判成什么"，所以结论放最上面。
        const char* vtxt = a.st.testVerdict == "high"   ? "高危"
                           : a.st.testVerdict == "mid"  ? "提醒"
                           : a.st.testVerdict == "low"  ? "轻微"
                                                       : "未知";
        SkColor vc = a.st.testVerdict == "high"   ? t.CoralText
                     : a.st.testVerdict == "mid"  ? t.AmberText
                                                  : t.BlueText;
        SkColor vbg = a.st.testVerdict == "high"   ? t.CoralBg
                      : a.st.testVerdict == "mid"  ? t.AmberBg
                                                   : t.BlueBg;

        r.fill(px, cy, pw, 30, vbg, 6);
        r.text("判定结果", px + 10, cy + 20, 10, t.Muted, FW::Regular);
        r.text(vtxt, px + pw - 10, cy + 21, 13, vc, FW::Bold, Align::Right);
        cy += 38;

        // 命中规则明细
        r.text("命中规则", px, cy + 10, 10, t.Faint, FW::Bold, Align::Left, 1.4f);
        cy += 20;
        if (a.st.testHits.empty()) {
            r.text("没有命中任何规则（按默认 low 处理）", px + 4, cy + 11, 10.5f, t.Faint,
                   FW::Regular);
            cy += 20;
        } else {
            const int nshow = std::min<int>((int)a.st.testHits.size(), 6);
            for (int i = 0; i < nshow; i++) {
                const auto& h = a.st.testHits[(size_t)i];
                // 生效的那条高亮，其余淡化 —— 一眼看出"最后是谁赢了"
                const bool win = (h.id == a.st.testRuleId);
                r.fill(px, cy, pw, 20, win ? t.LimeBg : t.Sunken, 4);
                char idtxt[24];
                snprintf(idtxt, sizeof idtxt, "#%lld", (long long)h.id);
                r.text(idtxt, px + 8, cy + 14, 9.5f, t.Faint, FW::Regular);
                r.textEllipsis(h.pattern.c_str(), px + 48, cy + 14, pw - 130, 10.5f,
                               win ? t.Ink : t.Ink3, win ? FW::Medium : FW::Regular);
                const char* lv = h.verdict == "high"   ? "高危"
                                 : h.verdict == "mid"  ? "提醒"
                                                       : "轻微";
                r.text(lv, px + pw - 8, cy + 14, 10, win ? t.LimeInk : t.Muted,
                       win ? FW::Bold : FW::Regular, Align::Right);
                cy += 22;
            }
            if ((int)a.st.testHits.size() > nshow) {
                char more[48];
                snprintf(more, sizeof more, "…还有 %d 条",
                         (int)a.st.testHits.size() - nshow);
                r.text(more, px + 48, cy + 12, 9.5f, t.Faint, FW::Regular);
                cy += 16;
            }
        }

        // 辅助判定：这三项会额外抬等级，用户常常忽略
        cy += 6;
        r.text("辅助判定", px, cy + 10, 10, t.Faint, FW::Bold, Align::Left, 1.4f);
        cy += 18;
        {
            char line[160];
            snprintf(line, sizeof line, "黑名单 %s   高危扩展名 %s   系统目录 %s",
                     a.st.testBlacklist ? "命中" : "未命中",
                     a.st.testHighExt ? "命中" : "未命中",
                     a.st.testCatalog ? "是" : "否");
            r.text(line, px + 4, cy + 11, 10.5f, t.Ink3, FW::Regular);
            cy += 18;
        }
    }

    if (a.st.addDlgKind == 1) {
        r.text("风险等级", px, cy + 4, 11, t.Muted, FW::Regular);
        const float lx0 = px + 70;
        static const char* kLv[] = {"高危", "提醒", "轻微"};
        static const char* kLvVal[] = {"high", "mid", "low"};
        float lx = lx0;
        for (int i = 0; i < 3; i++) {
            const float bw = r.textWidth(kLv[i], 11, FW::Medium) + 26;
            const bool on = (a.st.addDlgLevel == i);
            const bool hov = (a.st.mouseX >= lx && a.st.mouseX < lx + bw &&
                              a.st.mouseY >= cy - 4 && a.st.mouseY < cy + 26);
            SkColor bg = on ? t.LimeBg : (hov ? t.Hover : t.Sunken);
            SkColor fg = on ? t.LimeInk : t.Ink3;
            r.fill(lx, cy - 4, bw, 30, bg, 6);
            if (on) r.stroke(lx, cy - 4, bw, 30, t.LimeLine, 6, 1);
            r.text(kLv[i], lx + bw * 0.5f, cy + 16, 11, fg, on ? FW::Medium : FW::Regular,
                   Align::Center);
            a.hit("add-dlg-lv", lx, cy - 4, bw, 30, Act::AddLevel, i);
            lx += bw + 8;
        }
        (void)kLvVal;
        cy += 40;
    }

    // 错误提示
    if (!a.st.addDlgErr.empty()) {
        r.textEllipsis(a.st.addDlgErr.c_str(), px, cy + 2, pw, 11, t.Coral, FW::Regular);
    }

    // 底部按钮（右对齐）
    const float byy = dy + dh - 22 - 32;
    float bx = dx + dw - 24;
    {
        const float bw = r.textWidth("确定", 11.5f, FW::Medium) + 34;
        bx -= bw;
        const bool hov = (a.st.mouseX >= bx && a.st.mouseX < bx + bw && a.st.mouseY >= byy &&
                          a.st.mouseY < byy + 32);
        r.fill(bx, byy, bw, 32, hov ? t.Lime2 : t.Lime, 6);
        r.text("确定", bx + bw * 0.5f, byy + 21, 11.5f,
               r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF, FW::Medium, Align::Center);
        a.hit("add-dlg-ok", bx, byy, bw, 32, Act::AddSubmit);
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
        a.hit("add-dlg-cancel", bx, byy, bw, 32, Act::AddCancel);
    }
}

} // namespace pt
