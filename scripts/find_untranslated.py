# 找出「界面上还会显示中文」的剩余位置
#
# 只找 r.text / r.textEllipsis / fmtf / snprintf 里还没进词典的中文，
# 输出 JSON（ensure_ascii）交给 PowerShell 显示。
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CPP = os.path.join(ROOT, "cpp")
sys.path.insert(0, os.path.join(ROOT, "scripts"))

import i18n_dict

CJK = re.compile(r"[\u4e00-\u9fa5]")
# 只关心这些调用里的中文（真正会画到屏幕上的）
CALL = re.compile(r"(r\.text|r\.textEllipsis|textWithFace|i18n::fmtf|i18n::translate|snprintf)")

found = {}
for name in sorted(os.listdir(CPP)):
    if not name.endswith(".cpp"):
        continue
    if name.startswith("i18n"):
        continue
    with open(os.path.join(CPP, name), encoding="utf-8", errors="ignore") as f:
        for lineno, line in enumerate(f, 1):
            s = line.strip()
            if s.startswith("//"):
                continue
            if not CALL.search(line):
                continue
            for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', line):
                v = m.group(1)
                if not CJK.search(v):
                    continue
                if v in i18n_dict.DICT or v in getattr(i18n_dict, "KEEP_AS_IS", set()):
                    continue
                key = v
                if key not in found:
                    found[key] = []
                found[key].append(f"{name}:{lineno}")

out = [{"s": k, "where": v} for k, v in sorted(found.items())]
sys.stdout.write(json.dumps(out, ensure_ascii=True))
