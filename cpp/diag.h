// 极简崩溃诊断（不依赖 CRT / 不依赖 Skia）
//
// 用途：白屏闪退这类"没有堆栈"的问题，先确定崩在哪个阶段。
// 输出：<软件根>\log\diag.log，每行一个阶段；崩溃时追加一行
//       CRASH code=0x........ addr=0x........ stage=xxx
#pragma once

#include <windows.h>
#include <string>

namespace pt {
namespace diag {

void init(const std::wstring& root);   // 必须在任何 stage() 之前调用
void stage(const char* name);          // 记录阶段（同时刷新 g_stage）
void installFilter();                  // 安装未处理异常过滤器
const char* lastStage();

}  // namespace diag
}  // namespace pt
