#!/usr/bin/env python3
"""极简 PNG/BMP 读取 + 像素差分（不依赖 Pillow）

用法:
  python tools/imgdiff.py <基准.png> <实际.bmp> [diff.bmp]

输出:
  - 尺寸是否一致
  - 按 60x60 网格列出差异最大的区块
  - 可选的 diff.bmp（差异放大图）
"""
import sys, zlib, struct


def read_png(path):
    with open(path, 'rb') as f:
        data = f.read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', 'not png'
    pos = 8
    idat = b''
    w = h = bit = ct = interlace = None
    while pos < len(data):
        ln = struct.unpack('>I', data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        if typ == b'IHDR':
            w, h, bit, ct, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif typ == b'IDAT':
            idat += body
        elif typ == b'IEND':
            break
        pos += 12 + ln
    assert bit == 8 and interlace == 0, 'only 8-bit non-interlaced supported'
    ch = {0: 1, 2: 3, 4: 2, 6: 4}[ct]
    raw = zlib.decompress(idat)
    stride = w * ch
    out = bytearray(w * h * 3)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        ft = raw[p]; p += 1
        line = bytearray(raw[p:p + stride]); p += stride
        if ft == 1:
            for i in range(ch, stride):
                line[i] = (line[i] + line[i - ch]) & 0xFF
        elif ft == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                a = line[i - ch] if i >= ch else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ft == 4:
            for i in range(stride):
                a = line[i - ch] if i >= ch else 0
                b = prev[i]
                c = prev[i - ch] if i >= ch else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
        prev = line
        o = y * w * 3
        if ch >= 3:
            for x in range(w):
                s = x * ch
                out[o + x * 3] = line[s]
                out[o + x * 3 + 1] = line[s + 1]
                out[o + x * 3 + 2] = line[s + 2]
        else:
            for x in range(w):
                v = line[x * ch]
                out[o + x * 3] = v
                out[o + x * 3 + 1] = v
                out[o + x * 3 + 2] = v
    return w, h, bytes(out)


def read_bmp(path):
    with open(path, 'rb') as f:
        data = f.read()
    assert data[:2] == b'BM'
    off = struct.unpack('<I', data[10:14])[0]
    hsz = struct.unpack('<I', data[14:18])[0]
    w, h = struct.unpack('<ii', data[18:26])
    bit = struct.unpack('<H', data[28:30])[0]
    assert bit == 32 or bit == 24, 'only 24/32bpp'
    top_down = h < 0
    h = abs(h)
    ch = bit // 8
    stride = ((w * ch + 3) // 4) * 4
    out = bytearray(w * h * 3)
    for y in range(h):
        src = y if top_down else (h - 1 - y)
        base = off + src * stride
        o = y * w * 3
        for x in range(w):
            s = base + x * ch
            out[o + x * 3] = data[s + 2]
            out[o + x * 3 + 1] = data[s + 1]
            out[o + x * 3 + 2] = data[s]
    return w, h, bytes(out)


def write_bmp(path, w, h, rgb):
    stride = ((w * 3 + 3) // 4) * 4
    pad = stride - w * 3
    data = bytearray()
    for y in range(h - 1, -1, -1):
        o = y * w * 3
        for x in range(w):
            s = o + x * 3
            data += bytes((rgb[s + 2], rgb[s + 1], rgb[s]))
        data += b'\x00' * pad
    fh = struct.pack('<2sIHHI', b'BM', 14 + 40 + len(data), 0, 0, 54)
    ih = struct.pack('<IiiHHIIiiII', 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    with open(path, 'wb') as f:
        f.write(fh + ih + data)


def main():
    ref_p, act_p = sys.argv[1], sys.argv[2]
    diff_p = sys.argv[3] if len(sys.argv) > 3 else None

    w1, h1, a = read_png(ref_p)
    w2, h2, b = read_bmp(act_p)
    print('ref  %dx%d' % (w1, h1))
    print('act  %dx%d' % (w2, h2))
    if (w1, h1) != (w2, h2):
        print('!! size mismatch')
        return 1

    w, h = w1, h1
    total = 0
    block = 60
    bw, bh = (w + block - 1) // block, (h + block - 1) // block
    scores = [[0] * bw for _ in range(bh)]
    diff = bytearray(w * h * 3)
    cnt = 0
    for y in range(h):
        for x in range(w):
            o = (y * w + x) * 3
            d = abs(a[o] - b[o]) + abs(a[o + 1] - b[o + 1]) + abs(a[o + 2] - b[o + 2])
            total += d
            if d > 24:
                cnt += 1
                scores[y // block][x // block] += d
            v = min(255, d * 2)
            diff[o] = v
            diff[o + 1] = v
            diff[o + 2] = v
    px = w * h
    print('mean abs diff per channel: %.2f' % (total / px / 3))
    print('pixels > 24: %d (%.2f%%)' % (cnt, cnt * 100.0 / px))

    flat = []
    for by in range(bh):
        for bx in range(bw):
            if scores[by][bx] > 0:
                flat.append((scores[by][bx], bx * block, by * block))
    flat.sort(reverse=True)
    print('\n差异最大的区块 (x, y, 权重):')
    for s, x, y in flat[:18]:
        print('  (%4d,%4d)  %d' % (x, y, s))

    if diff_p:
        write_bmp(diff_p, w, h, diff)
        print('\ndiff -> %s' % diff_p)
    return 0


if __name__ == '__main__':
    sys.exit(main())


def crop_scale(src, dst, x, y, cw, ch, scale):
    """裁剪并最近邻放大，输出 24bpp BMP（用于放大查看局部）"""
    if src.lower().endswith('.png'):
        w, h, rgb = read_png(src)
    else:
        w, h, rgb = read_bmp(src)
    ow, oh = cw * scale, ch * scale
    out = bytearray(ow * oh * 3)
    for yy in range(oh):
        sy = min(h - 1, y + yy // scale)
        for xx in range(ow):
            sx = min(w - 1, x + xx // scale)
            s = (sy * w + sx) * 3
            o = (yy * ow + xx) * 3
            out[o] = rgb[s]
            out[o + 1] = rgb[s + 1]
            out[o + 2] = rgb[s + 2]
    write_bmp(dst, ow, oh, out)
    print('crop -> %s (%dx%d)' % (dst, ow, oh))


def structural_diff(ref_path, act_path, blur=3, thr=40):
    """只比"结构"：对两图做 box blur 后比较，过滤文字抗锯齿差异"""
    if ref_path.lower().endswith('.png'):
        w1, h1, a = read_png(ref_path)
    else:
        w1, h1, a = read_bmp(ref_path)
    w2, h2, b = read_bmp(act_path)
    if (w1, h1) != (w2, h2):
        print('size mismatch')
        return
    w, h = w1, h1

    radius = blur
    def blur(img):
        out = bytearray(w * h * 3)
        r = radius
        for y in range(h):
            y0, y1 = max(0, y - r), min(h, y + r + 1)
            for x in range(w):
                x0, x1 = max(0, x - r), min(w, x + r + 1)
                s0 = s1 = s2 = 0
                n = 0
                for yy in range(y0, y1):
                    base = yy * w
                    for xx in range(x0, x1):
                        o = (base + xx) * 3
                        s0 += img[o]
                        s1 += img[o + 1]
                        s2 += img[o + 2]
                        n += 1
                o = (y * w + x) * 3
                out[o] = s0 // n
                out[o + 1] = s1 // n
                out[o + 2] = s2 // n
        return out

    ba, bb = blur(a), blur(b)
    big = 0
    acc = 0
    for i in range(0, w * h * 3, 3):
        d = abs(ba[i] - bb[i]) + abs(ba[i + 1] - bb[i + 1]) + abs(ba[i + 2] - bb[i + 2])
        acc += d
        if d > thr:
            big += 1
    print('结构性差异（blur=%d, 阈值>%d）: %.2f%% 像素，平均差 %.2f'
          % (radius, thr, big * 100.0 / (w * h), acc / (w * h) / 3))
