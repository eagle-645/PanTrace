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
#include "i18n.h"

namespace pt {

// ── 全局字号增补系数（2026-11-27）
//
// 用户反馈"全局字体适当加大一个字号"。设计稿里的正文字号偏小
// （9.5 / 10 / 10.5 / 11 / 11.5 px），看着吃力。
//
// 这里统一给**字形**乘一个系数（约一个小字号档位），而**不动布局**：
//   · 行高、控件高度、内边距保持原值，视觉密度不变（不会少显示行）
//   · 所有文本宽度都走 textWidth()，它也乘同一系数，因此右对齐、
//     居中、省略号截断都会自动跟上，不会错位
//   · 与 `ui.font_scale`（整体缩放，连控件一起放大）是两回事，两者相乘
//
// 1.06 ≈ 11.5px → 12.2px、9.5px → 10.1px：一眼能看出变大，
// 又不会撑破 25px 高的按钮 / 57px 高的设置行。
static constexpr float kTextBoost = 1.06f;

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

// 系统字体的默认族名（按优先级）。
//
// 为什么是这几个：Windows 10/11 的中文界面默认 UI 字体是「Microsoft YaHei UI」
// （DirectWrite 里叫 "Microsoft YaHei UI"，传统 GDI 名字是 "微软雅黑"）。
// 英文系统上它可能不存在，所以准备了一条回退链，最后才用 Arial / 内置字体。
static const char* kDefaultFamilies[] = {
    "Microsoft YaHei UI",
    "Microsoft YaHei",
    "Segoe UI",
    "Arial",
};

/// 枚举系统字体族名（UTF-8、去重、按字母序）。
/// 进程内只做一次：枚举几百个字体族要几十毫秒，设置页每帧都调会卡。
static const std::vector<std::string>& cachedFamilies() {
    static std::vector<std::string> s;
    static bool s_ready = false;
    if (s_ready) return s;

    s_ready = true;
    auto mgr = SkFontMgr_New_DirectWrite();
    if (mgr == nullptr) return s;

    const int n = mgr->countFamilies();
    s.reserve((size_t)n);
    for (int i = 0; i < n; i++) {
        // SkFontMgr::getFamilyName 直接给出 UTF-8 族名
        SkString fam;
        mgr->getFamilyName(i, &fam);
        if (!fam.isEmpty()) {
            std::string u8(fam.c_str(), fam.size());
            if (!u8.empty()) s.push_back(std::move(u8));
        }
    }
    std::sort(s.begin(), s.end());
    s.erase(std::unique(s.begin(), s.end()), s.end());
    return s;
}

std::vector<std::string> FontBank::systemFamilies() { return cachedFamilies(); }

void FontBank::init(const std::wstring& root, const std::string& family) {
    diag::stage("font:init-enter");
    reg_ = med_ = bold_ = icon_ = fallback_ = nullptr;
    embedded_ = false;
    usedFallback_ = false;
    family_.clear();

    // DirectWrite 后端（与系统字体回退链一致）
    diag::stage("font:before-mgr");
    auto mgr = SkFontMgr_New_DirectWrite();
    diag::stage("font:after-mgr");
    if (mgr == nullptr) {
        diag::stage("font:mgr-FAIL");
        return;
    }
    diag::stage("font:mgr-ok");

    // 图标字体：Win11 = Segoe Fluent Icons，Win10 = Segoe MDL2 Assets
    icon_ = mgr->matchFamilyStyle("Segoe Fluent Icons", SkFontStyle::Normal());
    if (!icon_) icon_ = mgr->matchFamilyStyle("Segoe MDL2 Assets", SkFontStyle::Normal());
    diag::stage(icon_ ? "font:icons-ok" : "font:icons-MISSING");

    // 缺字兜底字体：**始终**取一个含中文的系统字体，与用户选的字体无关。
    // 用户在设置里选 MingLiU-ExtB / Segoe Print 这类不含简体中文的字体时，
    // 中文靠它逐字渲染（见 glyphRunFor 的逐字回退）。
    for (const char* name : kDefaultFamilies) {
        fallback_ = mgr->matchFamilyStyle(name, SkFontStyle::Normal());
        if (fallback_) break;
    }

    // ── 1) 用户指定的字体族：优先用系统里真实的那个
    //
    // 以前这里**优先**加载软件根 `fonts/*.otf`（Noto Sans CJK），系统字体只是
    // 兜底。用户要求"字体全部替换为默认 + 设置里可选系统字体"，所以顺序反过来：
    //   用户选的系统字体 → 默认系统字体链 → 内置字体（仅当系统全没有时）
    if (!family.empty()) {
        auto t = mgr->matchFamilyStyle(family.c_str(), SkFontStyle::Normal());
        if (t) {
            reg_ = t;
            med_ = mgr->matchFamilyStyle(family.c_str(), SkFontStyle(500, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
            bold_ = mgr->matchFamilyStyle(family.c_str(), SkFontStyle::Bold());
            if (!med_) med_ = reg_;
            if (!bold_) bold_ = med_;
            family_ = family;
            diag::stage("font:user-family-ok");
            return;
        }
        // 字体名可能是中文名（"微软雅黑"），DirectWrite 也认；还是不认就回退
        usedFallback_ = true;
        diag::stage("font:user-family-MISSING");
    }

    // ── 2) 默认系统字体链
    diag::stage("font:before-default-chain");
    for (const char* name : kDefaultFamilies) {
        auto t = mgr->matchFamilyStyle(name, SkFontStyle::Normal());
        if (!t) continue;
        reg_ = t;
        med_ = mgr->matchFamilyStyle(name, SkFontStyle(500, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
        bold_ = mgr->matchFamilyStyle(name, SkFontStyle::Bold());
        if (!med_) med_ = reg_;
        if (!bold_) bold_ = med_;
        family_ = name;
        diag::stage("font:system-ok");
        return;
    }
    diag::stage("font:system-MISSING");

    // ── 3) 内置字体兜底（`fonts/` 里放了 Noto Sans CJK 时才用）
    const std::wstring dir = root + L"fonts\\";
    auto pick = [&](const wchar_t* base) -> sk_sp<SkTypeface> {
        auto f = tryLoad(mgr, dir + std::wstring(base) + L".otf");
        if (!f) f = tryLoad(mgr, dir + std::wstring(base) + L"-subset.otf");
        return f;
    };
    auto t1 = pick(L"NotoSansCJK-Regular");
    if (t1) {
        auto t2 = pick(L"NotoSansCJK-Medium");
        auto t3 = pick(L"NotoSansCJK-Bold");
        reg_ = t1;
        med_ = t2 ? t2 : t1;
        bold_ = t3 ? t3 : (t2 ? t2 : t1);
        embedded_ = true;
        usedFallback_ = true;
        family_ = "Noto Sans CJK (内置)";
        diag::stage("font:embedded-ok");
        return;
    }
    diag::stage("font:no-embedded-files");

    // ── 4) 最后兜底：任何可用字体
    // m130 没有 SkTypeface::MakeDefault()，用 font manager 给一个通用字体
    reg_ = mgr->legacyMakeTypeface("", SkFontStyle::Normal());
    if (!reg_) reg_ = mgr->matchFamilyStyle(nullptr, SkFontStyle::Normal());
    med_ = reg_;
    bold_ = reg_;
    usedFallback_ = true;
    family_ = "(系统默认)";
    diag::stage(reg_ ? "font:lastresort-ok" : "font:lastresort-FAIL");
}

std::vector<std::string> Renderer::fontFamilies() { return FontBank::systemFamilies(); }

sk_sp<SkTypeface> Renderer::faceForFamily(const std::string& family) {
    if (family.empty()) return fonts_.face(FW::Regular);
    auto mgr = SkFontMgr_New_DirectWrite();
    if (mgr == nullptr) return fonts_.face(FW::Regular);
    auto t = mgr->matchFamilyStyle(family.c_str(), SkFontStyle::Normal());
    return t ? t : fonts_.face(FW::Regular);
}

// 清空字形缓存（换字体/换字号后必须清，否则旧字形位图会被复用）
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
    // 记住软件根：换字体时还要用它找 `fonts/` 里的兜底字体
    root_ = root;
    // 界面字体先按默认系统字体加载；真实选择由 applyUiSettings 通过
    // setFontFamily() 落下来（那时才读到 ui.font_family）
    fonts_.init(root, "");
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
    theme_ = makeSkin(s, highContrast_);
}

void Renderer::setHighContrast(bool on) {
    if (highContrast_ == on) return;
    highContrast_ = on;
    theme_ = makeSkin(skin_, highContrast_);
    purgeCaches();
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

void Renderer::arcSeg(float cx, float cy, float r, float sw, float startPct, float sweepPct,
                      SkColor c, bool roundCap) {
    if (!canvas_ || r <= 0 || sw <= 0) return;
    if (sweepPct <= 0.0001f) return;
    if (sweepPct > 0.9999f) sweepPct = 0.9999f;
    const float start = -90.0f + 360.0f * startPct;
    const float sweep = 360.0f * sweepPct;
    SkRect oval = SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r);
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(sw);
    p.setStrokeCap(roundCap ? SkPaint::kRound_Cap : SkPaint::kButt_Cap);
    canvas_->drawArc(oval, start, sweep, false, p);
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
    /// 每个字形该用主字体还是回退字体绘制（0 = 主字体，1 = 回退字体）。
    /// 主字体缺字时（比如用户选了不含中文的英文字体）逐字回退，
    /// 否则整个界面会变成方框。
    std::vector<uint8_t> useFallback;
    float total = 0;
};

std::unordered_map<std::string, GlyphRun>& glyphCache() {
    static std::unordered_map<std::string, GlyphRun> s;
    return s;
}

/// 清空字形缓存。换字体 / 换字号后必须调用：
/// key 里带 typeface 指针，理论上换字体不会串，但旧条目会一直占内存，
/// 而且 Skia 自己的字形位图缓存（device 像素）也必须一起清。
void purgeGlyphCache() {
    glyphCache().clear();
    SkGraphics::PurgeFontCache();
    SkGraphics::PurgeResourceCache();
}

const GlyphRun& glyphRunFor(const char* s, size_t len, SkFont& font, float pxSize,
                            SkFont* fallbackFont) {
    auto& cache = glyphCache();
    char head[96];
    snprintf(head, sizeof head, "%p|%p|%.2f|", (void*)font.getTypeface(),
             fallbackFont ? (void*)fallbackFont->getTypeface() : nullptr, (double)pxSize);
    std::string key(head);
    key.append(s, len);

    auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    if (cache.size() > 8192) {
        cache.clear();
        it = cache.end();
    }

    GlyphRun run;

    // ── 逐字回退 ──
    //
    // 以前整串只用一个字体：用户选了一个不含中文的系统字体（比如
    // MingLiU-ExtB、Segoe Print），整个界面立刻变成方框。
    // 现在按码位检查主字体有没有这个字形，没有就用回退字体（微软雅黑），
    // 把字符串拆成若干段分别取字形，绘制时按段换字体。
    struct Seg {
        size_t beg = 0, end = 0;   // 字节范围
        bool fallback = false;
    };
    std::vector<Seg> segs;
    if (fallbackFont != nullptr) {
        size_t i = 0;
        while (i < len) {
            const unsigned char b = (unsigned char)s[i];
            const size_t step = utf8Len(b);
            if (step == 0 || i + step > len) break;
            unsigned int cp = 0;
            if (step == 1) cp = b;
            else if (step == 2) cp = ((unsigned int)(b & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
            else if (step == 3) cp = ((unsigned int)(b & 0x0F) << 12) |
                                     (((unsigned char)s[i + 1] & 0x3F) << 6) |
                                     ((unsigned char)s[i + 2] & 0x3F);
            else cp = ((unsigned int)(b & 0x07) << 18) |
                      (((unsigned char)s[i + 1] & 0x3F) << 12) |
                      (((unsigned char)s[i + 2] & 0x3F) << 6) |
                      ((unsigned char)s[i + 3] & 0x3F);

            const bool needFb = (font.unicharToGlyph(cp) == 0) &&
                                (fallbackFont->unicharToGlyph(cp) != 0);
            if (segs.empty() || segs.back().fallback != needFb) {
                if (!segs.empty()) segs.back().end = i;
                Seg sg;
                sg.beg = i;
                sg.end = len;
                sg.fallback = needFb;
                segs.push_back(sg);
            }
            i += step;
        }
    }
    if (segs.empty()) {
        Seg sg;
        sg.beg = 0;
        sg.end = len;
        sg.fallback = false;
        segs.push_back(sg);
    }

    run.gids.reserve(len + 4);
    for (const Seg& sg : segs) {
        const size_t segLen = sg.end - sg.beg;
        if (segLen == 0) continue;
        SkFont& f = (sg.fallback && fallbackFont) ? *fallbackFont : font;
        std::vector<SkGlyphID> tmp(segLen + 4);
        const int cnt = f.textToGlyphs(s + sg.beg, segLen, SkTextEncoding::kUTF8, tmp.data(),
                                       (int)tmp.size());
        if (cnt <= 0) continue;
        tmp.resize((size_t)cnt);
        run.gids.insert(run.gids.end(), tmp.begin(), tmp.end());
        run.useFallback.insert(run.useFallback.end(), (size_t)cnt, sg.fallback ? 1 : 0);
    }

    if (!run.gids.empty()) {
        // 字宽必须用各自字体的度量，否则回退段会与主段落错位
        run.widths.resize(run.gids.size());
        size_t idx = 0;
        for (const Seg& sg : segs) {
            const size_t segLen = sg.end - sg.beg;
            if (segLen == 0) continue;
            SkFont& f = (sg.fallback && fallbackFont) ? *fallbackFont : font;
            // 重新数一遍该段有几个字形
            size_t cnt = 0;
            for (size_t k = idx; k < run.useFallback.size(); k++) {
                if (run.useFallback[k] != (sg.fallback ? 1 : 0)) break;
                cnt++;
            }
            if (cnt == 0) continue;
            f.getWidths(run.gids.data() + idx, (int)cnt, run.widths.data() + idx, nullptr);
            idx += cnt;
        }
        for (float w : run.widths) run.total += w;
    }

    auto res = cache.emplace(std::move(key), std::move(run));
    return res.first->second;
}

// 设备空间的字宽（含 letter-spacing），走缓存
float measureCached(const char* s, SkFont& font, float pxSize, float trackingPx,
                    SkFont* fallbackFont) {
    if (!s || !*s) return 0;
    const size_t len = strlen(s);
    const GlyphRun& run = glyphRunFor(s, len, font, pxSize, fallbackFont);
    float total = run.total;
    if (trackingPx != 0 && !run.gids.empty()) {
        int cp = 0;
        for (size_t i = 0; i < len; i += utf8Len((unsigned char)s[i])) cp++;
        total += trackingPx * (cp > 0 ? cp - 1 : 0);
    }
    return total;
}
}  // namespace

void Renderer::setFontFamily(const std::string& family) {
    // 用"上次请求的族名"比较，不能用 fonts_.family()：用户选"系统默认"时
    // 请求值是空串，而生效族名是 "Microsoft YaHei UI"，两者永远不等，
    // 会导致每次 applyUiSettings 都重建一次 typeface（白掉几十毫秒）。
    if (family == requestedFamily_ && fontsLoaded_) return;

    requestedFamily_ = family;
    fontsLoaded_ = true;
    fonts_.init(root_, family);
    // 字形缓存与 Skia 的位图缓存都按 typeface 存，换字体必须清
    purgeGlyphCache();
    diag::stage(fonts_.usedFallback() ? "font:switch-fallback" : "font:switch-ok");
}

float Renderer::textWidthRaw(const char* s, float size, FW w, float tracking) const {
    if (!s) return 0;
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    const float px = size * fs * kTextBoost;
    SkFont font(fonts_.face(w), px);
    font.setSubpixel(true);
    SkFont fb(fonts_.fallbackFace(), px);
    fb.setSubpixel(true);
    return measureCached(s, font, px, tracking * fs, &fb) / fs;
}

float Renderer::textWidth(const char* s, float size, FW w, float tracking) const {
    if (!s) return 0;
    // 走与 text() 相同的翻译，保证"量出来的宽度"就是"画出来的宽度"
    const std::string txt = i18n::translate(s);
    const char* t = txt.c_str();
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    const float px = size * fs * kTextBoost;
    SkFont font(fonts_.face(w), px);
    font.setSubpixel(true);
    // 度量也要带缺字回退，否则含中文的串宽度会偏小、右对齐会错位
    SkFont fb(fonts_.fallbackFace(), px);
    fb.setSubpixel(true);
    return measureCached(t, font, px, tracking * fs, &fb) / fs;
}

void Renderer::textWithFace(const char* s, float x, float y, float size, SkColor c,
                            sk_sp<SkTypeface> tf, Align a) {
    if (!canvas_ || !s || !*s || tf == nullptr) return;
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    const float pxSize = size * fs * kTextBoost;

    SkFont font(tf, pxSize);
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setSubpixel(true);
    font.setHinting(SkFontHinting::kSlight);
    // 缺字兜底（预览任意外部字体时也不能出方框）
    SkFont fbFont(fonts_.fallbackFace(), pxSize);
    fbFont.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    fbFont.setSubpixel(true);

    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);

    canvas_->save();
    canvas_->resetMatrix();

    const size_t len = strlen(s);
    const GlyphRun& run = glyphRunFor(s, len, font, pxSize, &fbFont);
    float dx = x * fs + offX_;
    const float dy = y * fs + offY_;
    if (a == Align::Center) dx -= run.total * 0.5f;
    else if (a == Align::Right) dx -= run.total;

    const int n = (int)run.gids.size();
    if (n > 0) {
        std::vector<SkPoint> pos((size_t)n);
        float cx = dx;
        for (int i = 0; i < n; i++) {
            pos[(size_t)i] = SkPoint::Make(cx, dy);
            cx += run.widths[(size_t)i];
        }
        int begin = 0;
        while (begin < n) {
            const uint8_t flag = run.useFallback[(size_t)begin];
            int end = begin + 1;
            while (end < n && run.useFallback[(size_t)end] == flag) end++;
            SkFont& f = flag ? fbFont : font;
            canvas_->drawGlyphs(end - begin, run.gids.data() + begin, pos.data() + begin,
                                SkPoint::Make(0, 0), f, p);
            begin = end;
        }
    }
    canvas_->restore();
}

void Renderer::text(const char* s, float x, float y, float size, SkColor c, FW w, Align a,
                    float tracking, bool raw) {
    if (!canvas_ || !s || !*s) return;
    // 翻译结果必须活到函数结束：`s` 会指向它的缓冲区。
    //
    // 曾经写成在 if 块里声明局部 `txt` 再 `s = txt.c_str()` —— 块一结束
    // txt 就析构，s 立刻悬空，后面的 strlen(s) 读到已释放内存，
    // 表现为**大半个界面的文字全部消失**（2026-12-01 用户截图）。
    std::string owned;
    if (!raw) {
        owned = i18n::translate(s);
        s = owned.c_str();
    }
    if (!s || !*s) return;
    const size_t len = strlen(s);
    const float fs = fit_ > 0 ? fit_ : 1.0f;
    const float pxSize = size * fs * kTextBoost;

    SkFont font(fonts_.face(w), pxSize);
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setSubpixel(true);
    font.setHinting(SkFontHinting::kSlight);

    // 缺字回退字体（与该字号同参数，只是 typeface 换成含中文的系统字体）
    SkFont fbFont(fonts_.fallbackFace(), pxSize);
    fbFont.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    fbFont.setSubpixel(true);
    fbFont.setHinting(SkFontHinting::kSlight);

    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(c);

    // 文字在设备空间绘制，保证 ClearType 1:1（不被 canvas 矩阵缩放）。
    canvas_->save();
    canvas_->resetMatrix();

    const float trackingPx = tracking * fs;
    const GlyphRun& run = glyphRunFor(s, len, font, pxSize, &fbFont);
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
        // 按"主线/回退"分段绘制（同一段用同一字体，位置连续）
        int segBegin = 0;
        while (segBegin < n) {
            const uint8_t flag = run.useFallback[(size_t)segBegin];
            int segEnd = segBegin + 1;
            while (segEnd < n && run.useFallback[(size_t)segEnd] == flag) segEnd++;
            SkFont& f = flag ? fbFont : font;
            canvas_->drawGlyphs(segEnd - segBegin, run.gids.data() + segBegin,
                                pos.data() + segBegin, SkPoint::Make(0, 0), f, p);
            segBegin = segEnd;
        }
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

/// 不翻译的省略号绘制（用于逻辑键这类不能翻的串）
void Renderer::textEllipsisRaw(const char* s, float x, float y, float maxW, float size,
                               SkColor c, FW w, Align a, float tracking) {
    if (!s || !*s) return;
    if (maxW <= 0) return;
    float full = textWidthRaw(s, size, w, tracking);
    if (full <= maxW) {
        text(s, x, y, size, c, w, a, tracking, /*raw=*/true);
        return;
    }
    // 二分截断（与 textEllipsis 同算法，只是不翻译）
    std::string str(s);
    size_t lo = 0, hi = str.size();
    std::string best;
    while (lo <= hi && hi <= str.size()) {
        size_t mid = (lo + hi) / 2;
        while (mid > 0 && mid < str.size() && ((unsigned char)str[mid] & 0xC0) == 0x80) mid--;
        std::string cand = str.substr(0, mid) + "…";
        if (textWidthRaw(cand.c_str(), size, w, tracking) <= maxW) {
            best = cand;
            if (mid >= str.size()) break;
            lo = std::max(lo + 1, mid + 1);
        } else {
            if (mid == 0) break;
            hi = std::min(hi - 1, mid - 1);
        }
    }
    if (best.empty()) best = "…";
    text(best.c_str(), x, y, size, c, w, a, tracking, /*raw=*/true);
}

void Renderer::textEllipsis(const char* s, float x, float y, float maxW, float size, SkColor c,
                            FW w, Align a, float tracking) {
    if (!s || !*s) return;
    if (maxW <= 0) return;
    // 先翻译再截断：否则会按中文宽度算好、画出来却换成英文而溢出
    const std::string txt = i18n::translate(s);
    s = txt.c_str();
    if (!*s) return;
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
    // **先整段翻译，再折行**。
    //
    // 早期是在 flush() 里逐行调 text()（那里再翻译），折出来的每行都是半句话，
    // 查表永远不中 —— 右侧检查器的长段说明因此一直显示中文。
    // 折行宽度也必须用译文来量，否则英文比中文长会溢出。
    std::string owned = i18n::translate(s);
    float cy = y;
    std::string cur;
    // 注意：局部变量不能叫 text —— 会遮蔽成员函数 Renderer::text，
    // 导致 text(cur.c_str(), ...) 报 “项不会计算为接受 N 个参数的函数”。
    std::string src(owned);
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

// 分段控件的**按文字宽度分配**：
//
// 以前是 w / n 平均分 —— 5 段时每段等宽，但「明亮」2 字、「跟随系统」4 字，
// 结果短词两侧留白过多、长词几乎贴满边框，字距看着杂乱。
//
// 现在每段的宽度 = 该段文字宽 + 两侧等量内边距，文字居中。
// 这样无论各段长短，视觉留白都一样。
static void segWidths(Renderer& r, const char* const* labels, int n, float pad, float* ws) {
    // 中文宽字（≥3 字）额外给一点余量：4 字的「跟随系统」和 2 字的「明亮」
    // 用同一套 pad 时，长词看起来还是偏挤（字形本身占满）。
    // 按字数补 4px/字，超出 2 字的部分累加。
    for (int i = 0; i < n; i++) {
        const float tw = r.textWidth(labels[i], 11, FW::Bold);
        // 用文字宽度估字数：单字约 11px
        const float chars = tw / 11.0f;
        const float extra = chars > 2.0f ? (chars - 2.0f) * 4.0f : 0.0f;
        ws[i] = tw + pad * 2.0f + extra;
    }
}

/// 按各段文字算出控件应占的总宽（调用方用它决定控件宽，而不是写死百分比）。
float measureSegWidth(Renderer& r, const char* const* labels, int n, float minW) {
    float ws[8] = {0};
    segWidths(r, labels, n, 16.0f, ws);   // 13 是每段单侧内边距
    float sum = 0;
    for (int i = 0; i < n && i < 8; i++) sum += ws[i];
    return std::max(sum, minW);
}

void drawSeg3(Renderer& r, float x, float y, float w, float h, const char* const* labels, int n,
              int sel, bool disabled) {
    const Theme& t = r.t();
    float k = disabled ? 0.4f : 1.0f;
    r.fill(x, y, w, h, dim(t.Sunken, k), 5);
    r.stroke(x, y, w, h, dim(t.Line, k), 5, 1);

    // 先按文字宽算出各段"期望宽度"，再按比例摊到实际总宽 w 上。
    // 这样即使调用方给了比期望更窄的宽度，也还是按文字长短比例缩，
    // 而不是把长词压到贴边。
    float want[8] = {0};
    segWidths(r, labels, n, 16.0f, want);
    float sum = 0;
    for (int i = 0; i < n && i < 8; i++) sum += want[i];
    if (sum <= 0.0f) sum = 1.0f;
    const float scale = w / sum;

    float sx = x;
    for (int i = 0; i < n; i++) {
        const float segW = want[i] * scale;
        if (i == sel) {
            r.fill(sx + 1, y + 1, segW - 2, h - 2, dim(t.Card3, k), 4);
            // 选中段**不用 Bold** —— 4 字的「跟随系统」加粗后会明显比
            // 2 字的其它段更挤，5 段字重不一致看起来像排版坏了。
            // 改成 Medium + 更实的底色来区分选中态。
            r.text(labels[i], sx + segW * 0.5f, y + h * 0.5f + 3.8f, 11, dim(t.LimeInk, k),
                   FW::Medium, Align::Center);
        } else {
            r.text(labels[i], sx + segW * 0.5f, y + h * 0.5f + 3.8f, 11, dim(t.Ink3, k), FW::Regular,
                   Align::Center);
        }
        if (i > 0) r.vline(sx, y + 4, h - 8, dim(t.Line, k));
        sx += segW;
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
