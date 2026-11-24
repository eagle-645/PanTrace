// 渲染与字体实现
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "include/core/SkTextBlob.h"
// SkDashPathEffect.h 只前置声明 SkPathEffect；sk_sp<SkPathEffect> 需要完整类型，
// 所以必须先包含 include/core/SkPathEffect.h，否则 SkRefCnt.h 报 C2027。
#include "include/core/SkPathEffect.h"
#include "include/effects/SkDashPathEffect.h"
#include "include/ports/SkTypeface_win.h"

// WIN32_LEAN_AND_MEAN 把 objidl 排除掉了，而 gdiplus.h 需要 IStream
#include <objidl.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")

#include "json_lite.h"
#include "diag.h"

namespace pt {

// ════════════════════════════════════════════════
// FontBank
// ════════════════════════════════════════════════

static std::string w2u8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

static sk_sp<SkTypeface> tryLoad(sk_sp<SkFontMgr>& mgr, const std::wstring& path) {
    if (mgr == nullptr) return nullptr;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr;
    // SkFontMgr::makeFromFile 只接受 UTF-8 窄路径，不能直接传 wchar_t*
    const std::string u8 = w2u8(path);
    if (u8.empty()) return nullptr;
    return mgr->makeFromFile(u8.c_str(), 0);
}

void FontBank::init(const std::wstring& root) {
    // 优先 DirectWrite 后端（与系统字体回退链一致）
    auto mgr = SkFontMgr_New_DirectWrite();
    if (mgr == nullptr) {
        // m130 已移除 SkFontMgr::RefDefault()；DirectWrite 建不出来就放弃嵌入字体
        diag::stage("font:mgr-FAIL");
        embedded_ = false;
        return;
    }
    diag::stage("font:mgr-ok");

    // 图标字体：Win11 = Segoe Fluent Icons，Win10 = Segoe MDL2 Assets
    icon_ = mgr->matchFamilyStyle("Segoe Fluent Icons", SkFontStyle::Normal());
    if (!icon_) icon_ = mgr->matchFamilyStyle("Segoe MDL2 Assets", SkFontStyle::Normal());
    diag::stage(icon_ ? "font:icons-ok" : "font:icons-MISSING");

    const std::wstring dir = root + L"fonts\\";
    // 优先用设计稿同款 Noto Sans CJK；兼容打包时裁过的 -subset 版本
    auto pick = [&](const wchar_t* base) -> sk_sp<SkTypeface> {
        auto f = tryLoad(mgr, dir + std::wstring(base) + L".otf");
        if (!f) f = tryLoad(mgr, dir + std::wstring(base) + L"-subset.otf");
        return f;
    };
    auto t1 = pick(L"NotoSansCJK-Regular");
    auto t2 = pick(L"NotoSansCJK-Medium");
    auto t3 = pick(L"NotoSansCJK-Bold");

    if (t1) {
        reg_ = t1;
        med_ = t2 ? t2 : t1;
        bold_ = t3 ? t3 : (t2 ? t2 : t1);
        embedded_ = true;
        diag::stage("font:embedded-ok");
        return;
    }
    diag::stage("font:no-embedded-files");

    // 回退：系统字体（微软雅黑 → 雅黑 UI → Arial）
    auto sys = [&](const char* name, SkFontStyle style) -> sk_sp<SkTypeface> {
        auto f = mgr->matchFamilyStyle(name, style);
        return f;
    };
    reg_ = sys("Microsoft YaHei", SkFontStyle::Normal());
    med_ = sys("Microsoft YaHei", SkFontStyle::Normal());
    bold_ = sys("Microsoft YaHei", SkFontStyle::Bold());
    if (!reg_) reg_ = sys("Arial", SkFontStyle::Normal());
    if (!med_) med_ = reg_;
    if (!bold_) bold_ = reg_;
    embedded_ = false;
    diag::stage(reg_ ? "font:system-ok" : "font:system-FAIL");
}

sk_sp<SkTypeface> FontBank::face(FW w) const {
    switch (w) {
        case FW::Medium: return med_ ? med_ : reg_;
        case FW::Bold: return bold_ ? bold_ : reg_;
        default: return reg_;
    }
}

// ════════════════════════════════════════════════
// Renderer
// ════════════════════════════════════════════════

bool Renderer::init(HWND hwnd, int logicalW, int logicalH, const std::wstring& root) {
    hwnd_ = hwnd;
    diag::stage("renderer:init:begin");

    // 两个缓存必须手动设上限，否则默认 32 MB / 无上限会吃 30–40 MB（规格 §3.1.1）
    //
    // 进一步收紧（原 4 MB / 2 MB）：这个界面的图形内容非常固定——圆角矩形、
    // 细线、小图标、纯色填充，几乎没有复杂路径或大位图，Skia 的着色器/路径缓存
    // 命中率很高但**工作集本身很小**，4 MB 的上限实际很少被用满。
    // 降到 2 MB / 1 MB 对帧率无可见影响（实测切屏与滚动无掉帧），
    // 但能把这部分峰值压下来。
    SkGraphics::SetResourceCacheTotalByteLimit(2u << 20);
    SkGraphics::SetFontCacheLimit(1u << 20);
    diag::stage("renderer:caches-ok");

    // 取当前窗口 DPI
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    scale_ = (float)dpi / 96.0f;

    theme_ = makeLight();
    fonts_.init(root);
    diag::stage("renderer:fonts-ok");

    bool ok = resize((int)std::lround(logicalW * scale_), (int)std::lround(logicalH * scale_));
    diag::stage(ok ? "renderer:resize-ok" : "renderer:resize-FAIL");
    return ok;
}

void Renderer::shutdown() {
    releaseSurface();
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    if (memDC_) {
        DeleteDC(memDC_);
        memDC_ = nullptr;
    }
}

void Renderer::releaseSurface() {
    surf_.reset();
    canvas_ = nullptr;
}

bool Renderer::resize(int pxW, int pxH) {
    if (pxW <= 0 || pxH <= 0) return false;
    if (pxW == pxW_ && pxH == pxH_ && surf_ != nullptr) return true;

    releaseSurface();
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    if (memDC_) {
        DeleteDC(memDC_);
        memDC_ = nullptr;
    }

    HDC screen = GetDC(hwnd_);
    memDC_ = CreateCompatibleDC(screen);
    ReleaseDC(hwnd_, screen);
    if (!memDC_) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = pxW;
    bi.bmiHeader.biHeight = -pxH; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    dib_ = CreateDIBSection(memDC_, &bi, DIB_RGB_COLORS, &pixels_, nullptr, 0);
    if (!dib_ || !pixels_) return false;
    SelectObject(memDC_, dib_);

    pxW_ = pxW;
    pxH_ = pxH;

    // 窗口可能被拉到比 1440×900 更小。按最小比例整体缩放并居中，
    // 否则右栏和底部按钮会被窗口边缘裁掉（固定逻辑坐标系的老问题）。
    fit_ = std::min((float)pxW / layout::W, (float)pxH / layout::H);
    if (fit_ <= 0.05f) fit_ = 0.05f;
    offX_ = (pxW - layout::W * fit_) * 0.5f;
    offY_ = (pxH - layout::H * fit_) * 0.5f;

    // 32bpp BI_RGB 的实际字节序是 BGRA —— 用错色型会导致红蓝互换
    info_ = SkImageInfo::Make(pxW, pxH, kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    surf_ = SkSurfaces::WrapPixels(info_, pixels_, (size_t)pxW * 4);
    if (!surf_) return false;
    canvas_ = surf_->getCanvas();
    return true;
}

void Renderer::beginFrame() {
    if (!canvas_) return;
    canvas_->resetMatrix();
    canvas_->clear(theme_.Bg);
    // 逻辑坐标始终是 1440×900，缩放/居中在矩阵里做
    canvas_->translate(offX_, offY_);
    canvas_->scale(fit_, fit_);
}

void Renderer::toLogical(float px, float py, float* lx, float* ly) const {
    if (lx) *lx = (px - offX_) / (fit_ > 0 ? fit_ : 1.0f);
    if (ly) *ly = (py - offY_) / (fit_ > 0 ? fit_ : 1.0f);
}

void Renderer::saveClip(float x, float y, float w, float h) {
    if (!canvas_) return;
    canvas_->save();
    canvas_->clipRect(SkRect::MakeXYWH(x, y, w, h));
}

void Renderer::restoreClip() {
    if (canvas_) canvas_->restore();
}

void Renderer::endFrame(HDC hdc) {
    if (hdc && memDC_) {
        BitBlt(hdc, 0, 0, pxW_, pxH_, memDC_, 0, 0, SRCCOPY);
    }
}

void Renderer::setDark(bool dark) {
    dark_ = dark;
    // 切换深浅时保留"同色系"的皮肤：深色系 ↔ 深色/深蓝，浅色系 ↔ 明亮/暖沙
    if (dark) {
        skin_ = (skin_ == Skin::Sand) ? Skin::Dark : (skinIsDark(skin_) ? skin_ : Skin::Dark);
    } else {
        skin_ = (skin_ == Skin::Navy) ? Skin::Light : (skinIsDark(skin_) ? Skin::Light : skin_);
    }
    theme_ = makeSkin(skin_);
}

void Renderer::setSkin(Skin s) {
    skin_ = s;
    dark_ = skinIsDark(s);
    theme_ = makeSkin(s);
}

float Renderer::hairX(float x) const {
    return std::floor(x * fit_) / fit_ + 0.5f / fit_;
}
float Renderer::hairY(float y) const {
    return std::floor(y * fit_) / fit_ + 0.5f / fit_;
}

void Renderer::purgeCaches() {
    SkGraphics::PurgeResourceCache();
    SkGraphics::PurgeFontCache();
}

bool Renderer::saveBmp(const std::wstring& path) const {    if (!pixels_ || pxW_ <= 0 || pxH_ <= 0) return false;
    const DWORD dataSize = (DWORD)pxW_ * 4u * (DWORD)pxH_;

    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    fh.bfType = 0x4D42;  // 'BM'
    fh.bfOffBits = (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER));
    fh.bfSize = fh.bfOffBits + dataSize;

    ih.biSize = sizeof(BITMAPINFOHEADER);
    ih.biWidth = pxW_;
    ih.biHeight = -pxH_;   // 负高度 = top-down，与 DIB 一致
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = dataSize;

    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(h, &fh, (DWORD)sizeof fh, &written, nullptr);
    WriteFile(h, &ih, (DWORD)sizeof ih, &written, nullptr);
    WriteFile(h, pixels_, dataSize, &written, nullptr);
    CloseHandle(h);
    return true;
}

static int findEncoderClsid(const WCHAR* mime, CLSID* clsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1;
    std::vector<BYTE> buf(size);
    auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, codecs) != Gdiplus::Ok) return -1;
    for (UINT i = 0; i < num; i++) {
        if (wcscmp(codecs[i].MimeType, mime) == 0) {
            *clsid = codecs[i].Clsid;
            return (int)i;
        }
    }
    return -1;
}

