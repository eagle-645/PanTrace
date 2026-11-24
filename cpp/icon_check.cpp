// 图标码位自检：把候选码位全部渲染成一张图，确认哪些真有字形
// 用法：PanTrace.exe --iconcheck <out.bmp>
#include <windows.h>
#include <string>
#include <vector>

#include "diag.h"
#include "ui.h"

namespace pt {

// 候选图标：(码位, 说明)
struct IconProbe {
    unsigned int cp;
    const char* name;
};

static const IconProbe kProbes[] = {
    {0xE8A5, "Document"},
    {0xE8FD, "List"},
    {0xE823, "Recent/Clock"},
    {0xE81C, "History"},
    {0xE7BA, "Warning"},
    {0xE9D9, "Shield"},
    {0xE72E, "Lock"},
    {0xE713, "Settings"},
    {0xE8B7, "Folder"},
    {0xE8F4, "NewFolder"},
    {0xEC50, "Devices"},
    {0xE9F5, "DataSense"},
    {0xE9D2, "Diagnostic"},
    {0xE8B9, "Library"},
    {0xE71C, "Filter"},
    {0xE8EF, "Chart"},
    {0xEA37, "Report"},
    {0xE896, "Download"},
    {0xE898, "Upload"},
    {0xE8E5, "OpenFile"},
    {0xE9F9, "GridView"},
    {0xE8E9, "Grid"},
    {0xE7C3, "Page"},
    {0xE7C4, "Page2"},
    {0xE16E, "FolderOpen"},
    {0xE1D3, "Clock"},
    {0xE121, "Flag"},
    {0xEC92, "Filter2"},
    {0xEB05, "Sort"},
    {0xE74E, "Save"},
    {0xE710, "Add"},
    {0xE70F, "Edit"},
    {0xE74D, "Delete"},
    {0xE721, "Search"},
    {0xE72C, "Refresh"},
    {0xE895, "Sync"},
    {0xE9CE, "Unknown"},
    {0xEA86, "Analytics"},
    {0xE9D5, "Cert"},
    {0xE72B, "ChevronRight"},
    {0xE70D, "ChevronDown"},
    {0xE76C, "ChevronRight2"},
    {0xE96E, "ChevronUp"},
    {0xE9A6, "Important"},
    {0xE8C8, "Copy"},
    {0xE8AC, "Rename"},
    {0xE8DE, "Bullets"},
    {0xE8EC, "Tag"},
    {0xEDA7, "Star"},
    {0xE735, "StarOutline"},
    {0xE7B3, "Mail"},
    {0xE783, "Error"},
    {0xE930, "Completed"},
    {0xE73E, "CheckMark"},
    {0xE946, "Info"},
    {0xE9F9 + 1, "Next"},
};

bool renderIconSheet(Renderer& r, const std::wstring& out) {
    const int cols = 8;
    const int rows = (int)(sizeof(kProbes) / sizeof(kProbes[0]) + cols - 1) / cols;
    const int cellW = 150, cellH = 84;

    // 直接用 Surface 画一张独立图，不碰窗口
    SkImageInfo info = SkImageInfo::Make(cols * cellW, rows * cellH,
                                         kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto surface = SkSurfaces::Raster(info);
    if (!surface) return false;
    SkCanvas* c = surface->getCanvas();
    c->clear(SkColorSetRGB(255, 255, 255));

    SkFont iconFont(r.fonts().iconFace(), 28);
    iconFont.setEdging(SkFont::Edging::kAntiAlias);
    SkFont textFont(r.fonts().face(FW::Regular), 11);
    textFont.setEdging(SkFont::Edging::kAntiAlias);

    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(SkColorSetRGB(30, 30, 30));

    for (size_t i = 0; i < sizeof(kProbes) / sizeof(kProbes[0]); i++) {
        int col = (int)i % cols;
        int row = (int)i / cols;
        float cx = col * cellW + cellW * 0.5f;
        float cy = row * cellH + 34;

        SkGlyphID gid = iconFont.unicharToGlyph(kProbes[i].cp);
        // 画格线
        SkPaint grid;
        grid.setColor(SkColorSetRGB(228, 228, 228));
        c->drawRect(SkRect::MakeXYWH(col * cellW + 0.5f, row * cellH + 0.5f, cellW - 1, cellH - 1),
                    grid);

        if (gid) {
            SkScalar adv = 0;
            iconFont.getWidths(&gid, 1, &adv, nullptr);
            SkPoint p = SkPoint::Make(cx - adv * 0.5f, cy);
            c->drawGlyphs(1, &gid, &p, SkPoint::Make(0, 0), iconFont, paint);
        } else {
            SkPaint red;
            red.setColor(SkColorSetRGB(220, 60, 60));
            c->drawLine(cx - 10, cy - 10, cx + 10, cy + 10, red);
            c->drawLine(cx - 10, cy + 10, cx + 10, cy - 10, red);
        }

        char label[64];
        snprintf(label, sizeof label, "E%03X %s", kProbes[i].cp, kProbes[i].name);
        SkFont tmp = textFont;
        SkGlyphID gl[64];
        int n = tmp.textToGlyphs(label, strlen(label), SkTextEncoding::kUTF8, gl, 64);
        if (n > 0) {
            std::vector<SkScalar> ws((size_t)n);
            tmp.getWidths(gl, n, ws.data(), nullptr);
            SkScalar total = 0;
            for (int k = 0; k < n; k++) total += ws[(size_t)k];
            std::vector<SkPoint> pos((size_t)n);
            SkScalar px = cx - total * 0.5f;
            for (int k = 0; k < n; k++) {
                pos[(size_t)k] = SkPoint::Make(px, (float)(row * cellH + 62));
                px += ws[(size_t)k];
            }
            c->drawGlyphs(n, gl, pos.data(), SkPoint::Make(0, 0), tmp, paint);
        }
    }

    SkPixmap pm;
    if (!surface->peekPixels(&pm)) return false;

    // 写 BMP
    const int W = pm.width(), H = pm.height();
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    DWORD dataSize = (DWORD)(W * 4 * H);
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + dataSize;
    ih.biSize = sizeof(ih);
    ih.biWidth = W;
    ih.biHeight = -H;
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
