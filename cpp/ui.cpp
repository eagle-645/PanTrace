// 渲染与字体实现
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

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

    // 取当前窗口 DPI。PerMonitorV2 下每个显示器各自一个 DPI，
    // 窗口跨屏时会收到 WM_DPICHANGED（见 App::wndProc），这里只取初始值。
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi == 0) dpi = 96;
    nativeScale_ = (forcedScale_ > 0.0f) ? forcedScale_ : (float)dpi / 96.0f;
    // 初值由 hidpi 开关决定（这时 AppState 还没读出来，默认 true =
    // 跟随显示器；真正的开关值在 create() 之后由 applyUiSettings 落下来）
    scale_ = hiDpi_ ? nativeScale_ : 1.0f;

    // ── 两个缓存的字节上限必须跟着 DPI 走
    //
    // 字形缓存里存的是**设备像素**的位图：DPI 从 100% 到 200%，同一个字号
    // 的字形位图面积翻 4 倍。写死 1 MB 在 200% 下会频繁淘汰、反复重栅格化，
    // 表现为"高 DPI 下滚动发涩、文字像蒙了一层"。
    // 这里按面积的平方放缩（2 MB × scale²），并保证下限 1 MB、上限 16 MB。
    const float areaK = std::max(1.0f, scale_ * scale_);
    const size_t resLimit = (size_t)std::min(16.0f * 1024 * 1024,
                                             2.0f * 1024 * 1024 * areaK);
    const size_t fontLimit = (size_t)std::min(8.0f * 1024 * 1024,
                                              1.0f * 1024 * 1024 * areaK);
    SkGraphics::SetResourceCacheTotalByteLimit(resLimit);
    SkGraphics::SetFontCacheLimit(fontLimit);
    diag::stage("renderer:caches-ok");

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

void Renderer::setDpiScale(float s) {
    if (s <= 0.05f) s = 1.0f;
    // 记下显示器真实（或 `--dpi` 模拟）比例，最终生效值由 hidpi 开关决定
    nativeScale_ = s;
    applyScale();
}

void Renderer::forceDpiScale(float s) {
    forcedScale_ = (s > 0.05f) ? s : 0.0f;
    UINT dpi = GetDpiForWindow(hwnd_);
    const float real = (dpi ? (float)dpi : 96.0f) / 96.0f;
    nativeScale_ = (forcedScale_ > 0.0f) ? forcedScale_ : real;
    applyScale();
}

void Renderer::setHiDpiEnabled(bool on) {
    if (hiDpi_ == on) return;
    hiDpi_ = on;
    applyScale();
}

void Renderer::setFontScale(float scale) {
    const float s = std::clamp(scale, 0.8f, 1.5f);
    if (std::fabs(s - fontScale_) < 0.001f) return;
    fontScale_ = s;
    // 直接改 fontScale_ 不会重排布局，必须再走一次 resize：
    // 它会用新的 fit_（= DPI × 字体缩放）重算 layout::W/H。
    resize(pxW_, pxH_);
}

void Renderer::applyScale() {
    // 高 DPI 开关关闭 → 逻辑单位直接等于设备像素（= 100%），
    // 高分屏上界面会显得小，但一屏能看到更多内容。
    const float target = hiDpi_ ? nativeScale_ : 1.0f;
    if (std::fabs(target - scale_) < 0.001f) return;
    scale_ = (target > 0.05f) ? target : 1.0f;
    // 用当前像素尺寸重算逻辑尺寸与画布（像素尺寸本身不变，所以不必重建 DIB）
    resize(pxW_, pxH_);
}