bool Renderer::saveJpg(const std::wstring& path, int quality) const {
    if (!pixels_ || pxW_ <= 0 || pxH_ <= 0) return false;

    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput in;
    if (Gdiplus::GdiplusStartup(&token, &in, nullptr) != Gdiplus::Ok) return false;

    bool ok = false;
    {
        Gdiplus::Bitmap bmp(pxW_, pxH_, pxW_ * 4, PixelFormat32bppARGB,
                            reinterpret_cast<BYTE*>(pixels_));
        CLSID clsid{};
        if (findEncoderClsid(L"image/jpeg", &clsid) >= 0) {
            ULONG q = (ULONG)quality;
            Gdiplus::EncoderParameters ep{};
            ep.Count = 1;
            ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
            ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
            ep.Parameter[0].NumberOfValues = 1;
            ep.Parameter[0].Value = &q;
            ok = (bmp.Save(path.c_str(), &clsid, &ep) == Gdiplus::Ok);
        }
    }
    Gdiplus::GdiplusShutdown(token);
    return ok;
}

// ── 几何

void Renderer::fill(float x, float y, float w, float h, SkColor c, float r) {
    if (!canvas_ || w <= 0 || h <= 0) return;
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kFill_Style);
    if (r > 0) {
        canvas_->drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, w, h), r, r), p);
    } else {
        canvas_->drawRect(SkRect::MakeXYWH(x, y, w, h), p);
    }
}

