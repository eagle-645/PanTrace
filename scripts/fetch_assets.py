#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
盘迹 PanTrace · 云端补资源脚本

字体（48 MB 全字库，48MB×3 中文字体）和设计稿（约 3 MB）刻意不进 Git 仓库：
  - fonts/ 被 .gitignore 排除（每个 16 MB，三个共 48 MB）
  - 设计稿在 UI概念稿-v2/截图/，也不随仓库分发

本脚本在上云后按需拉取：
  1) 字体：从 GitHub notofonts/noto-cjk 官方源下载 Noto Sans CJK SC 三档
  2) 设计稿：从本地另一个目录复制到 design/截图/（需给出源路径）

用法：
  python scripts/fetch_assets.py --fonts              # 只拉字体
  python scripts/fetch_assets.py --design "D:\\path\\UI概念稿-v2\\截图"   # 只复制设计稿
  python scripts/fetch_assets.py --all --design "D:\\path\\UI概念稿-v2\\截图"

说明：
  - 字体只下载缺失的，已存在则跳过（不会被覆盖）
  - 下载失败会明确报错并给出手动下载地址，不静默回退
  - 全部资源落 <软件根>，不写 C 盘用户目录
"""

import argparse
import hashlib
import os
import shutil
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT_DIR = os.path.join(ROOT, "fonts")
DESIGN_DIR = os.path.join(ROOT, "design", "截图")

# GitHub 官方 noto-cjk 仓库，Sans/OTF/SimplifiedChinese 目录
# 文件大小约 16 MB/个；下载后重命名为代码里加载的名字（ui.cpp: NotoSansCJK-Regular/.Medium/.Bold）
FONT_SOURCES = {
    "NotoSansCJK-Regular.otf": (
        "https://github.com/notofonts/noto-cjk/raw/main/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf",
        16 * 1024 * 1024,  # 粗略下限校验，太小视为下载失败
    ),
    "NotoSansCJK-Medium.otf": (
        "https://github.com/notofonts/noto-cjk/raw/main/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Medium.otf",
        16 * 1024 * 1024,
    ),
    "NotoSansCJK-Bold.otf": (
        "https://github.com/notofonts/noto-cjk/raw/main/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Bold.otf",
        16 * 1024 * 1024,
    ),
}


def log(msg):
    print(msg, flush=True)


def fetch_fonts(force=False):
    os.makedirs(FONT_DIR, exist_ok=True)
    ok = True
    for name, (url, min_bytes) in FONT_SOURCES.items():
        dst = os.path.join(FONT_DIR, name)
        if os.path.exists(dst) and not force:
            size = os.path.getsize(dst)
            log("[SKIP] %s 已存在 (%.1f MB)" % (name, size / 1024 / 1024))
            continue
        tmp = dst + ".part"
        log("[GET ] %s <- %s" % (name, url))
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "PanTrace-asset-fetch/1.0"})
            with urllib.request.urlopen(req, timeout=180) as resp, open(tmp, "wb") as f:
                while True:
                    chunk = resp.read(1024 * 1024)
                    if not chunk:
                        break
                    f.write(chunk)
            size = os.path.getsize(tmp)
            if size < min_bytes:
                raise RuntimeError("下载文件只有 %.1f MB，疑似失败页/截断" % (size / 1024 / 1024))
            os.replace(tmp, dst)
            sha = hashlib.sha256()
            with open(dst, "rb") as f:
                for chunk in iter(lambda: f.read(1024 * 1024), b""):
                    sha.update(chunk)
            log("[OK  ] %s (%.1f MB, sha256=%s)" % (name, size / 1024 / 1024, sha.hexdigest()[:16]))
        except Exception as e:
            ok = False
            if os.path.exists(tmp):
                try:
                    os.remove(tmp)
                except OSError:
                    pass
            log("[FAIL] %s: %s" % (name, e))
            log("       手动下载: %s" % url)
            log("       放到: %s" % dst)
    return ok


def copy_design(src):
    if not src:
        log("[FAIL] 未指定设计稿源路径，请用 --design 给出 UI概念稿-v2/截图 的绝对路径")
        return False
    src = os.path.abspath(src)
    if not os.path.isdir(src):
        log("[FAIL] 设计稿源目录不存在: %s" % src)
        return False
    os.makedirs(os.path.dirname(DESIGN_DIR), exist_ok=True)
    copied = 0
    for name in os.listdir(src):
        s = os.path.join(src, name)
        if not os.path.isfile(s):
            continue
        d = os.path.join(DESIGN_DIR, name)
        if os.path.exists(d) and os.path.getsize(d) == os.path.getsize(s):
            continue
        shutil.copy2(s, d)
        copied += 1
        log("[COPY] %s" % name)
    log("[OK  ] 设计稿复制到 %s（新增/更新 %d 个）" % (DESIGN_DIR, copied))
    return True


def main():
    ap = argparse.ArgumentParser(description="盘迹 PanTrace 云端补资源（字体 + 设计稿）")
    ap.add_argument("--fonts", action="store_true", help="下载 Noto Sans CJK 三档字体到 fonts/")
    ap.add_argument("--design", default="", help="设计稿源目录（UI概念稿-v2/截图 的绝对路径）")
    ap.add_argument("--all", action="store_true", help="字体 + 设计稿都做（需配合 --design）")
    ap.add_argument("--force", action="store_true", help="字体已存在也重新下载")
    args = ap.parse_args()

    if not (args.fonts or args.design or args.all):
        ap.print_help()
        return 2

    ok = True
    if args.fonts or args.all:
        ok = fetch_fonts(args.force) and ok
    if args.design:
        ok = copy_design(args.design) and ok
    elif args.all:
        log("[FAIL] --all 需要同时给出 --design 源路径")
        ok = False

    log("")
    log("结果: %s" % ("全部完成" if ok else "有失败项，见上方 [FAIL]"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
