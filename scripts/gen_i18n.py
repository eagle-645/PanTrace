# 从源码扫描中文字面量，生成 cpp/i18n_table.cpp
#
# 用法：
#   python scripts\gen_i18n.py            # 生成（缺翻译的会警告，仍生成）
#   python scripts\gen_i18n.py --check    # 只检查，不写文件（CI/提交前用）
#
# 工作方式：
#   1. 扫 cpp/*.cpp 与 cpp/*.h，挑出「出现在 UI 渲染调用里」的中文字面量
#   2. 与 scripts/i18n_dict.py 的词典对照
#   3. 生成静态数组 kEntries[]，每条 = { 简体, 繁体, 英文 }
#   4. 词典里缺的键：打印出来（--check 时返回非 0）
#
# 为什么不直接在源码里写 T("...")：
#   见 cpp/i18n.cpp 顶部说明 —— 831 处字面量逐个改调用点风险太高，
#   改成渲染层统一查表，调用点一行不动。
#
# 输出默认用 **stdout（ensure_ascii JSON）** 交给 PowerShell 落盘：
#   本机 Python 对仓库目录没有写权限（沙箱），直接 open(..., "w") 会 PermissionError。

import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CPP = os.path.join(ROOT, "cpp")

# UI 渲染相关的调用/字段名：命中的行里的中文串才算「界面文案」
# 收哪些中文串：
#
# 早期版本只收「同一行里有 r.text(...) 的中文」，结果漏掉了大量结构体初始化
# 里的文案（如 KPI 卡的 {"今日新增", ...}），界面上原样显示中文。
# 现在改成：**所有中文字符串字面量都收**，只排除明显不是界面文案的：
#   · 日志/调试输出行（printf / logger / diag::stage）
#   · 路径样例、扩展名
# 宁可多收（多几条废词条没影响），也不要漏收（漏了就是界面上挂中文）。
UI_HINT = re.compile(r"[\u4e00-\u9fa5]")

# 明显不是界面文案的行
SKIP_HINT = re.compile(
    r"(printf\(\"|fprintf|snprintf\(.*\"%-|logger::|diag::stage|pt_log|"
    r"R\"\(|//)"
)
CJK = re.compile(r"[\u4e00-\u9fa5]")
# 路径样例、扩展名、调试串：不翻
PATHISH = re.compile(r"[A-Za-z]:\\\\|\.xlsx|\.dll\b|\.exe\b|\\\\Users\\\\")


def scan():
    """返回 [(file, lineno, text)]，只含 UI 相关的中文串"""
    hits = []
    for name in sorted(os.listdir(CPP)):
        if not name.endswith((".cpp", ".h")):
            continue
        # i18n 自己的文件不算（词典里的译文本身就是中文）
        if name.startswith("i18n"):
            continue
        path = os.path.join(CPP, name)
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            for lineno, line in enumerate(f, 1):
                stripped = line.strip()
                if stripped.startswith("//"):
                    continue
                if SKIP_HINT.search(line):
                    continue
                for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', line):
                    s = m.group(1)
                    if not CJK.search(s):
                        continue
                    if PATHISH.search(s):
                        continue
                    hits.append((name, lineno, s))
    return hits


def load_dict():
    """合并两份人工词典：C++ 界面文案 + Rust 后端下发文案（设置页标题/说明等）"""
    sys.path.insert(0, HERE)
    import i18n_dict  # noqa: E402
    merged = dict(i18n_dict.DICT)
    try:
        import i18n_dict_backend  # noqa: E402
        merged.update(i18n_dict_backend.DICT)
    except ImportError:
        pass
    keep = set(getattr(i18n_dict, "KEEP_AS_IS", set()))
    return merged, keep


def c_escape(s):
    """把 Python 字符串转成 C++ 字符串字面量内容（只转义必需字符）"""
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        elif ord(ch) < 0x20:
            out.append("\\x%02x" % ord(ch))
        else:
            out.append(ch)
    return "".join(out)


def main():
    check_only = "--check" in sys.argv
    hits = scan()
    dict_, keep = load_dict()

    # 源码里出现、词典里没有的
    missing = sorted({s for _, _, s in hits if s not in dict_ and s not in keep})
    # 词典里有、源码里没用的（可能已删除的文案）
    used = {s for _, _, s in hits}
    unused = sorted(k for k in dict_ if k not in used)

    if missing:
        sys.stderr.write("MISSING %d\n" % len(missing))
        for s in missing:
            sys.stderr.write("  %s\n" % s)
    if unused:
        sys.stderr.write("UNUSED %d (dict 有但源码里没用到)\n" % len(unused))
        for s in unused:
            sys.stderr.write("  %s\n" % s)

    # 生成两类条目：
    #   1) 源码里出现的中文（UI 字面量）
    #   2) i18n_dict_backend.py 里的键（Rust 下发的文案，源码里扫不到）
    keys = set(used) | set(dict_.keys())
    entries = []
    for s in sorted(keys):
        if s in dict_:
            tw, en = dict_[s]
            entries.append((s, tw, en))

    lines = []
    lines.append("// 自动生成 —— 不要手改这个文件")
    lines.append("//")
    lines.append("// 来源：scripts/gen_i18n.py 扫描 cpp/*.cpp、cpp/*.h 的 UI 文案后，")
    lines.append("//       与 scripts/i18n_dict.py 的人工词典合并生成。")
    lines.append("//")
    lines.append("// 要加/改译文：编辑 scripts/i18n_dict.py，然后重跑")
    lines.append("//     python scripts\\gen_i18n.py")
    lines.append("")
    lines.append('#include "i18n_table.h"')
    lines.append("")
    lines.append("namespace pt {")
    lines.append("namespace i18n {")
    lines.append("")
    lines.append("const Entry kEntries[] = {")
    for s, tw, en in entries:
        lines.append('    {"%s", "%s", "%s"},' % (c_escape(s), c_escape(tw), c_escape(en)))
    lines.append("};")
    lines.append("")
    lines.append("int entryCount() {")
    lines.append("    return (int)(sizeof(kEntries) / sizeof(kEntries[0]));")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace i18n")
    lines.append("} // namespace pt")
    lines.append("")

    body = "\n".join(lines)

    if check_only:
        sys.stderr.write("CHECK: entries=%d missing=%d\n" % (len(entries), len(missing)))
        # 用 JSON 交回给调用方（本机 Python 无法直接写仓库目录）
        sys.stdout.write(json.dumps({"missing": len(missing),
                                     "entries": len(entries),
                                     "body": ""}, ensure_ascii=True))
        return 1 if missing else 0

    # 走 stdout 交回（sandbox：Python 无仓库写权限）
    sys.stdout.write(json.dumps({"missing": len(missing),
                                 "entries": len(entries),
                                 "missing_keys": missing,
                                 "unused_keys": unused,
                                 "body": body}, ensure_ascii=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