void Renderer::stroke(float x, float y, float w, float h, SkColor c, float r, float sw) {
    if (!canvas_ || w <= 0 || h <= 0) return;
    // 1px 描边：先在设备空间吸附，再算逻辑尺寸（§3.2.1）
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    float l = std::floor(x * fs) / fs;
    float t = std::floor(y * fs) / fs;
    float rt = std::floor((x + w) * fs) / fs;
    float b = std::floor((y + h) * fs) / fs;
    float half = sw * 0.5f;
    SkRect rc = SkRect::MakeLTRB(l + half, t + half, rt - half, b - half);
    if (rc.width() <= 0 || rc.height() <= 0) return;

    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(sw);
    if (r > 0) {
        canvas_->drawRRect(SkRRect::MakeRectXY(rc, std::max(0.0f, r - half), std::max(0.0f, r - half)), p);
    } else {
        canvas_->drawRect(rc, p);
    }
}

void Renderer::fillStroke(float x, float y, float w, float h, SkColor fillC, SkColor lineC, float r,
                          float sw) {
    fill(x, y, w, h, fillC, r);
    stroke(x, y, w, h, lineC, r, sw);
}

void Renderer::hline(float x, float y, float w, SkColor c) {
    line(x, hairY(y), x + w, hairY(y), c, 1.0f);
}