bool Renderer::resize(int pxW, int pxH) {
    if (pxW <= 0 || pxH <= 0) return false;

    // ── 先更新「逻辑尺寸 = 客户区像素 ÷ 生效比例」
    //
    // 关键改动：以前 fit_ = min(pxW/1440, pxH/900)，逻辑坐标恒为 1440×900，
    // 窗口拉大只是整体放大并居中（四周留白），控件一个像素都不变。
    // 现在 fit_ 就是「DPI 比例 × 字体缩放」：1 逻辑单位 = fit_ 个设备像素，
    // 逻辑尺寸跟着窗口走，布局按真实尺寸重排。
    //
    // `ui.font_scale` 走的就是这一条：字号和控件尺寸共用同一个系数，
    // 所以 150% 下文字变大、控件同步变大，不会互相压住。
    fit_ = (scale_ > 0.05f ? scale_ : 1.0f) * fontScale_;
    if (fit_ < 0.05f) fit_ = 1.0f;
    offX_ = 0;
    offY_ = 0;
    layout::setSize((float)pxW / fit_, (float)pxH / fit_);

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
    // 逻辑坐标 = 窗口真实尺寸（layout::W/H），矩阵只做 DPI 缩放，不做居中留白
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

void Renderer::pushTranslate(float dx, float dy) {
    if (!canvas_) return;
    canvas_->save();
    canvas_->translate(dx, dy);
}

void Renderer::popTranslate() {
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
    // 分隔线要的是「1 个设备像素」而不是「1 个逻辑像素」：100% 下两者相同，
    // 但 150% 下画 1 逻辑像素 = 1.5 个设备像素，抗锯齿会把一条线糊成两行灰。
    // hairY 已经把坐标吸附到半设备像素，这里把线宽同样换算成设备像素，
    // 两条约束才自洽（逻辑坐标下的线宽 = 1 设备像素 ÷ DPI 比例）。
    line(x, hairY(y), x + w, hairY(y), c, 1.0f / (fit_ > 0 ? fit_ : 1.0f));
}

void Renderer::vline(float x, float y, float h, SkColor c) {
    // 同 hline：线宽换算成 1 个设备像素，避免高 DPI 下竖线糊成两列
    line(hairX(x), y, hairX(x), y + h, c, 1.0f / (fit_ > 0 ? fit_ : 1.0f));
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
// ── 文字
//
// 字形缓存：同一段文字 + 同一字体/字号，`textToGlyphs` 和 `getWidths` 的结果
// 完全一样，但列表一帧要画几百段文字（每行 6 段 × 每屏 17 行 + 其余界面）。
// 实测整帧 31 ms、其中列表段 62 ms，几乎全耗在重复的字形解析上。
// 这里缓存一次，第二帧起就是纯查表。
//
// key = 字体指针 | 设备字号 | 文字。上限 8192 条，满了整体清空（够简单、
// 不会有内存泄漏；热路径命中率 >99%，清空的代价可忽略）。
namespace {
struct GlyphRun {
    std::vector<SkGlyphID> gids;
    std::vector<SkScalar> widths;
    float total = 0;
};

std::unordered_map<std::string, GlyphRun>& glyphCache() {
    static std::unordered_map<std::string, GlyphRun> s;
    return s;
}

const GlyphRun& glyphRunFor(const char* s, size_t len, SkFont& font, float pxSize) {
    auto& cache = glyphCache();
    char head[40];
    snprintf(head, sizeof head, "%p|%.2f|", (void*)font.getTypeface(), (double)pxSize);
    std::string key(head);
    key.append(s, len);

    auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    if (cache.size() > 8192) {
        cache.clear();
        it = cache.end();
    }

    GlyphRun run;
    run.gids.resize(len + 4);
    int n = font.textToGlyphs(s, len, SkTextEncoding::kUTF8, run.gids.data(), (int)run.gids.size());
    if (n > 0) {
        run.gids.resize((size_t)n);
        run.widths.resize((size_t)n);
        font.getWidths(run.gids.data(), n, run.widths.data(), nullptr);
        for (int i = 0; i < n; i++) run.total += run.widths[i];
    } else {
        run.gids.clear();
    }
    auto res = cache.emplace(std::move(key), std::move(run));
    return res.first->second;
}

// 设备空间的字宽（含 letter-spacing），走缓存
float measureCached(const char* s, SkFont& font, float pxSize, float trackingPx) {
    if (!s || !*s) return 0;
    const size_t len = strlen(s);
    const GlyphRun& run = glyphRunFor(s, len, font, pxSize);
    float total = run.total;
    if (trackingPx != 0 && !run.gids.empty()) {
        int cp = 0;
        for (size_t i = 0; i < len; i += utf8Len((unsigned char)s[i])) cp++;
        total += trackingPx * (cp > 0 ? cp - 1 : 0);
    }
    return total;
}
}  // namespace

float Renderer::textWidth(const char* s, float size, FW w, float tracking) const {
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    SkFont font(fonts_.face(w), size * fs);
    font.setSubpixel(true);
    return measureCached(s, font, size * fs, tracking * fs) / fs;
}

void Renderer::text(const char* s, float x, float y, float size, SkColor c, FW w, Align a,
                    float tracking) {
    if (!canvas_ || !s || !*s) return;
    const size_t len = strlen(s);
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    const float pxSize = size * fs;

    SkFont font(fonts_.face(w), pxSize);
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setSubpixel(true);
    font.setHinting(SkFontHinting::kSlight);

    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);

    // 文字在设备空间绘制，保证 ClearType 1:1（不被 canvas 矩阵缩放）。
    canvas_->save();
    canvas_->resetMatrix();

    const float trackingPx = tracking * fs;
    const GlyphRun& run = glyphRunFor(s, len, font, pxSize);
    float twDev = run.total;
    if (trackingPx != 0 && !run.gids.empty()) {
        int cp = 0;
        for (size_t i = 0; i < len; i += utf8Len((unsigned char)s[i])) cp++;
        twDev += trackingPx * (cp > 0 ? cp - 1 : 0);
    }

    float dx = x * fs + offX_;
    const float dy = y * fs + offY_;
    if (a == Align::Center) dx -= twDev * 0.5f;
    else if (a == Align::Right) dx -= twDev;

    const int n = (int)run.gids.size();
    if (n > 0) {
        // m130 的 drawGlyphs 内部**无条件解引用** positions，传 nullptr 会
        // access violation（实测 0xC0000005），所以必须显式构造坐标。
        std::vector<SkPoint> pos((size_t)n);
        float cx = dx;
        for (int i = 0; i < n; i++) {
            pos[(size_t)i] = SkPoint::Make(cx, dy);
            cx += run.widths[(size_t)i] + (i + 1 < n ? trackingPx : 0.0f);
        }
        canvas_->drawGlyphs(n, run.gids.data(), pos.data(), SkPoint::Make(0, 0), font, p);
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
