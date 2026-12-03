// 多语言（i18n）—— 在渲染层做整串查表翻译
//
// 设计要点见 i18n.cpp 顶部注释。核心是：调用方永远传**简体中文原文**，
// Renderer 的四个文字入口（text / textWidth / textEllipsis / textWithFace）
// 在内部统一过一遍 translate()，所以：
//   · 244 个调用点一行不改
//   · 量宽度与绘制走同一个译文 → 不会错位
//   · 漏翻时原样返回中文，不会出现空白或 key 名
#pragma once

#include <string>

namespace pt {
namespace i18n {

/// 设置当前语言：`zh-CN` / `zh-TW` / `en`。空串按 `zh-CN` 处理。
/// `zh-CN` 时翻译整个短路（原文即结果），零开销。
void setLanguage(const std::string& code);

/// 当前语言代码
const std::string& language();

/// 是否需要翻译（`zh-CN` 返回 false）
bool active();

/// 把简体中文原文翻成当前语言。找不到词条时：
///   zh-TW → 逐字转繁体兜底
///   en    → 原样返回中文（宁可显示中文，也不显示空白）
///
/// **必须按值返回**。早期写成 `const std::string&` 并在未命中时 `return zhCN`，
/// 而调用方传的多是 `const char*` 字面量 —— 会先构造一个临时 std::string，
/// 函数返回它的引用，语句结束临时对象析构，引用变悬空。
/// 结果：`s = txt.c_str()` 指到已释放内存，**整个界面一个字都不显示**
/// （2026-12-01 线上截图就是这个症状）。按值返回后由调用方持有，安全。
std::string translate(const std::string& zhCN);

/// 参数化翻译：`fmtf("近 %d 天", 7)` 这类「模板 + 参数」的文案。
///
/// 为什么需要它：很多界面文字是 sprintf 拼出来的（"%d 天柱状合计 %s 条…"），
/// 整串查表永远匹配不上。这里先按**模板原文**查表拿到译文模板，再把参数填进去：
///     fmtf("较上期 %+.0f%%", 12.0)
///     → 英文模板 "vs prev %+.0f%%" → "vs prev +12%"
///
/// 模板里的格式化说明符（%d / %s / %.0f / %lld …）在词典里必须原样保留，
/// 只翻说明符之外的文字。用 va_list 转发给 vsnprintf，参数类型由调用方保证。
///
/// 找不到词条时按原文格式化 —— 和 translate() 的策略一致。
std::string fmtf(const char* fmt, ...);

/// 命令行强制语言（`--lang`）：一旦设置，后续 setLanguage() 的常规调用
/// （applyUiSettings 每帧/每次刷新都会调）不再覆盖它。
///
/// 为什么要这个：App::create() 里 refreshSettings() → applyUiSettings() 会
/// 用 settings 里的 ui.language 覆盖掉启动时设置的 --lang，导致截图验收时
/// 语言又被改回简体（2026-12-01 踩过）。
void forceLanguage(const std::string& code);

} // namespace i18n
} // namespace pt