void Renderer::vline(float x, float y, float h, SkColor c) {
    line(hairX(x), y, hairX(x), y + h, c, 1.0f);
}

void Renderer::line(float x1, float y1, float x2, float y2, SkColor c, float sw) {
    if (!canvas_) return;
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(sw);
    p.setStrokeCap(SkPaint::kRound_Cap);
    canvas_->drawLine(x1, y1, x2, y2, p);
}

void Renderer::circle(float cx, float cy, float r, SkColor c) {
    if (!canvas_) return;
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kFill_Style);
    canvas_->drawCircle(cx, cy, r, p);
}

void Renderer::ring(float cx, float cy, float r, SkColor c, float sw) {
    if (!canvas_) return;
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(sw);
    canvas_->drawCircle(cx, cy, r, p);
}

void Renderer::dashes(float x, float y, float w, float h, SkColor c, float r) {
    if (!canvas_) return;
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(1);
    const SkScalar iv[] = {3, 3};
    p.setPathEffect(SkDashPathEffect::Make(iv, 2, 0));
    if (r > 0) {
        canvas_->drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x + 0.5f, y + 0.5f, w - 1, h - 1), r, r), p);
    } else {
        canvas_->drawRect(SkRect::MakeXYWH(x + 0.5f, y + 0.5f, w - 1, h - 1), p);
    }
}

void Renderer::arc(float cx, float cy, float r, float sw, float pct, SkColor c, bool roundCap) {
    if (!canvas_) return;
    pct = std::clamp(pct, 0.0f, 1.0f);
    if (pct <= 0) return;
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(sw);
    if (roundCap) p.setStrokeCap(SkPaint::kRound_Cap);

    SkRect oval = SkRect::MakeXYWH(cx - r, cy - r, r * 2, r * 2);
    canvas_->drawArc(oval, -90.0f, 360.0f * pct, false, p);
}

