// 交互动效内核：固定大小的动画池 + 解析式缓动 + 脏区表
//
// ════════════════════════════════════════════════════════════════════
// 为什么这么设计（对应"1 MB 预算"的讨论）
// ════════════════════════════════════════════════════════════════════
//
// 1. **只做属性插值，不做画面插值**
//    颜色 / 位置 / 高度 / 透明度都是"绘制时用当前值算出来再画"，
//    因此不需要保存任何中间帧，也就没有第二块全屏缓冲（1442×932×4 = 5.13 MB）。
//
// 2. **池是静态数组，帧路径零分配**
//    64 个槽，每个 40 B，共 2.5 KB。没有 vector、没有函数对象、没有堆。
//    槽满了就复用最老的那个 —— 宁可丢动画，也不在渲染路径里 malloc。
//
// 3. **缓动是解析式**
//    不存关键帧、不建 LUT。一帧算一次多项式，代价可以忽略。
//
// 4. **脏区表 32 条**
//    每帧记录"动画影响的矩形"，绘制与 BitBlt 只处理这些区域。
//    超出 32 条就退化为整窗重绘（不做动态扩容，保持零分配）。
//
// ════════════════════════════════════════════════════════════════════
// 参数（2026-12-01 用户定稿）
// ════════════════════════════════════════════════════════════════════
//   曲线 ease-out cubic   全局速度 1.00×
//   hover 120 ms / ripple 350 ms 半径 62 px / 行展开 250 ms 52 px
//   数字滚动 430 ms / Toast 220 ms 位移 14 px / 指示条 200 ms
//
// 这些值集中定义在 anim.cpp 顶部的 kHoverMs 等常量里，改一处即可。
#pragma once

#include <cstdint>

namespace pt {
namespace anim {

/// 缓动曲线（与 anim-preview.html 一一对应）
enum class Curve : uint8_t {
    OutCubic,     // 1-(1-x)^3   快起慢收（默认，用户选的就是这条）
    OutQuint,     // 1-(1-x)^5   更快收尾
    InOutCubic,   // 两端缓（大面积位移更稳）
    Linear,
};

// ── 定稿参数（改这里就改全局手感） ────────────────────────────────
constexpr int kHoverMs = 120;      // ① hover 变色
constexpr int kRippleMs = 350;     // ② ripple 扩散
constexpr float kRippleR = 62.0f;  //    ripple 半径
constexpr int kRowMs = 250;        // ③ 行展开 / 折叠
constexpr float kRowGrowH = 52.0f; //    展开高度
constexpr int kRollMs = 430;       // ④ 数字滚动
constexpr int kToastMs = 220;      // ⑤ Toast 进出
constexpr float kToastLift = 14.0f; //    Toast 位移
constexpr int kNavMs = 200;        // ⑥ 侧栏指示条滑动

/// 每帧开头调用一次：推进所有动画（传 GetTickCount64 之类的毫秒时钟）
void tick(int64_t nowMs);

/// 总开关（对应设置项 `ui.animations`）。关闭时所有 value() 直接返回目标值。
void setEnabled(bool on);
bool enabled();

/// 启动一个动画：`key` 唯一标识"某个控件的某个属性"
/// 重复调用同一个 key = 从**当前值**重新出发（不存快照，用反解得到起点）
void start(uint32_t key, float from, float to, int durMs, Curve c = Curve::OutCubic);

/// 读取当前值。没有在动就返回 `fallback`。
float value(uint32_t key, float fallback);

/// 是否正在动（用于决定要不要继续请求重绘）
bool running(uint32_t key);
int activeCount();

/// 颜色按 t ∈ [0,1] 插值（含 alpha）
uint32_t lerpColor(uint32_t a, uint32_t b, float t);

/// 缓动求值（给不走池的一次性计算用）
float ease(Curve c, float x);

// ── 脏区 ────────────────────────────────────────────────────────
void clearDirty();
void addDirty(float x, float y, float w, float h);
int dirtyCount();
/// 所有脏区的外接矩形；没有脏区返回 false
bool dirtyBounds(float* x, float* y, float* w, float* h);

} // namespace anim
} // namespace pt
