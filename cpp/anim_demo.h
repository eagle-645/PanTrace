// 交互动效原型（只用于审阅效果，不参与正式界面）
//
//   PanTrace.exe --animdemo <输出目录> [--frames N] [--size 1100x700]
//
// 会把时间轴 t∈[0,1) 切成 N 帧渲染成 JPG，供外部合成 GIF。
//
// 为什么单独做场景而不是直接改现有界面：
//   · 评判"要不要采纳"只需要看动效本身，不必先动真界面
//   · 演示场景把"脏区"画出来，成本一眼可见（4 个矩形 = 每帧只重绘这 4 块）
//   · 零新缓冲：全程只画进同一块 pixels_，没有 saveLayer / 没有离屏合成
#pragma once

#include "ui.h"

namespace pt {

/// 渲染演示场景的一帧。`t` 是归一化时间（0..1），映射到 1200 ms 时间轴。
void drawAnimDemo(Renderer& r, float t);

/// 曲线模式：0 = 原构成（cubic 系），1 = 全部 ease-out quint
void setAnimDemoEasing(int mode);

} // namespace pt