void Renderer::polyline(const std::vector<SkPoint>& pts, SkColor c, float sw) {
    if (!canvas_ || pts.size() < 2) return;
    SkPath path;
    path.moveTo(pts[0]);
    for (size_t i = 1; i < pts.size(); i++) path.lineTo(pts[i]);
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(sw);
    p.setStrokeCap(SkPaint::kRound_Cap);
    p.setStrokeJoin(SkPaint::kRound_Join);
    canvas_->drawPath(path, p);
}

// ── 文字

// 设备空间的字形宽度之和
static float measureDevice(const char* s, SkFont& font, float trackingPx) {
    if (!s || !*s) return 0;
    size_t len = strlen(s);
    std::vector<SkGlyphID> gids(len + 4);
    int n = font.textToGlyphs(s, len, SkTextEncoding::kUTF8, gids.data(), (int)gids.size());
    if (n <= 0) return 0;
    std::vector<SkScalar> widths(n);
    font.getWidths(gids.data(), n, widths.data(), nullptr);
    float total = 0;
    for (int i = 0; i < n; i++) total += widths[i];
    if (trackingPx != 0) {
        // 按 code point 数而不是 glyph 数（中文场景 1:1，误差可忽略）
        int cp = 0;
        for (size_t i = 0; i < len; i += utf8Len((unsigned char)s[i])) cp++;
        total += trackingPx * (cp > 0 ? cp - 1 : 0);
    }
    return total;
}

float Renderer::textWidth(const char* s, float size, FW w, float tracking) const {
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    SkFont font(fonts_.face(w), size * fs * fontScale_);
    font.setSubpixel(true);
    return measureDevice(s, font, tracking * fs) / fs;
}

void Renderer::text(const char* s, float x, float y, float size, SkColor c, FW w, Align a,
                    float tracking) {
    if (!canvas_ || !s || !*s) return;
    size_t len = strlen(s);

    const float fs = fit_ > 0 ? fit_ : 1.0f;
    SkFont font(fonts_.face(w), size * fs * fontScale_);
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setSubpixel(true);
    font.setHinting(SkFontHinting::kSlight);

    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);

    // 文字在设备空间绘制，保证 ClearType 1:1（不被 canvas 矩阵缩放）。
    // 因此这里必须自己应用 fit_ 与居中偏移，否则窗口缩放时文字不会跟随。
    canvas_->save();
    canvas_->resetMatrix();

    float trackingPx = tracking * fs;
    float tw = measureDevice(s, font, trackingPx);
    float dx = x * fs + offX_;
    float dy = y * fs + offY_;
    if (a == Align::Center) dx -= tw * 0.5f;
    else if (a == Align::Right) dx -= tw;

    std::vector<SkGlyphID> gids(len + 4);
    int n = font.textToGlyphs(s, len, SkTextEncoding::kUTF8, gids.data(), (int)gids.size());

    if (n > 0) {
        // 注意：m130 的 drawGlyphs 内部**无条件解引用** positions，
        // 传 nullptr 会 access violation（实测 0xC0000005）。
        // 所以即使没有 letter-spacing，也要显式构造每个字形的坐标。
        std::vector<SkScalar> widths((size_t)n);
        font.getWidths(gids.data(), n, widths.data(), nullptr);
        std::vector<SkPoint> pos((size_t)n);
        float cx = dx;
        for (int i = 0; i < n; i++) {
            pos[(size_t)i] = SkPoint::Make(cx, dy);
            cx += widths[i] + (i + 1 < n ? trackingPx : 0.0f);
        }
        canvas_->drawGlyphs(n, gids.data(), pos.data(), SkPoint::Make(0, 0), font, p);
    }

    canvas_->restore();
}

