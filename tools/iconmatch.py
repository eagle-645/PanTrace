#!/usr/bin/env python3
"""从基准图里截取图标块，在码位渲染表里做形状相似度匹配。

用法:
  python tools/iconmatch.py <range.bmp> <startHex> <count> <ref.png> <x> <y> <w> <h> [topN]
"""
import sys
sys.path.insert(0, sys.path[0])
import imgdiff

CELL = 40


def load_cells(path, start, count):
    w, h, px = imgdiff.read_bmp(path)
    cols = w // CELL
    cells = {}
    for i in range(count):
        cp = start + i
        col, row = i % cols, i // cols
        # 左侧 2..5 的绿点 = 有字形
        gx, gy = col * CELL + 3, row * CELL + 3
        o = (gy * w + gx) * 3
        if px[o + 1] < 150 or px[o] > 100:
            continue
        cells[cp] = extract(px, w, col * CELL, row * CELL, CELL, CELL)
    return cells


def extract(px, stride, x0, y0, cw, ch):
    """返回二值化后的墨迹密度图，归一化到 20x20"""
    N = 20
    acc = [[0.0] * N for _ in range(N)]
    cnt = [[0] * N for _ in range(N)]
    for y in range(ch):
        for x in range(cw):
            o = ((y0 + y) * stride + (x0 + x)) * 3
            g = (px[o] + px[o + 1] + px[o + 2]) / 3.0
            ink = (255.0 - g) / 255.0
            if ink < 0.08:
                ink = 0.0
            bx = x * N // cw
            by = y * N // ch
            acc[by][bx] += ink
            cnt[by][bx] += 1
    for y in range(N):
        for x in range(N):
            if cnt[y][x]:
                acc[y][x] /= cnt[y][x]
    return acc


def crop_from_png(path, x, y, w, h):
    pw, ph, px = imgdiff.read_png(path)
    return extract(px, pw, x, y, w, h)


def score(a, b):
    """1 - 归一化平方差"""
    num = 0.0
    da = 0.0
    db = 0.0
    for y in range(20):
        for x in range(20):
            va, vb = a[y][x], b[y][x]
            num += (va - vb) ** 2
            da += va * va
            db += vb * vb
    if da <= 0 or db <= 0:
        return 0.0
    return 1.0 - num / ((da ** 0.5 * db ** 0.5) * 2.0)


def main():
    rng, startHex, count = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3])
    ref, x, y, w, h = sys.argv[4], int(sys.argv[5]), int(sys.argv[6]), int(sys.argv[7]), int(sys.argv[8])
    topn = int(sys.argv[9]) if len(sys.argv) > 9 else 6

    cells = load_cells(rng, startHex, count)
    print('码位表中有字形的格子: %d' % len(cells))
    target = crop_from_png(ref, x, y, w, h)

    ranked = sorted(((score(target, v), cp) for cp, v in cells.items()), reverse=True)
    for s, cp in ranked[:topn]:
        print('  E%03X  相似度 %.3f' % (cp, s))


if __name__ == '__main__':
    main()
