// 图标码位区间渲染（供 Python 做形状相似度匹配）
// 用法：PanTrace.exe --iconrange <out.bmp> <startHex> <count>
// 布局固定：16 列，每格 40x40，白底深色字，格内居中 —— Python 按此切片
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "diag.h"
#include "ui.h"

namespace pt {

bool renderIconRange(Renderer& r, const std::wstring& out, unsigned int start,
                     unsigned int count) {
    const int kCols = 16;
    const int kCell = 40;
    const int rows = (int)((count + kCols - 1) / kCols);
    const int W = kCols * kCell;
    const int H = rows * kCell;

    SkImageInfo info = SkImageInfo::Make(W, H, kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto surface = SkSurfaces::Raster(info);
    if (!surface) return false;
    SkCanvas* c = surface->getCanvas();
    c->clear(SkColorSetRGB(255, 255, 255));

    SkFont iconFont(r.fonts().iconFace(), 22);
    iconFont.setEdging(SkFont::Edging::kAntiAlias);
    iconFont.setSubpixel(false);
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SkColorSetRGB(20, 20, 20));

    for (unsigned int i = 0; i < count; i++) {
        unsigned int cp = start + i;
        if (cp > 0x10FFFF) break;
        int col = (int)(i % kCols);
        int row = (int)(i / kCols);
        float cx = col * kCell + kCell * 0.5f;
        float cy = row * kCell + kCell * 0.5f + 8;

        SkGlyphID gid = iconFont.unicharToGlyph(cp);
        if (!gid) continue;
        SkScalar adv = 0;
        iconFont.getWidths(&gid, 1, &adv, nullptr);
        SkPoint p = SkPoint::Make(cx - adv * 0.5f, cy);
        c->drawGlyphs(1, &gid, &p, SkPoint::Make(0, 0), iconFont, paint);

        // 左上角一个小点标记"有字形"，Python 靠它判断空格
        SkPaint dot;
        dot.setColor(SkColorSetRGB(0, 160, 0));
        c->drawRect(SkRect::MakeXYWH(col * kCell + 2, row * kCell + 2, 3, 3), dot);
    }

    SkPixmap pm;
    if (!surface->peekPixels(&pm)) return false;
    const int PW = pm.width(), PH = pm.height();
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    DWORD dataSize = (DWORD)(PW * 4 * PH);
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + dataSize;
    ih.biSize = sizeof(ih);
    ih.biWidth = PW;
    ih.biHeight = -PH;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = dataSize;
    HANDLE h = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    WriteFile(h, &fh, sizeof fh, &wr, nullptr);
    WriteFile(h, &ih, sizeof ih, &wr, nullptr);
    WriteFile(h, pm.addr(), dataSize, &wr, nullptr);
    CloseHandle(h);
    return true;
}

}  // namespace pt
