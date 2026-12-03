// 自动生成的多语言词条表 —— 由 scripts/gen_i18n.py 从源码扫描生成
//
// 不要手改本文件：改源码里的文案或改 scripts/i18n_dict.py 的词典，然后重跑
//     python scripts\gen_i18n.py
//
// 覆盖范围：扫描 cpp/*.cpp 与 cpp/*.h 里所有出现在 UI 渲染调用（r.text /
// setToast / drawBtn* / title / desc / label …）中的中文字面量。
//
// 每条是「简体原文 → { 繁体, 英文 }」。原文必须与代码里的字面量**逐字节一致**
// （含空格、全角标点、%d/%s 占位符）。译文里的占位符必须与原文一一对应，
// 否则 sprintf 会读错参数。

#pragma once

namespace pt {
namespace i18n {

/// 一条词条
struct Entry {
    const char* zhCN;   // 简体原文（查表 key）
    const char* zhTW;   // 繁体
    const char* en;     // 英文
};

/// 全部词条（静态数组，数量见 entryCount()）
extern const Entry kEntries[];

/// 词条数量
int entryCount();

} // namespace i18n
} // namespace pt
