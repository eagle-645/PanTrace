// 主题令牌（《原生实现规格》§4）
#pragma once
#include <algorithm>
#include <cstdint>

// 注意：这里**不能**写 `struct SkColor;`。
// Skia 的 SkColor 是 `typedef uint32_t SkColor`（见 include/core/SkColor.h），
// 前置声明一个同名 struct 会让后续 include 报
//   C2371: "SkColor": 重定义；不同的基类型
// 本文件只用 uint32_t，不需要任何 Skia 类型。

namespace pt {

// 颜色：0xAARRGGBB（Skia 用 kBGRA on little-endian，用 SkColorSetARGB 构造）
using Color = uint32_t;

struct Theme {
    bool dark;

    Color Bg, Sunken, Side, Card, Card2, Card3;
    /// 列表区专用底色：设计稿是 #F9FAFA，比 Card 略灰，避免大面积纯白刺眼
    Color ListBg;
    Color Line, Line2, Line3;
    Color Ink, Ink2, Ink3, Muted, Faint;
    Color Lime, Lime2, LimeInk, LimeBg, LimeLine, LimeMuted;
    Color Halo, OnLimeTint, Active;
    Color HiCard, HiLine;
    Color Coral, CoralBg, CoralText, CoralTextStrong, CoralDim, OnCoral;
    Color Blue, BlueBg, BlueText, OnBlue;
    Color Cyan, CyanBg, CyanText, OnCyan;
    Color Amber, AmberBg, AmberText, OnAmber;
    Color Violet, VioletBg, VioletText;
    Color WarnTint, WarnText;
    Color Hover, Divider45;
    int glowRadius;
    // 系统高对比度是否生效（由 applyHighContrast 置位）。
    bool highContrast = false;
};

inline Color rgb(uint8_t r, uint8_t g, uint8_t b) {
    return (0xFFu << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
}
inline Color rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
}
inline Color hex(uint32_t v, uint8_t a = 0xFF) {
    return (uint32_t(a) << 24) | (v & 0x00FFFFFFu);
}

// ── 深色（提亮版）
inline Theme makeDark() {
    Theme t{};
    t.dark = true;
    t.Bg = hex(0x0D1116);
    t.Sunken = hex(0x0A0E13);
    t.Side = hex(0x11161D);
    t.Card = hex(0x181E27);
    t.Card2 = hex(0x1D242F);
    t.Card3 = hex(0x242D39);
    t.ListBg = hex(0x181E27);
    t.Line = hex(0x2C3744);
    t.Line2 = hex(0x212A35);
    t.Line3 = hex(0x384554);
    t.Ink = hex(0xF2F6FA);
    t.Ink2 = hex(0xC4D0DC);
    t.Ink3 = hex(0x9AA8B6);
    t.Muted = hex(0x7C8B9A);
    t.Faint = hex(0x5E6B79);
    t.Lime = hex(0xB6F59A);
    t.Lime2 = hex(0x9DE67F);
    t.LimeInk = hex(0xD2FFB6);
    t.LimeBg = hex(0x1E3016);
    t.LimeLine = rgba(182, 245, 154, 140);
    t.LimeMuted = hex(0x8FCB70);
    t.Halo = rgba(182, 245, 154, 71);
    t.OnLimeTint = rgba(182, 245, 154, 56);
    t.Active = rgba(182, 245, 154, 33);
    t.HiCard = hex(0x141B14);
    t.HiLine = rgba(182, 245, 154, 128);
    t.Coral = hex(0xFF6257);
    t.CoralBg = hex(0x2B1512);
    t.CoralText = hex(0xFF9A91);
    t.CoralTextStrong = hex(0xFFB0A8);
    t.CoralDim = hex(0xC4807A);
    t.OnCoral = hex(0x1A0605);
    t.Blue = hex(0x5B9CF8);
    t.BlueBg = hex(0x141D33);
    t.BlueText = hex(0x9CC0FF);
    t.OnBlue = hex(0x081428);
    t.Cyan = hex(0x48D6C0);
    t.CyanBg = hex(0x0E2A27);
    t.CyanText = hex(0x9AE8DB);
    t.OnCyan = hex(0x04211C);
    t.Amber = hex(0xF0B14C);
    t.AmberBg = hex(0x2A2012);
    t.AmberText = hex(0xF7CE86);
    t.OnAmber = hex(0x1F1608);
    t.Violet = hex(0xA78BFA);
    t.VioletBg = hex(0x1E1B2E);
    t.VioletText = hex(0xB8A4FF);
    t.WarnTint = hex(0x2A1613);
    t.WarnText = hex(0xFFB3AB);
    t.Hover = rgba(255, 255, 255, 12);
    t.Divider45 = rgba(56, 69, 84, 115);
    t.glowRadius = 8;
    return t;
}

// ── 明亮
inline Theme makeLight() {
    Theme t{};
    t.dark = false;
    t.Bg = hex(0xF7F8FA);
    t.Sunken = hex(0xF0F2F5);
    t.Side = hex(0xFBFCFD);
    t.Card = hex(0xFFFFFF);
    t.Card2 = hex(0xF4F6F8);
    t.Card3 = hex(0xE8ECF1);
    t.ListBg = hex(0xF9FAFA);
    t.Line = hex(0xDDE3EA);
    t.Line2 = hex(0xE9EDF2);
    t.Line3 = hex(0xC9D2DC);
    t.Ink = hex(0x12171E);
    t.Ink2 = hex(0x39434F);
    t.Ink3 = hex(0x5E6A78);
    t.Muted = hex(0x7A8694);
    t.Faint = hex(0x98A3B0);
    t.Lime = hex(0x7CC576);
    t.Lime2 = hex(0x68A863);
    t.LimeInk = hex(0x356B33);
    t.LimeBg = hex(0xEAF6E6);
    t.LimeLine = hex(0xAFD6A5);
    t.LimeMuted = hex(0x4E7849);
    t.Halo = rgba(104, 168, 99, 77);
    t.OnLimeTint = rgba(124, 197, 118, 56);
    t.Active = rgba(124, 197, 118, 71);
    t.HiCard = hex(0xF2FAEF);
    t.HiLine = rgba(104, 168, 99, 128);
    t.Coral = hex(0xD93A2B);
    t.CoralBg = hex(0xFBE6E3);
    t.CoralText = hex(0xB7281B);
    t.CoralTextStrong = hex(0x9E2A1E);
    t.CoralDim = hex(0xB07168);
    t.OnCoral = hex(0xFFFFFF);
    t.Blue = hex(0x2E6BD6);
    t.BlueBg = hex(0xE4EAFB);
    t.BlueText = hex(0x1F4FA8);
    t.OnBlue = hex(0xFFFFFF);
    t.Cyan = hex(0x0F9B85);
    t.CyanBg = hex(0xDCF3EE);
    t.CyanText = hex(0x0B7A69);
    t.OnCyan = hex(0xFFFFFF);
    t.Amber = hex(0xB87914);
    t.AmberBg = hex(0xFAEFD9);
    t.AmberText = hex(0x8A5A0C);
    t.OnAmber = hex(0x3D2603);
    t.Violet = hex(0x6B4FD6);
    t.VioletBg = hex(0xEFEBFB);
    t.VioletText = hex(0x5B41C4);
    t.WarnTint = hex(0xFDF1EF);
    t.WarnText = hex(0x9E2A1E);
    t.Hover = rgba(0, 0, 0, 8);
    t.Divider45 = rgba(201, 210, 220, 115);
    t.glowRadius = 0;
    return t;
}

// ── 圆角阶梯
// ── 皮肤（同一套令牌，只换色板；名字给 UI 显示用）
enum class Skin { Light = 0, Dark = 1, Navy = 2, Sand = 3, System = 4 };

inline const char* skinName(Skin s) {
    switch (s) {
        case Skin::Dark: return "暗黑";
        case Skin::Navy: return "深蓝";
        case Skin::Sand: return "暖沙";
        case Skin::System: return "跟随系统";
        default: return "明亮";
    }
}
inline int skinCount() { return 5; }
inline Skin skinAt(int i) {
    switch (i) {
        case 1: return Skin::Dark;
        case 2: return Skin::Navy;
        case 3: return Skin::Sand;
        case 4: return Skin::System;
        default: return Skin::Light;
    }
}
inline bool skinIsDark(Skin s) { return s == Skin::Dark || s == Skin::Navy; }

// 跟随系统：不是独立的色板，而是把系统深浅解析成 Light / Dark 两个具体皮肤。
// osDark 由 App 从注册表读出后传进来，主题层不碰 Win32。
inline Skin resolveSkin(Skin s, bool osDark) {
    if (s != Skin::System) return s;
    return osDark ? Skin::Dark : Skin::Light;
}

// 深蓝：深色基底 + 冷调偏移（面板偏靛、强调偏青蓝）
inline Theme makeNavy() {
    Theme t = makeDark();
    t.Bg = hex(0x0B1220);
    t.Sunken = hex(0x080E19);
    t.Side = hex(0x0E1726);
    t.Card = hex(0x141F31);
    t.Card2 = hex(0x19263A);
    t.Card3 = hex(0x213049);
    t.ListBg = hex(0x141F31);
    t.Line = hex(0x27374F);
    t.Line2 = hex(0x1C2A3E);
    t.Line3 = hex(0x33465F);
    t.Ink = hex(0xEEF4FB);
    t.Ink2 = hex(0xBACBE0);
    t.Ink3 = hex(0x94A8C0);
    t.Muted = hex(0x7688A0);
    t.Faint = hex(0x5A6B80);
    t.Lime = hex(0x64D9C4);      // 强调改青
    t.Lime2 = hex(0x4CC4AE);
    t.LimeInk = hex(0xA8F0E3);
    t.LimeBg = hex(0x112E2B);
    t.LimeLine = rgba(100, 217, 196, 140);
    t.LimeMuted = hex(0x6FBDAF);
    t.Halo = rgba(100, 217, 196, 71);
    t.OnLimeTint = rgba(100, 217, 196, 56);
    t.Active = rgba(100, 217, 196, 33);
    t.HiCard = hex(0x122A2C);
    t.HiLine = rgba(100, 217, 196, 128);
    t.Coral = hex(0xFF6B5E);
    return t;
}

// 暖沙：浅色基底 + 米黄纸感（面板偏暖、文字偏棕）
inline Theme makeSand() {
    Theme t = makeLight();
    t.Bg = hex(0xF6F1E7);
    t.Sunken = hex(0xEFE8DA);
    t.Side = hex(0xFBF7EF);
    t.Card = hex(0xFFFDF8);
    t.Card2 = hex(0xF3ECDF);
    t.Card3 = hex(0xE8DFCE);
    t.ListBg = hex(0xFBF8F0);
    t.Line = hex(0xDFD5C2);
    t.Line2 = hex(0xEAE1D1);
    t.Line3 = hex(0xCEC2AC);
    t.Ink = hex(0x2B2318);
    t.Ink2 = hex(0x4E4333);
    t.Ink3 = hex(0x6E6250);
    t.Muted = hex(0x877A66);
    t.Faint = hex(0xA2957F);
    t.Lime = hex(0x6F9E5A);
    t.Lime2 = hex(0x5C8449);
    t.LimeInk = hex(0x3D5F2F);
    t.LimeBg = hex(0xEAF1E1);
    t.LimeLine = hex(0xB7CCAA);
    t.LimeMuted = hex(0x557441);
    t.Halo = rgba(92, 132, 73, 77);
    t.OnLimeTint = rgba(111, 158, 90, 56);
    t.Active = rgba(111, 158, 90, 71);
    t.HiCard = hex(0xF3F7EC);
    t.HiLine = rgba(92, 132, 73, 128);
    t.Coral = hex(0xC2452F);
    t.Blue = hex(0x3A6DA8);
    t.BlueBg = hex(0xE6EDF5);
    t.BlueText = hex(0x27507F);
    return t;
}

// 高对比度增强：把分隔线/次要文字往主文字方向推。
// 不去替换整套配色 —— 那会和系统里其它应用观感断裂，也会让既有设计稿失真。
// 目标只是"看得清"，不是"变成另一个程序"。
inline Theme applyHighContrast(Theme t) {
    t.highContrast = true;
    auto push = [](Color c, Color toward, float k) {
        auto mix = [&](int sh) {
            const int a = (int)((c >> sh) & 0xFF);
            const int b = (int)((toward >> sh) & 0xFF);
            int v = a + (int)((b - a) * k);
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            return (Color)(unsigned)v;
        };
        return (Color)((mix(24) << 24) | (mix(16) << 16) | (mix(8) << 8) | mix(0));
    };
    const Color anchor = t.Ink;
    t.Line = push(t.Line, anchor, 0.45f);
    t.Line2 = push(t.Line2, anchor, 0.45f);
    t.Line3 = push(t.Line3, anchor, 0.35f);
    t.Faint = push(t.Faint, anchor, 0.40f);
    t.Muted = push(t.Muted, anchor, 0.40f);
    return t;
}

inline Theme makeSkin(Skin s, bool highContrast = false) {
    Theme t;
    switch (s) {
        case Skin::Dark: t = makeDark(); break;
        case Skin::Navy: t = makeNavy(); break;
        case Skin::Sand: t = makeSand(); break;
        default: t = makeLight(); break;
    }
    if (highContrast) t = applyHighContrast(t);
    return t;
}

namespace radius {
constexpr float Micro = 3.0f;
constexpr float Chip = 4.0f;
constexpr float Control = 5.0f;
constexpr float Panel = 6.0f;
constexpr float Field = 7.0f;
constexpr float Block = 8.0f;
constexpr float Mark = 9.0f;
constexpr float Card = 12.0f;
} // namespace radius

// ── 布局（设计基准 1440×900，运行期随窗口尺寸变化）
//
// 【为什么 W/H 不是 constexpr】
// 以前整份 UI 画在固定的 1440×900 逻辑坐标里，窗口变了只是
// `fit_ = min(pxW/1440, pxH/900)` 整体等比缩放 + 居中。于是把窗口拉宽
// 只会让两边多出黑边、拉高只是上下留白，控件尺寸一点没变 —— 用户点名的
// 「横向/纵向拉伸界面没跟随」。现在 W/H 是运行期真实逻辑尺寸（客户区像素
// ÷ DPI 缩放），各分区宽度/高度由 recalc() 推导，窗口一变就重新排布。
namespace layout {
constexpr float DW = 1440.0f;   // 设计基准宽（仅用于注释/夹取下限参考）
constexpr float DH = 900.0f;

// 运行期真实逻辑尺寸（由 Renderer::applyClientSize → setSize 更新）
inline float W = DW;
inline float H = DH;

// ── 可拖动宽度（C++17 inline 变量：仍是头文件单例，但运行期可改）
inline float SideW = 216.0f;      // 侧栏宽，拖动范围 180..320
inline float InspW = 372.0f;      // 检查器宽，拖动范围 300..520

// 以下由 recalc() 推导，不要手写
inline float MainX = 216.0f;
inline float MainW = 852.0f;
inline float InspX = 1068.0f;

constexpr float SideMin = 180.0f, SideMax = 340.0f;
constexpr float InspMin = 300.0f, InspMax = 560.0f;

constexpr float TopH = 58.0f;
constexpr float MetricH = 93.0f;
constexpr float ToolsH = 42.0f;
constexpr float ListY = 193.0f;   // ★ 已修正：原规格误写 286
constexpr float StatusH = 28.0f;

// 以下三个随窗口高度变化
inline float ListH = 679.0f;
inline float StatusY = 872.0f;

// 屏 02
constexpr float AheadH = 38.0f;
constexpr float RevCardH = 113.0f;
constexpr float RevCardGap = 6.0f;
inline float PanelW = 372.0f;   // 与检查器同宽（屏 02 右栏）

// 屏 03
constexpr float SetNavW = 196.0f;
inline float SetMainW = 908.0f;   // 运行期 = W - MainX - SetNavW - 16
constexpr float SRowH = 57.0f;

// 窗口下限。
//
// 这个界面是「侧栏 216 + 主区 + 检查器 372」三栏结构，主区里还要放
// 4 张指标卡、5 段筛选条、2 个下拉。实测主区低于 ~560 逻辑像素时
// 筛选条和下拉就会互相压字，所以下限取 1180×700：
//   1180 - 216 - 372 = 592 主区，刚好够排。
// 以前没有下限（也没有 WM_GETMINMAXINFO），能拖到 200×100 整个界面崩掉。
constexpr float MinW = 1180.0f;
constexpr float MinH = 700.0f;

/// 按当前逻辑尺寸重算所有派生量。窗口尺寸变化、拖动分隔条后都必须调用。
inline void recalc() {
    // 1) 宽度：侧栏 + 主区 + 检查器
    //
    // 主区保底 520 逻辑像素 —— 小于这个宽度时，工具条的筛选分段（5 段）
    // 加上"判定/全部时间"两个下拉就已经排不下了（实测 452px 时开始重叠）。
    const float mainFloor = (W < 1200.0f) ? 520.0f : 420.0f;
    SideW = std::clamp(SideW, SideMin, std::min(SideMax, std::max(SideMin, W * 0.34f)));
    InspW = std::clamp(InspW, InspMin, std::min(InspMax, std::max(InspMin, W * 0.34f)));
    if (SideW + InspW + mainFloor > W) {
        // 窗口太窄：先压检查器到下限，再压侧栏
        InspW = std::max(InspMin, W - SideW - mainFloor);
        if (SideW + InspW + mainFloor > W)
            SideW = std::max(SideMin, W - InspW - mainFloor);
    }
    MainX = SideW;
    InspX = W - InspW;
    MainW = InspX - MainX;
    if (MainW < 360.0f) {          // 主区保底，避免拖到 0
        MainW = 360.0f;
        InspX = MainX + MainW;
        InspW = std::max(0.0f, W - InspX);
    }
    PanelW = InspW;

    // 2) 高度：状态栏钉在底部，列表吃掉剩余空间
    StatusY = H - StatusH;
    ListH = std::max(160.0f, StatusY - ListY);

    // 3) 屏 03 主区：从设置导航右边一直撑到窗口右缘
    SetMainW = std::max(520.0f, W - MainX - SetNavW - 16.0f);
}

/// 设置逻辑尺寸（客户区像素 ÷ DPI 缩放后）。会同时触发 recalc()。
inline void setSize(float w, float h) {
    // 这里不做「最小尺寸」夹取：窗口最小尺寸由 WM_GETMINMAXINFO（MinW/MinH）
    // 保证，渲染层如果偷偷放大，画布反而装不下。只防 0 和负数。
    W = std::max(320.0f, w);
    H = std::max(240.0f, h);
    recalc();
}
} // namespace layout

} // namespace pt