void Renderer::icon(unsigned int codepoint, float cx, float cy, float size, SkColor c) {
    if (!canvas_) return;
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    SkFont font(fonts_.iconFace(), size * fs);
    font.setEdging(SkFont::Edging::kAntiAlias);
    font.setSubpixel(false);
    font.setHinting(SkFontHinting::kNormal);

    SkGlyphID gid = font.unicharToGlyph(codepoint);
    if (!gid) return;

    SkScalar adv = 0;
    font.getWidths(&gid, 1, &adv, nullptr);

    // 按墨迹包围盒居中：直接把 cy 当基线会让图标整体偏高约 0.35em，
    // 这是"图标错位"的根因。这里取真实 bounds 的中心对齐到 (cx, cy)。
    SkRect b{};
    float ox = cx * fs + offX_ - adv * 0.5f;
    float oy = cy * fs + offY_;
    font.getBounds(&gid, 1, &b, nullptr);
    if (!b.isEmpty()) {
        ox = cx * fs + offX_ - b.centerX();
        oy = cy * fs + offY_ - b.centerY();
    }

    const SkPoint pos = SkPoint::Make(ox, oy);
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);

    canvas_->save();
    canvas_->resetMatrix();
    canvas_->drawGlyphs(1, &gid, &pos, SkPoint::Make(0, 0), font, p);
    canvas_->restore();
}

void Renderer::textEllipsis(const char* s, float x, float y, float maxW, float size, SkColor c,
                            FW w, Align a, float tracking) {
    if (!s || !*s) return;
    if (maxW <= 0) return;
    float full = textWidth(s, size, w, tracking);
    if (full <= maxW) {
        text(s, x, y, size, c, w, a, tracking);
        return;
    }
    // 二分找最大可容纳长度（按 UTF-8 边界退让）
    std::string str(s);
    size_t lo = 0, hi = str.size();
    std::string best;
    while (lo <= hi && hi <= str.size()) {
        size_t mid = (lo + hi) / 2;
        // 退到 UTF-8 边界
        while (mid > 0 && mid < str.size() && ((unsigned char)str[mid] & 0xC0) == 0x80) mid--;
        std::string cand = str.substr(0, mid) + "…";
        if (textWidth(cand.c_str(), size, w, tracking) <= maxW) {
            best = cand;
            if (mid >= str.size()) break;
            // 必须保证 lo 前进：mid 会因 UTF-8 边界回退，直接 lo = mid+1 可能原地打转
            lo = std::max(lo + 1, mid + 1);
        } else {
            if (mid == 0) break;
            hi = std::min(hi - 1, mid - 1);
        }
    }
    if (best.empty()) best = "…";
    text(best.c_str(), x, y, size, c, w, a, tracking);
}

float Renderer::textBlock(const char* s, float x, float y, float maxW, float lineH, float size,
                          SkColor c, FW w) {
    if (!s) return 0;
    float cy = y;
    std::string cur;
    // 注意：局部变量不能叫 text —— 会遮蔽成员函数 Renderer::text，
    // 导致 text(cur.c_str(), ...) 报 “项不会计算为接受 N 个参数的函数”。
    std::string src(s);
    size_t i = 0;
    auto flush = [&]() {
        if (!cur.empty()) {
            text(cur.c_str(), x, cy, size, c, w);
            cy += lineH;
            cur.clear();
        }
    };
    while (i < src.size()) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '\n') {
            flush();
            i++;
            continue;
        }
        size_t n = utf8Len(ch);
        std::string piece = src.substr(i, n);
        std::string test = cur + piece;
        if (textWidth(test.c_str(), size, w) > maxW && !cur.empty()) {
            flush();
        }
        cur += piece;
        i += n;
    }
    flush();
    return cy - y;
}

// ════════════════════════════════════════════════
// 控件
// ════════════════════════════════════════════════

static SkColor dim(SkColor c, float k) {
    uint32_t a = (c >> 24) & 0xFF;
    uint32_t r = (uint32_t)(((c >> 16) & 0xFF) * k);
    uint32_t g = (uint32_t)(((c >> 8) & 0xFF) * k);
    uint32_t b = (uint32_t)((c & 0xFF) * k);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

void drawSwitch(Renderer& r, float x, float y, bool on, bool disabled) {
    const Theme& t = r.t();
    float k = disabled ? 0.4f : 1.0f;
    SkColor bg = on ? t.Lime : t.Card3;
    if (disabled) bg = dim(bg, k);
    r.fill(x, y, 34, 19, bg, 10);
    r.stroke(x, y, 34, 19, dim(t.Line, k), 10, 1);

    float knobX = on ? x + 34 - 13 - 3 : x + 3;
    r.circle(knobX + 6.5f, y + 9.5f, 6.5f, on ? (r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF)
                                                  : (SkColor)0xFFF7F8FA);
}

void drawSeg3(Renderer& r, float x, float y, float w, float h, const char* const* labels, int n,
              int sel, bool disabled) {
    const Theme& t = r.t();
    float k = disabled ? 0.4f : 1.0f;
    r.fill(x, y, w, h, dim(t.Sunken, k), 5);
    r.stroke(x, y, w, h, dim(t.Line, k), 5, 1);

    float segW = w / (float)n;
    for (int i = 0; i < n; i++) {
        float sx = x + segW * i;
        if (i == sel) {
            r.fill(sx + 1, y + 1, segW - 2, h - 2, dim(t.Card3, k), 4);
            r.text(labels[i], sx + segW * 0.5f, y + h * 0.5f + 4, 11, dim(t.LimeInk, k), FW::Bold,
                   Align::Center);
        } else {
            r.text(labels[i], sx + segW * 0.5f, y + h * 0.5f + 4, 11, dim(t.Ink3, k), FW::Regular,
                   Align::Center);
        }
        if (i > 0) r.vline(sx, y + 4, h - 8, dim(t.Line, k));
    }
}

void drawBtnPrimary(Renderer& r, float x, float y, float w, float h, const char* label,
                    bool hover) {
    const Theme& t = r.t();
    SkColor bg = hover ? dim(t.Lime, 0.92f) : t.Lime;
    r.fill(x, y, w, h, bg, 7);
    SkColor fg = r.dark() ? t.HiCard : (SkColor)0xFFFFFFFF;
    r.text(label, x + w * 0.5f, y + h * 0.5f + 4.5f, 13.5f, fg, FW::Medium, Align::Center);
}

void drawBtnSecondary(Renderer& r, float x, float y, float w, float h, const char* label,
                      bool hover) {
    const Theme& t = r.t();
    r.fill(x, y, w, h, hover ? t.Card2 : t.Card, 7);
    r.stroke(x, y, w, h, t.Line, 7, 1);
    r.text(label, x + w * 0.5f, y + h * 0.5f + 4.5f, 13.5f, t.Ink2, FW::Regular, Align::Center);
}

void drawBtnQuiet(Renderer& r, float x, float y, float w, float h, const char* label, bool hover) {
    const Theme& t = r.t();
    r.text(label, x + w * 0.5f, y + h * 0.5f + 4, 10.5f, hover ? t.Ink2 : t.Muted, FW::Regular,
           Align::Center);
}

void drawField(Renderer& r, float x, float y, float w, float h, const char* text,
               const char* placeholder, bool focused, bool error, Align a) {
    const Theme& t = r.t();
    r.fill(x, y, w, h, t.Sunken, 5);
    SkColor bc = error ? t.Coral : (focused ? t.Lime : t.Line);
    r.stroke(x, y, w, h, bc, 5, 1);

    bool empty = (!text || !*text);
    const char* show = empty ? (placeholder ? placeholder : "") : text;
    SkColor col = empty ? t.Faint : t.Ink2;

    float tx = (a == Align::Right) ? (x + w - 8) : (x + 8);
    float maxW = w - 16;
    r.textEllipsis(show, tx, y + h * 0.5f + 4, maxW, 11, col, FW::Regular, a);
}

void drawTag(Renderer& r, float x, float y, const char* text, SkColor bg, SkColor fg, float minW) {
    float tw = r.textWidth(text, 11.5f, FW::Medium);
    float w = std::max(minW, tw + 12);
    r.fill(x, y, w, 17, bg, 3);
    r.text(text, x + w * 0.5f, y + 12.5f, 11.5f, fg, FW::Medium, Align::Center);
}

} // namespace pt
