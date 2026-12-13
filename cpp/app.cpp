// 主窗口、消息循环、FFI 调用、命中测试
#include "app.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <dbt.h>   // WM_DEVICECHANGE / DEV_BROADCAST_VOLUME（P1-3 卷插拔）
#include <psapi.h> // EnumProcessModules：WM_CLOSE 诊断里列出已加载模块

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "diag.h"
#include "ffi.h"
#include "i18n.h"
#include "anim.h"
#include "json_lite.h"

namespace pt {
// 分隔条命中：侧栏右缘、检查器左缘，各 4px 热区（返回 1=侧栏 2=检查器）
static int hitSplitter(float x, float y) {
    if (y < layout::TopH) return 0;
    if (std::fabs(x - layout::SideW) <= 4.0f) return 1;
    if (std::fabs(x - layout::InspX) <= 4.0f) return 2;
    return 0;
}
} // namespace pt

namespace pt {

// ════════════════════════════════════════════════
// 界面语言（ui.language）
// ════════════════════════════════════════════════

const LangOption* langOptions() {
    // 顺序即菜单顺序，也是 Act::LangPick 的 arg：
    //   0 = 跟随系统（默认） / 1 = 简体中文 / 2 = 繁體中文 / 3 = English
    static const LangOption kOpts[] = {
        {"system", "使用系统设置", "推荐"},
        {"zh-CN", "简体中文", ""},
        {"zh-TW", "繁體中文", ""},
        {"en", "English", ""},
    };
    return kOpts;
}

int langOptionCount() { return 4; }

int langIndexOf(const std::string& code) {
    for (int i = 0; i < langOptionCount(); i++) {
        if (code == langOptions()[i].code) return i;
    }
    return 0;
}

std::string systemLanguage() {
    // GetUserDefaultUILanguage = 用户界面语言（不是区域格式），
    // 与"界面显示什么语言"最贴近。
    const LANGID id = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(id) == LANG_CHINESE) {
        switch (SUBLANGID(id)) {
            case SUBLANG_CHINESE_TRADITIONAL:
            case SUBLANG_CHINESE_HONGKONG:
            case SUBLANG_CHINESE_MACAU:
                return "zh-TW";
            default:
                return "zh-CN";   // 简体（含新加坡）
        }
    }
    return "en";
}

std::string effectiveLanguage(const std::string& selected) {
    if (selected.empty() || selected == "system") return systemLanguage();
    return selected;
}

/// 语言中文名（给提示文案用）
const char* langDisplayName(const std::string& code) {
    if (code == "zh-CN") return "简体中文";
    if (code == "zh-TW") return "繁體中文";
    if (code == "en") return "English";
    return "简体中文";
}

// ════════════════════════════════════════════════
// 工具
// ════════════════════════════════════════════════

std::string fmtInt(int64_t v) {
    char tmp[32];
    snprintf(tmp, sizeof tmp, "%lld", (long long)v);
    std::string s(tmp);
    // 千分位
    std::string out;
    int n = 0;
    for (int i = (int)s.size() - 1; i >= 0; i--) {
        out.insert(out.begin(), s[(size_t)i]);
        if (++n % 3 == 0 && i > 0 && s[(size_t)i - 1] != '-') out.insert(out.begin(), ',');
    }
    return out;
}

std::string fmtSize(uint64_t bytes) {
    const char* u[] = {"B", "KB", "MB", "GB", "TB"};
    double v = (double)bytes;
    int i = 0;
    while (v >= 1024.0 && i < 4) {
        v /= 1024.0;
        i++;
    }
    char tmp[32];
    if (v == (double)(long long)v) snprintf(tmp, sizeof tmp, "%.0f %s", v, u[i]);
    else snprintf(tmp, sizeof tmp, "%.1f %s", v, u[i]);
    return tmp;
}

std::string fmtDelta(int64_t d) {
    if (d == 0) return "0";
    char tmp[32];
    snprintf(tmp, sizeof tmp, "%s%s", d > 0 ? "+" : "-", fmtSize((uint64_t)(d > 0 ? d : -d)).c_str());
    return tmp;
}

std::string fmtTime(int64_t ms) {
    if (ms <= 0) return "--";
    time_t t = (time_t)(ms / 1000);
    tm lt{};
    localtime_s(&lt, &t);
    time_t nowT = time(nullptr);
    tm nt{};
    localtime_s(&nt, &nowT);
    char tmp[32];
    // 当天只显示时分（基准图里是 09:32 这种）
    if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday) {
        snprintf(tmp, sizeof tmp, "%02d:%02d", lt.tm_hour, lt.tm_min);
    } else {
        snprintf(tmp, sizeof tmp, "%02d-%02d %02d:%02d", lt.tm_mon + 1, lt.tm_mday, lt.tm_hour,
                 lt.tm_min);
    }
    return tmp;
}

std::string fmtAgo(int64_t ms) {
    if (ms <= 0) return "--";
    int64_t now = (int64_t)time(nullptr) * 1000;
    int64_t d = now - ms;
    if (d < 0) d = 0;
    if (d < 60'000) return i18n::translate("刚刚");
    if (d < 3'600'000) return std::to_string(d / 60'000) + i18n::translate("分钟前");
    if (d < 86'400'000) return std::to_string(d / 3'600'000) + i18n::translate("小时前");
    return std::to_string(d / 86'400'000) + "天前";
}

// FFI 两段式读取
template <class Fn, class Sz>
static bool fetch(Fn fn, Sz sz, std::string& out) {
    for (int i = 0; i < 3; i++) {
        int32_t need = sz();
        if (need <= 0) return false;
        out.resize((size_t)need + 1);
        int32_t got = fn(&out[0], (int32_t)out.size());
        if (got >= 0) {
            out.resize((size_t)got);
            return true;
        }
    }
    return false;
}

static std::string fetchFixed(int32_t (*fn)(char*, int32_t), int32_t cap = 64 * 1024) {
    std::string s((size_t)cap, '\0');
    int32_t got = fn(&s[0], cap);
    if (got < 0) return std::string();
    s.resize((size_t)got);
    return s;
}

// ════════════════════════════════════════════════
// 创建
// ════════════════════════════════════════════════

static const wchar_t* kClass = L"PanTraceMainWnd";
// 用户明确的退出意图。托盘菜单「退出」/ Ctrl+Q 会置位，WM_CLOSE 据此放行；
// 其它来源（注入的 IME / Restart Manager / taskkill）不置位，一律忽略。
static bool g_closingFromUser = false;

// ════════════════════════════════════════════════
// 系统托盘
// ════════════════════════════════════════════════
//
// 【为什么要有】监控工具跑起来后用户的动作是"最小化然后忘掉它"。
// 没有托盘就只能占着任务栏，或者关掉 —— 而关掉等于停止监控。
//
// 【图标为什么运行时画】仓库里没有 .ico。塞二进制进版本库要维护多尺寸，
// 不如按品牌色现画 16/32 两张，高 DPI 下由系统挑合适的那张。

static const UINT kTrayMsg = WM_APP + 10;
static const UINT kTrayId = 1;

HICON App::makeTrayIcon(int size) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size;          // 负数 = 自上而下
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(hdc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!color || !bits) return nullptr;

    const float c0 = (size - 1) * 0.5f;
    const float rOuter = size * 0.46f;
    const float rInner = size * 0.34f;
    auto* px = (uint32_t*)bits;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            const float dx = x - c0, dy = y - c0;
            const float d = sqrtf(dx * dx + dy * dy);
            float aOuter = (rOuter - d) / 1.5f;   // 1.5px 软边，圆不锯齿
            if (aOuter > 1) aOuter = 1;
            if (aOuter < 0) aOuter = 0;
            float aInner = (rInner - d) / 1.5f;
            if (aInner > 1) aInner = 1;
            if (aInner < 0) aInner = 0;
            const uint32_t edge = 0xFF1F3A2A;     // 深绿描边：浅色任务栏上也看得见
            const uint32_t core = 0xFF7CC576;     // 主题 Lime
            const float r = ((edge >> 16) & 0xFF) * (1 - aInner) + ((core >> 16) & 0xFF) * aInner;
            const float g = ((edge >> 8) & 0xFF) * (1 - aInner) + ((core >> 8) & 0xFF) * aInner;
            const float b = (edge & 0xFF) * (1 - aInner) + (core & 0xFF) * aInner;
            const uint32_t alpha = (uint32_t)(aOuter * 255.0f + 0.5f);
            px[y * size + x] = (alpha << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

void App::addTrayIcon() {
    if (trayAdded_ || !hwnd_) return;
    nid_ = {};
    nid_.cbSize = sizeof nid_;
    nid_.hWnd = hwnd_;
    nid_.uID = kTrayId;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = kTrayMsg;
    nid_.hIcon = makeTrayIcon(GetSystemMetrics(SM_CXSMICON));
    wcscpy_s(nid_.szTip, L"盘迹 PanTrace —— 正在后台监控");
    if (Shell_NotifyIconW(NIM_ADD, &nid_)) {
        trayAdded_ = true;
        diag::stage("tray:added");
    } else {
        diag::stage("tray:add-failed");
    }
}

void App::removeTrayIcon() {
    if (!trayAdded_) return;
    Shell_NotifyIconW(NIM_DELETE, &nid_);
    if (nid_.hIcon) DestroyIcon(nid_.hIcon);
    nid_.hIcon = nullptr;
    trayAdded_ = false;
    diag::stage("tray:removed");
}

void App::restoreFromTray() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_SHOW);
    ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
    diag::stage("tray:restore");
}

void App::showTrayMenu() {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    const bool running = (st.scanState == ScanState::Running);
    const bool paused = (st.scanState == ScanState::Paused);

    AppendMenuW(m, MF_STRING, 1, L"显示主窗口");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    if (running) {
        AppendMenuW(m, MF_STRING, 2, L"取消扫描");
    } else if (paused) {
        AppendMenuW(m, MF_STRING, 4, L"继续扫描");
    } else {
        AppendMenuW(m, MF_STRING, 4, L"立即扫描");
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 5, L"退出 盘迹");

    POINT pt{};
    GetCursorPos(&pt);
    // 必须先 SetForegroundWindow，否则点菜单外面不会消失（经典 Win32 坑）
    SetForegroundWindow(hwnd_);
    const UINT cmd = (UINT)TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                          pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    PostMessageW(hwnd_, WM_NULL, 0, 0);

    switch (cmd) {
        case 1: restoreFromTray(); break;
        case 2: cancelScan(); break;
        case 4: startScan(); break;
        case 5:
            g_closingFromUser = true;
            removeTrayIcon();
            DestroyWindow(hwnd_);
            break;
        default: break;
    }
}

bool App::create(HINSTANCE inst, const std::wstring& root) {
    diag::stage("create:begin");
    inst_ = inst;
    rootDir = root;

    // exe 目录（软件根）
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring p(exe);
    size_t slash = p.find_last_of(L"\\/");
    exeDir = (slash == std::wstring::npos) ? L"." : p.substr(0, slash);

    // 窗口类
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &App::wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc)) return false;
    diag::stage("create:class-ok");

    // 单实例互斥（§8.1）
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Global\\PanTrace.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND prev = FindWindowW(kClass, nullptr);
        if (prev) {
            ShowWindow(prev, SW_RESTORE);
            SetForegroundWindow(prev);
        }
        return false;
    }

    // 按 DPI 算窗口尺寸
    //
    // `--dpi` 强制时用它的比例（验收高 DPI 渲染），否则跟随系统 DPI：
    // 窗口尺寸 = 逻辑尺寸 × DPI 比例，这样 100%/150%/200% 下看到的是
    // **同样多的信息量**，只是物理像素多少不同 —— 这是高 DPI 适配的正确做法。
    UINT dpi = GetDpiForSystem();
    float scale = (float)dpi / 96.0f;
    if (dpiOverride > 0.05f) scale = dpiOverride;
    const float lw = winW > 0 ? (float)winW : layout::W;
    const float lh = winH > 0 ? (float)winH : layout::H;
    RECT rc{0, 0, (LONG)std::lround(lw * scale), (LONG)std::lround(lh * scale)};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    int ww = rc.right - rc.left;
    int wh = rc.bottom - rc.top;

    hwnd_ = CreateWindowExW(0, kClass, L"盘迹 PanTrace", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                            CW_USEDEFAULT, ww, wh, nullptr, nullptr, inst, this);
    if (!hwnd_) return false;
    diag::stage("create:window-ok");

    loadPaneWidths();   // 先恢复面板宽度，再初始化渲染器（尺寸无关，但顺序更直观）

    if (!r.init(hwnd_, (int)layout::W, (int)layout::H, rootDir + L"\\")) return false;
    diag::stage("create:renderer-ok");
    // --dpi 在 init 之后应用：init 会按真实 DPI 建画布，这里再按强制比例重算一次
    if (dpiOverride > 0.05f) r.forceDpiScale(dpiOverride);
    // 用真实客户区尺寸做第一次布局（init 里的 1440×900 只是设计基准）
    {
        RECT crc{};
        GetClientRect(hwnd_, &crc);
        if (crc.right > 0 && crc.bottom > 0)
            r.resize((int)crc.right, (int)crc.bottom);
    }

    // 初始化后端（配置路径交给 Rust，由它自己解析软件根）
    std::wstring cfg = rootDir + L"\\config.json";
    std::string cfgU8;
    {
        int n = WideCharToMultiByte(CP_UTF8, 0, cfg.c_str(), -1, nullptr, 0, nullptr, nullptr);
        cfgU8.resize((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, cfg.c_str(), -1, &cfgU8[0], n, nullptr, nullptr);
        if (!cfgU8.empty() && cfgU8.back() == '\0') cfgU8.pop_back();
    }
    int32_t rc0 = pt_init_ex(cfgU8.c_str(), dbOverride.empty() ? nullptr : dbOverride.c_str());
    backendReady = (rc0 == 0);
    diag::stage(backendReady ? "create:pt_init-ok" : "create:pt_init-FAIL");
    if (!backendReady) {
        std::string err(1024, '\0');
        int32_t n = pt_last_error(&err[0], (int32_t)err.size());
        if (n > 0) {
            err.resize((size_t)n);
            lastError = err;
        } else {
            lastError = "后端初始化失败（错误码 " + std::to_string(rc0) + "）";
        }
        MessageBoxW(hwnd_, pt::utf8ToW(lastError).c_str(), L"盘迹 PanTrace", MB_ICONERROR | MB_OK);
    }

    if (backendReady) {
        refreshSettings();
        diag::stage("create:r-settings");
        refreshSummary();
        diag::stage("create:r-summary");
        refreshNav();
        diag::stage("create:r-nav");
        refreshChanges();
        diag::stage("create:r-changes");
        refreshBoard();
        diag::stage("create:r-board");
        refreshLogs();
        diag::stage("create:r-logs");
    }

    // 启动时按 ui-state.json 里的皮肤初始化（默认明亮）。
    // 顺带同步标题栏 —— applyTheme 只在点击/同步设置时才走，不在这里补一次的话
    // 标题栏会停在系统默认色。
    applySkin(st.skin);

    // 启动即建托盘：即使窗口在前台，用户也知道"它在后台跑着"。
    // 创建失败（Explorer 未就绪等）不影响主流程，只是暂时没有托盘。
    addTrayIcon();
    // 允许把文件/目录拖进窗口 → 在列表里定位到它。
    DragAcceptFiles(hwnd_, TRUE);

    SetTimer(hwnd_, 1, 150, nullptr);   // 扫描进度轮询
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    return true;
}

int App::run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    KillTimer(hwnd_, 1);
    if (backendReady) pt_shutdown();
    r.shutdown();
    return (int)msg.wParam;
}

LRESULT CALLBACK App::wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    // 本次关闭请求是否来自"用户的关闭意图"（标题栏 ✕ / Alt+F4 / 任务栏
    // 「关闭窗口」/ 系统关机）。只有走过 WM_SYSCOMMAND(SC_CLOSE) 或
    // WM_QUERYENDSESSION 才置位 —— 直接收到的 WM_CLOSE 一律当杂散消息忽略。
    //
    // 用文件级静态量而不是 App 成员：单实例程序（有全局互斥量），
    // 不需要按窗口区分；也避免了改 app.h 后必须全量重编。
    App* self = nullptr;
    if (m == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)l;
        self = (App*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->hwnd_ = h;
    } else {
        self = (App*)GetWindowLongPtrW(h, GWLP_USERDATA);
    }
    if (!self) return DefWindowProcW(h, m, w, l);

    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(h, &ps);
            self->draw();
            self->r.endFrame(hdc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE: {
            if (w != SIZE_MINIMIZED) {
                // 客户区像素 → 逻辑尺寸（÷ DPI 比例）由 Renderer::resize 负责，
                // 它会顺带重算 layout（侧栏/检查器/列表高度全部跟随）。
                self->r.resize((int)LOWORD(l), (int)HIWORD(l));
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_GETMINMAXINFO: {
            // 低于这个尺寸界面就没法排了（主区 + 侧栏 + 检查器挤不开）。
            // 以前没有这条，用户可以拖到 200×100，整个界面被裁掉一半。
            //
            // 注意要同时乘字体缩放：`ui.font_scale` 是整体缩放（150% 时布局
            // 需要的像素宽度也是 1.5 倍），只乘 DPI 会让窗口能拖到比布局还小。
            auto* mmi = reinterpret_cast<MINMAXINFO*>(l);
            if (mmi) {
                UINT dpi = GetDpiForWindow(h);
                float s = (float)(dpi ? dpi : 96) / 96.0f;
                // 字体缩放同样乘进去（与 hidpi 开关无关：fit_ = 比例 × fontScale）
                float fs = self->r.fontScale();
                if (fs < 1.0f) fs = 1.0f;   // 缩小字号不需要把窗口限制得更小
                mmi->ptMinTrackSize.x =
                    (LONG)std::lround(layout::MinW * s * fs);
                mmi->ptMinTrackSize.y =
                    (LONG)std::lround(layout::MinH * s * fs);
            }
            return 0;
        }
        case WM_DPICHANGED: {
            RECT* pr = (RECT*)l;
            // ⚠ WM_DPICHANGED 的 wParam 是「新 DPI」，lParam 是系统建议的新窗口矩形。
            //
            // 以前这里用 GetDpiForWindow(h) 取比例 —— 但这条消息到达时窗口还没
            // 挪到新显示器/还没应用新 DPI，GetDpiForWindow 返回的仍是**旧值**，
            // 等于把旧比例又设了一遍，跨屏拖窗口时界面永远不跟着缩放。
            // 现在直接用 wParam 的高 16 位（Y DPI）。
            UINT newDpi = HIWORD(w);
            if (newDpi == 0) newDpi = GetDpiForWindow(h);
            SetWindowPos(h, nullptr, pr->left, pr->top, pr->right - pr->left, pr->bottom - pr->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            // 先更新 DPI 比例再重排，否则逻辑尺寸会按旧比例算错一档
            self->r.setDpiScale((float)newDpi / 96.0f);
            self->applyTheme(self->st.dark);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            float mx = 0, my = 0;
            self->r.toLogical((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l), &mx, &my);
            self->onMouseMove(mx, my);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            float mx = 0, my = 0;
            self->r.toLogical((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l), &mx, &my);
            self->onMouseDown(mx, my);
            return 0;
        }
        case WM_LBUTTONUP: {
            float mx = 0, my = 0;
            self->r.toLogical((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l), &mx, &my);
            self->onMouseUp(mx, my);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            float mx = 0, my = 0;
            self->r.toLogical((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l), &mx, &my);
            for (auto& it : self->hits) {
                if (it.contains(mx, my) && it.act == Act::SelectRow) {
                    // 双击 → 定位
                    for (auto& g : self->groups)
                        for (auto& row : g.rows)
                            if (row.fileId == it.arg) self->locate(row.name.empty() ? "" : "");
                    break;
                }
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(h, &pt);
            float mx = 0, my = 0;
            self->r.toLogical((float)pt.x, (float)pt.y, &mx, &my);
            self->onMouseWheel(mx, my, GET_WHEEL_DELTA_WPARAM(w));
            return 0;
        }
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            // Ctrl+Q = 退出（唯一不经过托盘的键盘退出路径）
            if (ctrl && w == 'Q') {
                g_closingFromUser = true;
                self->removeTrayIcon();
                DestroyWindow(h);
                return 0;
            }
            self->onKey((int)w, ctrl);
            // 【必须透传】自绘窗口如果直接 return 0，中文输入法（IME）收不到
            // 方向键/退格等按键，无法维护组合状态 —— 表现就是"退格删不掉字"
            // 和"候选框不跟随光标"。DefWindowProc 会把这些转给活动 IME。
            // 我们的 onKey 已经处理过编辑逻辑，这里透传不会造成重复删除
            // （IME 只在组合态才会消费按键）。
            return DefWindowProcW(h, m, w, l);
        }
        // ── 托盘图标回调 ───────────────────────────────────────
        // 左键单击 / 双击 = 还原窗口；右键 = 弹出菜单。
        case kTrayMsg: {
            switch (LOWORD(l)) {
                case WM_LBUTTONUP:
                case WM_LBUTTONDBLCLK:
                    self->restoreFromTray();
                    break;
                case WM_RBUTTONUP:
                case WM_CONTEXTMENU:
                    self->showTrayMenu();
                    break;
                default: break;
            }
            return 0;
        }
        // 搜索框真正可输入：字符走 WM_CHAR（含中文输入法上屏），
        // 退格 / Esc / Enter 在 onKey 里处理。
        // ── 拖放文件进来：在列表里定位到该文件 ─────────────────
        // 多选没有明确语义（一屏没法同时定位多个），取第一个。
        case WM_DROPFILES: {
            HDROP drop = (HDROP)w;
            if (DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) > 0) {
                wchar_t buf[1024]{};
                if (DragQueryFileW(drop, 0, buf, (UINT)(sizeof buf / sizeof buf[0])) > 0) {
                    self->focusPath(pt::wToUtf8(buf));
                }
            }
            DragFinish(drop);
            return 0;
        }
        case WM_CHAR: {
            self->handleTextChar((wchar_t)w);
            // 同样透传：非组合态下 DefWindowProc 对 WM_CHAR 基本无副作用，
            // 但组合态时它负责把字符交给 IME 缓冲。
            return DefWindowProcW(h, m, w, l);
        }
        // ── IME 定位 ────────────────────────────────────────────
        //
        // 【顺序是关键】必须先让 DefWindowProc 处理完，**再**设置位置。
        // DefWindowProc 对 WM_IME_STARTCOMPOSITION 的默认处理会重置组合
        // 窗口位置（它按"窗口有没有系统 caret"来推），先设置会被它冲掉。
        // 上一版就是"先 set 后 passthrough"，所以代码看着对、候选框还是飘。
        case WM_IME_STARTCOMPOSITION: {
            const LRESULT r0 = DefWindowProcW(h, m, w, l);
            self->updateImePos(h);
            return r0;
        }
        // 组合过程中光标随拼音变长而移动，每次都要跟一次
        case WM_IME_COMPOSITION: {
            const LRESULT r0 = DefWindowProcW(h, m, w, l);
            if (l & GCS_COMPSTR) self->updateImePos(h);
            return r0;
        }
        // 候选列表打开 / 翻页时再补一次，防止输入法自己挪位置
        case WM_IME_NOTIFY: {
            const LRESULT r0 = DefWindowProcW(h, m, w, l);
            if (w == IMN_OPENCANDIDATE || w == IMN_CHANGECANDIDATE) self->updateImePos(h);
            return r0;
        }
        // 窗口失焦：把系统 caret 收起来。
        // CreateCaret/ShowCaret 是进程级状态，窗口切到后台后它不会自己消失，
        // 会残留在屏幕上（用户看到"不是输入框的地方有条竖线"）。
        case WM_KILLFOCUS:
            if (self->caretCreated_) HideCaret(h);
            return 0;
        case WM_TIMER:
            if (w == 1) self->tick();
            else if (w == 2) self->tickAnim();   // 页面切换动画帧（仅动画期间存在）
            return 0;
        // 系统切深浅色时会广播 WM_SETTINGCHANGE，lParam 指向 "ImmersiveColorSet"。
        // 只有当前选的是"跟随系统"才需要重绘，否则用户的自选皮肤不该被系统改掉。
        case WM_SETTINGCHANGE: {
            // lParam 可能是不同区段名，也可能是空（= 所有设置都变了）。
            const wchar_t* sect = (const wchar_t*)l;
            const bool any = (sect == nullptr || sect[0] == L'\0');
            if (any || wcscmp(sect, L"ImmersiveColorSet") == 0) {
                self->onOsThemeChanged();
            }
            if (any || wcscmp(sect, L"Accessibility") == 0) {
                self->refreshOsAccessibility();
            }
            return 0;
        }
        // 卷插拔（P1-3）：U 盘/移动硬盘插入或卸载后，重启后台监控重新枚举卷。
        // 只响应卷设备 + ARRIVAL/REMOVECOMPLETE，其他设备广播交给默认处理。
        // 重启是异步的（Rust 侧换停止标志再挂监控），这里不阻塞 UI。
        case WM_DEVICECHANGE: {
            if (w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) {
                auto* hdr = reinterpret_cast<DEV_BROADCAST_HDR*>(l);
                if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_VOLUME) {
                    pt_restart_monitor();
                }
            }
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(l) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(h, &pt);
                float mx = 0, my = 0;
                self->r.toLogical((float)pt.x, (float)pt.y, &mx, &my);
                // 分隔条优先：拖动/悬停给左右箭头
                if (self->st.dragPane != 0 || hitSplitter(mx, my) != 0) {
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                    return TRUE;
                }
                // 任何登记了动作的区域都给手型（按钮/导航/列表行/滚动条…）
                if (self->st.dragScroll != 0) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                for (auto& it : self->hits) {
                    if (it.act != Act::None && it.contains(mx, my)) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
            }
            return DefWindowProcW(h, m, w, l);
        }
        case WM_DESTROY:
            // 诊断：退出路径留痕。曾经遇到"程序自己退出（exit=0）"，
            // 只有记下 WM_CLOSE / 会话结束 / WM_DESTROY 谁先到才能定位。
            diag::stage("win:destroy");
            // 托盘图标必须显式删，否则进程退出后会在托盘里留一个死图标
            self->removeTrayIcon();
            PostQuitMessage(0);
            return 0;
        case WM_QUERYENDSESSION:
            // 系统关机/注销：这是合法的关闭意图
            g_closingFromUser = true;
            diag::stage("win:queryendsession");
            return TRUE;
        case WM_ENDSESSION:
            diag::stage(w ? "win:endsession-true" : "win:endsession-false");
            return 0;
        case WM_SYSCOMMAND: {
            // 只有经过**系统菜单**的关闭才算"用户真的要关"：
            // 标题栏 ✕、Alt+F4、任务栏右键「关闭窗口」都会先发
            // WM_SYSCOMMAND(SC_CLOSE)，再转成 WM_CLOSE。
            //
            // 为什么要这么绕：2026-11-25 挂机验收抓到一个真实现象 ——
            // 第三方输入法（Chatterfly）的 TSF 组件注进本进程后，会在
            // 某些时刻**直接发一个 WM_CLOSE**，程序就"自己退出（exit=0）"了。
            // diag 里 `win:close` 前一刻加载的模块正是
            // `ChatterflyTSF.ime` / `voice_input_bundle64.dll` / `d2d1.dll`。
            // 用户体感就是"程序莫名其妙没了"。
            //
            // 现在：WM_SYSCOMMAND(SC_CLOSE) → 标记后再放行到 WM_CLOSE；
            // 直接来的 WM_CLOSE 一律忽略并留痕。
            // 【0.1.5 行为变更】标题栏 ✕ / Alt+F4 = **收到托盘**，不退出。
            //
            // 监控工具的价值在"长期在后台看着"：以前点 ✕ 直接退出，后台
            // 监控跟着停，等于一关就失去监控能力。现在收到托盘继续跑。
            // 真退出走托盘菜单「退出」或 Ctrl+Q —— 那条路径会置位
            // g_closingFromUser，WM_CLOSE 才放行。
            const UINT sc = (UINT)(w & 0xFFF0);
            if (sc == SC_CLOSE || sc == SC_MINIMIZE) {
                diag::stage(sc == SC_CLOSE ? "win:sysclose-to-tray" : "win:minimize-to-tray");
                self->addTrayIcon();
                ShowWindow(h, SW_HIDE);
                if (sc == SC_CLOSE && !self->trayHintShown_) {
                    self->trayHintShown_ = true;
                    self->setToast("已收到系统托盘，监控继续运行。要退出请右键托盘图标。");
                }
                return 0;
            }
            return DefWindowProcW(h, m, w, l);
        }
        case WM_CLOSE: {
            // 不是用户意图（没经过系统菜单）→ 忽略这次关闭请求。
            //
            // 这类杂散 WM_CLOSE 常见来源：注入到本进程的第三方 IME/安全软件
            // 组件、Restart Manager、以及 `taskkill`（不带 /F）。
            // 直接退出会让用户以为程序崩了，所以这里只留痕、不关窗。
            if (!g_closingFromUser) {
                diag::stage("win:close-ignored");
                return 0;
            }
            g_closingFromUser = false;

            // 诊断：**谁让我们关的**（把当时加载的模块名全记下来）。
            // 正常只有 PanTrace.exe + 系统 DLL ≈ 38 个；多出一批陌生 DLL
            // （输入法 / 安全软件 / WER）时一眼能看出是谁。
            diag::stage("win:close");
            HMODULE mods[256];
            {
                DWORD need = 0;
                if (EnumProcessModules(GetCurrentProcess(), mods, (DWORD)sizeof mods, &need)) {
                    const DWORD n = need / sizeof(HMODULE);
                    char line[160];
                    snprintf(line, sizeof line, "close:modules=%lu", (unsigned long)n);
                    diag::stage(line);
                    for (DWORD i = 0; i < n && i < 256; i++) {
                        wchar_t full[MAX_PATH]{};
                        if (!GetModuleFileNameW(mods[i], full, MAX_PATH)) continue;
                        char u8[MAX_PATH * 3]{};
                        int cn = WideCharToMultiByte(CP_UTF8, 0, full, -1, u8,
                                                     (int)sizeof u8 - 1, nullptr, nullptr);
                        if (cn > 0) diag::stage(u8);
                    }
                }
            }
            return DefWindowProcW(h, m, w, l);
        }
        default:
            return DefWindowProcW(h, m, w, l);
    }
}

// ════════════════════════════════════════════════
// 绘制
// ════════════════════════════════════════════════

// ════════════════════════════════════════════════
// --demo：设计稿数据（仅用于 UI 比对，不落库）
// ════════════════════════════════════════════════

void App::loadDemo() {
    demoMode = true;
    const int64_t now = (int64_t)time(nullptr);
    const int64_t t0 = now - 2 * 60;   // 约"2 分钟前"

    // ── 屏 06 报表样例
    //
    // 设计稿需要有"有起伏"的曲线才看得出效果；真实库里往往只有一天的几百条，
    // 画出来就一根柱子看不出设计意图。仅 --demo 生效，不写数据库。
    {
        report = ReportData();
        report.days = 7;
        // 30 天样例；--demo 默认窗口 14 天，只取尾部 14 个
        static const int kAdd[30] = {12, 8, 21, 34, 18, 9, 6, 15, 26, 41, 22, 11, 7, 168, 14,
                                     9,  23, 31, 16, 8,  5, 12, 29, 36, 19, 10, 6, 18, 27, 44};
        static const int kMod[30] = {3, 2, 6, 9, 5, 3, 2, 4, 7, 11, 6, 3, 2, 38, 5,
                                     3, 8, 10, 6, 4, 2, 5, 9, 12, 7, 4, 3, 6, 8, 13};
        static const int kDel[30] = {1, 0, 2, 4, 2, 1, 1, 2, 3, 5, 3, 1, 1, 15, 2,
                                     1, 3, 4, 2, 1, 1, 2, 4, 5, 3, 1, 1, 3, 4, 6};
        for (int i = 16; i < 30; i++) {
            report.kindTrend[0].push_back(kAdd[i]);
            report.kindTrend[1].push_back(kMod[i]);
            report.kindTrend[2].push_back(kDel[i]);
            report.trend.push_back(kAdd[i] + kMod[i] + kDel[i]);
        }
        report.kinds[0] = 378;
        report.kinds[1] = 96;
        report.kinds[2] = 31;
        report.kinds[3] = 12;
        report.verdicts = {
            {"high", 18}, {"mid", 42}, {"low", 96}, {"whitelist", 210}, {"noise", 12}};
        report.exts = {{"dll", 118}, {"tmp", 74}, {"png", 46}, {"log", 29}, {"ini", 11}};
        report.dirs = {{"C:\\Users\\Chen\\AppData\\Local", 199},
                       {"C:\\Users\\Chen\\Pictures", 73},
                       {"C:\\Users\\Chen\\Desktop", 71},
                       {"C:\\Users\\Chen\\Documents", 32},
                       {"C:\\Users\\Chen\\Downloads", 21}};
        report.dbMb = 46;
        report.baseline = 345607;
        report.changes = 517;
        report.hashCount = 288;
        report.hashBytes = 1234567890;
        // 上一周期（环比）：故意做出一升一降，方便看 +/- 效果
        report.prev[0] = 331;
        report.prev[1] = 88;
        report.prev[2] = 47;
        report.prev[3] = 9;
    }

    summary = Summary{};
    summary.prevAdd = 1604;
    summary.prevMod = 318;
    summary.prevDel = 1297;
    summary.renamed = 12;
    summary.reviewTotal = 4;
    summary.reviewHigh = 3;
    summary.reviewMid = 1;
    summary.baseline = 345607;
    summary.lastScanMs = 11200;
    summary.lastScanTs = t0;
    summary.nextScanMin = 5;

    // ── 屏 02 待复核：完全照抄基准图 02 的四张卡 + 归档 + 折叠 + 右侧面板
    board = Board{};
    board.high = 3;
    board.mid = 1;
    board.ignored = 0;
    board.quotaCap = 20;
    board.quotaUsed = 4;
    board.quotaPct = 20;
    board.oldestHours = 4;
    {
        auto mk = [&](const char* id, const char* lv, const char* title, const char* path,
                      const char* sizeT, const char* typeT, const char* signT, const char* srcT,
                      int64_t ts, uint64_t size) {
            ReviewCard c;
            c.id = id;
            c.level = lv;
            c.title = title;
            c.path = path;
            c.sizeText = sizeT;
            c.typeText = typeT;
            c.signText = signT;
            c.srcText = srcT;
            c.ts = ts;
            c.size = size;
            board.cards.push_back(c);
        };
        tm d1{};
        time_t t1 = now;
        localtime_s(&d1, &t1);
        d1.tm_hour = 8; d1.tm_min = 44; d1.tm_sec = 0;
        int64_t ts1 = (int64_t)mktime(&d1) * 1000;
        d1.tm_hour = 9; d1.tm_min = 21;
        int64_t ts2 = (int64_t)mktime(&d1) * 1000;
        d1.tm_hour = 9; d1.tm_min = 10;
        int64_t ts3 = (int64_t)mktime(&d1) * 1000;
        d1.tm_hour = 8; d1.tm_min = 36;
        int64_t ts4 = (int64_t)mktime(&d1) * 1000;

        mk("r1", "high", "系统驱动目录出现未签名文件",
           "C:\\Windows\\System32\\drivers\\rtkaudmav.sys", "1.2 MB", "sys 类型", "无签名",
           "重扫比对", ts1, 1258291);
        mk("r2", "high", "重点文件在非工作时间被改写",
           "C:\\Users\\demo\\Documents\\示例科技\\供应商_华东区.xlsx", "512 KB +48 KB",
           "xlsx 类型", "哈希一致", "写进程 EXCEL.EXE", ts2, 524288);
        mk("r3", "high", "可执行文件新增 · 名称与已知安装包相似",
           "C:\\Program Files\\Blender\\blender_agent.exe", "126 MB", "exe 类型",
           "Blender Foundation", "首次出现", ts3, 132120576);
        mk("r4", "mid", "配置目录出现新的 .ini 文件",
           "C:\\Users\\demo\\AppData\\Roaming\\SampleApp\\session.ini", "4.1 KB",
           "ini 类型", "无签名", "首次出现", ts4, 4198);
    }
    {
        auto ar = [&](const char* dot, const char* text, const char* verdict, int64_t ts) {
            ArchiveRow r2;
            r2.dot = dot;
            r2.text = text;
            r2.verdict = verdict;
            r2.ts = ts;
            board.archive.push_back(r2);
        };
        tm d2{};
        time_t t2 = now;
        localtime_s(&d2, &t2);
        auto at = [&](int h, int mi) {
            d2.tm_hour = h; d2.tm_min = mi; d2.tm_sec = 0;
            return (int64_t)mktime(&d2) * 1000;
        };
        ar("lime", "供应商_华东区.xlsx", "白名单命中", at(9, 10));
        ar("lime", "物料备货清单_2026Q4.xlsx", "白名单命中", at(9, 4));
        ar("blue", "经销商名单_合肥.xlsx", "人工确认", at(8, 57));
        ar("blue", "门店SI定稿.ai", "人工确认", at(8, 51));
        ar("lime", "历史报价单.pdf", "白名单命中", at(8, 40));
        ar("gray", "Windows Update 缓存写入", "系统噪声", at(8, 29));
    }
    {
        auto fd = [&](const char* dot, const char* text) {
            ArchiveRow r3;
            r3.dot = dot;
            r3.text = text;
            board.folded.push_back(r3);
        };
        fd("gray", "同类已折叠 1,088 项");
        fd("gray", "今日 377 项");
    }
    {
        const int tr[14] = {5, 9, 4, 7, 12, 6, 3, 10, 8, 5, 2, 4, 6, 1};
        for (int i = 0; i < 14; i++) board.trend14[i] = tr[i];
    }
    board.rules.push_back("目录敏感度 × 变更类型 × 签名状态 打分");
    board.rules.push_back("阈值 ≥80 高危 · 60-79 提醒 · <60 记录");
    board.rules.push_back("本轮 4 条全部来自监控名单或首见类型");

    // ── 屏 03 设置：照抄基准图 03 的六个分组与各项
    settings = Settings{};
    {
        auto mkG = [&](const char* ui) {
            SettingGroup g2;
            g2.uiGroup = ui;
            settings.groups.push_back(std::move(g2));
        };
        auto mkI = [&](const char* key, const char* title, const char* desc, const char* type,
                       const char* value, std::vector<std::string> opts = {}) {
            SettingItem it;
            it.key = key;
            it.title = title;
            it.desc = desc;
            it.type = type;
            it.value = value;
            it.options = std::move(opts);
            settings.groups.back().items.push_back(std::move(it));
        };

        // 「基础设置」组：0.1.17 起新增，主题/语言从「主题与界面」挪进来，
        // 并新增开机自启。demo 必须同构，否则 README 设置页截图会显示空白
        // 内容区（左栏有这一组、右栏没内容）。
        mkG("基础设置");
        mkI("ui.theme", "主题", "明亮 / 暗黑 / 深蓝 / 暖沙 / 跟随系统", "enum", "light",
            {"light", "dark", "navy", "sand", "system"});
        mkI("ui.language", "语言", "跟随系统 / 简体中文 / 繁體中文 / English（后两者待译）",
            "enum", "zh-CN", {"system", "zh-CN", "zh-TW", "en"});
        mkI("app.autostart", "开机自启", "登录 Windows 后自动启动并在后台静默监控", "bool",
            "false");

        mkG("扫描与频率");
        // 和真实 catalog 的「扫描与频率」组保持同构（7 项、同标题同顺序），
        // 否则 README 里的设置页截图会显示成"只有 5 项配置"，与实际的 56 项不符。
        mkI("scan.interval_sec", "扫描间隔", "两次全量扫描之间的等待时间（秒）", "int", "600");
        mkI("scan.tiered", "分级扫描", "常用目录高频扫描，其余低频", "bool", "true");
        mkI("scan.mem_soft_mb", "扫描内存软上限", "扫描期间允许突破的私有提交上限", "int", "150");
        mkI("scan.depth_limit", "深度上限", "目录递归最大深度", "int", "20");
        mkI("scan.round_timeout_sec", "单轮上限",
            "单轮扫描最长耗时（秒），超时提前结束遍历但已扫内容仍落库", "int", "300");
        mkI("scan.cpu_limit_pct", "CPU 上限", "扫描线程占用上限（百分比）", "int", "15");
        // 侧栏的「扫描范围」读的是 settings 里的 scan.root；demo 模式不拉后端，
        // 不给一条演示值的话侧栏会显示「扫描范围未设置」。
        mkI("scan.root", "扫描根", "默认只扫常用目录（可多行）；填 C:\\ 可整盘扫描。", "dir",
            "C:\\Users\\demo\\Desktop\nC:\\Users\\demo\\Documents\n"
            "C:\\Users\\demo\\Downloads\nC:\\Users\\demo\\Pictures\n"
            "C:\\Users\\demo\\AppData\\Local\\Temp");

        mkG("名单管理");
        mkI("list.watch", "监控名单", "命中即进入复核队列。", "int", "5,058");
        mkI("list.white", "白名单", "命中即折叠，不进复核。", "int", "2,183");

        mkG("判定与复核");
        mkI("review.threshold", "高危阈值", "打分 ≥ 该值判定为高危。", "int", "80");
        mkI("review.quota", "每轮打扰上限", "每轮最多推多少条。", "int", "20");

        mkG("哈希与索引");
        mkI("hash.algo", "哈希算法", "SHA-256 与 xxHash 双档。", "enum", "SHA-256",
            {"SHA-256", "xxHash"});

        mkG("占用与清理");
        mkI("log.enabled", "写日志", "关闭后一条都不写（包括错误日志）。", "bool", "true");
        mkI("log.max_size", "日志容量上限", "超过上限时按日期删最旧文件，当天文件永不删。", "int",
            "20");
        mkI("log.size_unit", "log.size_unit", "", "enum", "MB", {"KB", "MB", "GB"});

        // 「主题与界面」剩 5 项：主题/语言已迁到「基础设置」组，
        // 与真实 catalog 的 UI_UI 组保持同构（否则 demo 截图项数对不上）。
        mkG("主题与界面");
        mkI("ui.font_scale", "界面缩放", "整体缩放（文字与控件同比例），100 为原始大小", "int",
            "100");
        mkI("ui.hidpi", "高 DPI 支持",
            "跟随系统缩放；关闭则强制 100%（界面变小、显示更多内容）。", "bool", "true");
        mkI("ui.group_expanded", "分组默认展开",
            "关闭则列表按分组收起（推荐，一屏能看到更多组）", "bool", "false");
        mkI("ui.group_preview_count", "折叠预览条数",
            "折叠时每组先露几行（0 = 完全收起，只剩「显示更多」）", "int", "6");

        mkG("通知");
        mkI("notify.desktop", "桌面通知", "高危变更弹系统通知。", "bool", "true");

        // 左下「当前配置」摘要（真实数据来自后端 navsum；demo 模式自己填一份，
        // 否则 README 截图里那块是空白，看起来像没做完）
        settings.navsum = {
            {"扫描间隔", "10 分钟"}, {"扫描模式", "全量"},  {"深度上限", "20 层"},
            {"CPU 上限", "15%"},    {"单轮上限", "300 秒"}, {"预估单轮耗时", "0.1 秒"},
        };
    }


    const int addS[9] = {110, 152, 118, 176, 140, 204, 172, 232, 206};
    const int modS[9] = {30, 24, 34, 28, 42, 36, 50, 44, 56};
    const int delS[9] = {62, 78, 58, 84, 66, 92, 74, 96, 80};
    for (int i = 0; i < 9; i++) {
        summary.addSeries[i] = addS[i];
        summary.modSeries[i] = modS[i];
        summary.delSeries[i] = delS[i];
    }

    nav.timeline = 3231;
    nav.review = 4;
    nav.watchlist = 5058;
    nav.rules = 8;
    nav.indexMb = 52;

    // ── 列表：完全照抄基准图 01 的文字（含行内角标、分组徽标）
    groups.clear();
    auto mkGroup = [&](const char* path, int count, int64_t ago, bool alert, bool collapsed) {
        ChangeGroup g;
        g.path = path;
        g.count = count;
        g.lastTs = ago;
        g.alert = alert;
        g.collapsed = collapsed;
        groups.push_back(g);
        return groups.size() - 1;
    };
    // tag: 行内角标（可空）
    auto addRow = [&](size_t gi, int64_t id, const char* name, const char* kind, const char* tag,
                      const char* sizeText, const char* timeText, const char* verdict) {
        ChangeRow r;
        r.fileId = id;
        r.name = name;
        r.kind = kind;
        r.verdict = verdict;
        r.tag = tag;
        r.sizeText = sizeText;
        r.timeText = timeText;
        groups[gi].rows.push_back(r);
    };

    // 第一组按当前「默认展开分组」设置决定初始状态：默认收起（预览 6 行 +
    // 「显示更多」），这样 demo 与真实数据路径的表现一致。
    size_t g1 = mkGroup("C:\\Users\\demo\\Documents\\示例科技", 342, 0, false,
                        true);
    addRow(g1, 101, "2026Q4_物料备货清单.xlsx", "added", "", "24.6 KB", "09:32", "灰");
    addRow(g1, 102, "门店SI定稿.ai", "added", "", "18.2 MB", "09:28", "灰");
    addRow(g1, 103, "供应商_华东区.xlsx", "modified", "", "512 KB", "09:21", "黑");
    addRow(g1, 104, "会议纪要-03月第1周.docx", "added", "", "31.4 KB", "08:57", "灰");
    addRow(g1, 105, "经销商名单_合肥.xlsx", "added", "", "64 KB", "08:51", "灰");
    addRow(g1, 106, "历史报价单.pdf", "deleted", "", "—", "08:40", "—");
    // 超过折叠预览条数（默认 6）的行：用来演示卡片底部的「显示更多 N 项」
    addRow(g1, 107, "门店SI定稿_v2.ai", "added", "", "18.4 MB", "08:38", "灰");
    addRow(g1, 108, "供应商_华南区.xlsx", "added", "", "486 KB", "08:35", "灰");
    addRow(g1, 109, "年度预算_2027.xlsx", "added", "", "1.2 MB", "08:31", "灰");
    addRow(g1, 110, "会议纪要-02月第4周.docx", "added", "", "29.8 KB", "08:28", "灰");

    groups[g1].addCount = 342;
    groups[g1].modCount = 38;
    groups[g1].delCount = 3;

    size_t g2 = mkGroup("C:\\Program Files\\Blender", 38, 0, false, true);
    addRow(g2, 201, "blender_agent.exe", "added", "新/可执行", "126 MB", "09:10", "灰");
    addRow(g2, 202, "resources.pak", "modified", "", "7.4 MB", "09:10", "灰");

    groups[g2].addCount = 38;
    groups[g2].modCount = 12;

    size_t g3 = mkGroup("C:\\Windows\\System32\\drivers", 1, 0, true, true);
    addRow(g3, 301, "rtkaudmav.sys", "added", "新", "1.2 MB", "08:44", "黑");

    size_t g4 = mkGroup("C:\\Users\\demo\\AppData\\Local\\Temp", 1344, 0, false, true);
    size_t g5 = mkGroup("C:\\Users\\demo\\Downloads", 57, 0, false, true);
    addRow(g5, 501, "receipt_2026.pdf", "added", "扩展名不符", "842 KB", "08:36", "灰");
    addRow(g5, 502, "示例科技_季度复盘.pptx", "modified", "", "4.8 MB", "08:31", "灰");
    addRow(g5, 503, "setup_x64.tmp", "added", "", "—", "08:29", "白");
    addRow(g5, 504, "合同_终版_v3.pdf → 合同_终版_v4.pdf", "renamed", "", "1.1 MB", "08:22", "灰");

    st.selFileId = 103;
    detail = FileDetail{};
    detail.valid = true;
    detail.fileId = 0x8BA852B69EULL;
    detail.name = "供应商_华东区.xlsx";
    detail.path = "C:\\Users\\demo\\Documents\\示例科技\\供应商_华东区.xlsx";
    detail.entryType = "XLSX";
    detail.verdict = "blacklist";
    detail.size = 524288;
    detail.sizeDelta = 48 * 1024;
    {
        time_t nt = time(nullptr);
        tm t2{};
        localtime_s(&t2, &nt);
        t2.tm_hour = 9;
        t2.tm_min = 21;
        t2.tm_sec = 4;
        detail.mtime = (int64_t)mktime(&t2) * 1000;
    }
    detail.watched = true;
    detail.hashAlgo = "SHA-256";
    detail.hashValue = "f1d52a8c9b4f66f50478953617012dca5ad9db77273ebe35";
    detail.hashOk = true;
    detail.hashSize = 524288;
    detail.hashMtime = detail.mtime;
    detail.timeline.push_back({detail.mtime, "改", "修改 · 内容被改写，大小 +48 KB"});
    detail.timeline.push_back({detail.mtime, "变", "哈希重算 · 三元组同时更新"});
    detail.timeline.push_back({(now - 34 * 60) * 1000, "扫", "同轮进入导出 · 来自 Excel 写入"});
    detail.timeline.push_back({(now - 26 * 3600) * 1000, "加", "加入监控名单 · 强制免校验"});

    needRedraw = true;
}

void App::draw() {
    // 每帧先假定"没有输入焦点"，由 drawSearchBox / drawAddDialog 按实际
    // 绘制位置置位。这样光标消失时 IME 也不会沿用上一帧的旧坐标。
    st.caretValid = false;

    // 每帧开头推一次动效时钟。
    //
    // 为什么 tick() 里推过这里还要推：首帧（以及 --shot 之类不跑消息循环的路径）
    // 从没调用过 App::tick，`g_now` 还是 0；这时若有控件在绘制里 start() 一个
    // 动画，起点时间会被记成 0，下一帧算出"已过去几百万毫秒"→ 动画瞬间跳到终点。
    // 在绘制入口再推一次，保证任何路径下时钟都有效（幂等，代价可忽略）。
    anim::tick((int64_t)GetTickCount64());
    static int frameNo = 0;

    const bool trace = (frameNo < 3);
    char tag[96];

    if (trace) {
        wsprintfA(tag, "draw:%d:begin screen=%d backend=%d", frameNo, (int)st.screen,
                  backendReady ? 1 : 0);
        diag::stage(tag);
        char geo[160];
        // 注意：wsprintfA 不支持 %f（浮点），必须用 snprintf。
        // 只在第一帧记一次，出布局问题时能直接从 log 里看到当时的逻辑尺寸。
        if (frameNo == 0) {
            snprintf(geo, sizeof geo,
                     "draw:geo W=%.0f H=%.0f side=%.0f insp=%.0f main=%.0f scale=%.2f hidpi=%d",
                     (double)layout::W, (double)layout::H, (double)layout::SideW,
                     (double)layout::InspW, (double)layout::MainW, (double)r.dpiScale(),
                     r.hiDpiEnabled() ? 1 : 0);
            diag::stage(geo);
        }
    }

    r.beginFrame();
    if (trace) diag::stage("draw:beginFrame-ok");

    if (!backendReady) {
        const Theme& t = r.t();
        r.text("后端未就绪", layout::W * 0.5f, layout::H * 0.45f, 20, t.Coral, FW::Medium,
               Align::Center);
        r.textEllipsis(lastError.c_str(), layout::W * 0.5f, layout::H * 0.45f + 32, 900, 12,
                       t.Ink3, FW::Regular, Align::Center);
        hits.clear();
        frameNo++;
        return;
    }

    hits.clear();
    resetTabOrder();   // Tab 顺序每帧重建，跟上当前页面的控件

    if (st.screen == Screen::Scan) {
        // 扫描页是全屏接管（自带侧栏/顶栏），动画时整体滑入
        const float pdxs = pageSlide();
        if (pdxs > 0.05f) {
            r.saveClip(layout::MainX, 0, std::max(0.0f, layout::W - layout::MainX), layout::H);
            r.pushTranslate(pdxs, 0);
            pageOffset_ = pdxs;
        }
        drawScan(*this);
        pageOffset_ = 0.0f;
        if (pdxs > 0.05f) {
            r.popTranslate();
            r.restoreClip();
        }
        if (trace) diag::stage("draw:scan-ok");
    } else {
        drawSidebar(*this);
        if (trace) diag::stage("draw:sidebar-ok");
        drawTopbar(*this);
        if (trace) diag::stage("draw:topbar-ok");

        // ── 页面切换动效（`ui.animations`）
        //
        // 之前这个开关只作用于 Toast：切屏、切页是瞬变，观感生硬。
        // 这里让**主区内容**（不含侧栏/顶栏，那两块是不动的骨架）从右侧
        // 滑入 22px。偏移量由 tick() 驱动重绘衰减到 0，纯绘制层实现，
        // 不需要保存上一帧的图像，也就没有额外内存/合成开销。
        const float pdx = pageSlide();
        if (pdx > 0.05f) {
            r.saveClip(layout::MainX, layout::TopH, layout::MainW,
                       std::max(0.0f, layout::H - layout::TopH));
            r.pushTranslate(pdx, 0);
        }
        pageOffset_ = pdx > 0.05f ? pdx : 0.0f;   // hit() 用它补偿主区命中区

        switch (st.screen) {
            case Screen::Overview: drawOverview(*this); break;
            case Screen::Review: drawReview(*this); break;
            case Screen::Settings: drawSettings(*this); break;
            case Screen::List: drawList(*this); break;
            case Screen::Report: drawReport(*this); break;
            default: break;
        }
        pageOffset_ = 0.0f;
        if (pdx > 0.05f) {
            r.popTranslate();
            r.restoreClip();
        }
        if (trace) diag::stage("draw:screen-ok");
    }

    // ── 轻提示（Toast）：所有屏幕通用，画在最上层
    //
    // 动效参数（2026-12-01 定稿）：220 ms，ease-out cubic，位移 14 px。
    // 入场/出场都由 anim 池驱动：池是静态数组，不产生堆分配，
    // 也不保存任何帧图像 —— 只是把 ty 和 alpha 按时间算出来。
    if (!st.toast.empty() && (int64_t)GetTickCount64() < st.toastUntil) {
        const Theme& t = r.t();
        float tw = r.textWidth(st.toast.c_str(), 11.5f, FW::Medium) + 36;
        if (tw > 720) tw = 720;
        float tx = layout::W * 0.5f - tw * 0.5f;
        const int64_t nowMs = (int64_t)GetTickCount64();
        const int64_t shownMs = 2500 - (st.toastUntil - nowMs);

        // 入场进度（0→1）：只在出现后的 kToastMs 内推进
        float k = 1.0f;
        if (st.uiAnimations) {
            k = anim::ease(anim::Curve::OutCubic,
                           shownMs <= 0 ? 0.0f
                                        : (float)shownMs / (float)anim::kToastMs);
            if (k > 1.0f) k = 1.0f;
        }
        // 出场：剩余时间不足 kToastMs 时反向淡出
        const int64_t leftMs = st.toastUntil - nowMs;
        float out = 1.0f;
        if (st.uiAnimations && leftMs < (int64_t)anim::kToastMs) {
            out = anim::ease(anim::Curve::OutCubic,
                             leftMs <= 0 ? 0.0f : (float)leftMs / (float)anim::kToastMs);
        }
        const float a01 = k * out;

        float ty = layout::StatusY - 62 + (1.0f - k) * anim::kToastLift + (1.0f - out) * anim::kToastLift;
        if (a01 > 0.004f) {
            const U8CPU a = (U8CPU)(255.0f * a01);
            SkColor bg = t.dark ? t.Card2 : t.Ink;
            SkColor fg = t.dark ? t.Ink : t.Card;
            bg = SkColorSetA(bg, a);
            fg = SkColorSetA(fg, a);
            r.fill(tx, ty, tw, 34, bg, 8);
            r.textEllipsis(st.toast.c_str(), tx + 18, ty + 22, tw - 36, 11.5f, fg, FW::Medium);
            anim::addDirty(tx - 2, ty - 2, tw + 4, 38);
        }
    }

    // ── 动画自驱动：本帧还有动画在跑，就请求下一帧
    //
    // 立即模式 UI 默认只在"状态变了"时重绘；动画是时间驱动的，
    // 不主动请求就会停在第 0 帧（用户看到"没有效果"就是因为这个）。
    // 这里只在**确实有动画**时才重绘，静止时不产生任何额外帧。
    if (anim::activeCount() > 0) {
        if (anim::running(0x4E415600u) || anim::running(0x4B5000u) ||
            anim::running(0x4B5001u) || anim::running(0x4B5002u) ||
            anim::running(0x4B5003u) || anim::running(0x4856C000u) ||
            anim::running(0x52495000u)) {
            if (hwnd_) SetTimer(hwnd_, 2, 16, nullptr);   // 16 ms ≈ 60 fps
        }
    }
    if (trace) diag::stage("draw:end");

    // ── 系统 caret 与自绘光标同步 ──────────────────────────────
    //
    // 上一版给 IME 建了系统 caret 之后就忘了收回：CreateCaret + ShowCaret
    // 是**进程级**状态，不会因为"这次没画光标"就自动消失 ——
    // 于是切到没有输入框的页面（待复核、统计报表…）时，那条竖线还杵在
    // 上一次的位置上。现在每帧按 caretValid 决定显示/隐藏，跟着走。
    if (caretCreated_ && hwnd_) {
        if (st.caretValid) {
            ShowCaret(hwnd_);
        } else {
            HideCaret(hwnd_);
        }
    }

    // ── 键盘焦点环 ──────────────────────────────────────────────
    // 只在用过 Tab 之后才画（tabNavActive）：鼠标用户不该看到一个
    // 自己没要求的框，这是 Windows 的惯例。画在最后 = 盖在所有控件之上。
    if (st.tabNavActive && st.tabIndex >= 0 && st.tabIndex < (int)st.tabOrder.size()) {
        const int hi = st.tabOrder[(size_t)st.tabIndex];
        if (hi >= 0 && hi < (int)hits.size()) {
            const HitItem& f = hits[(size_t)hi];
            if (f.alive) {
                const Theme& t = r.t();
                // 双色描边：外圈主题绿、内圈半透明白，任何底色上都看得见
                r.stroke(f.x - 2, f.y - 2, f.w + 4, f.h + 4, t.Lime, 6, 2.0f);
                r.stroke(f.x - 1, f.y - 1, f.w + 2, f.h + 2, SkColorSetA(0xFFFFFFFFu, 140), 5,
                         1.0f);
            }
        }
    }

    drawCount++;
    frameNo++;
}

// 分段耗时统计（`--profile-draw` 用）：把一帧拆成 侧栏/顶栏/主区/检查器
// 四段各画一次，看 30 ms 到底花在哪。只读诊断，不影响正常渲染路径。
void App::profileDraw(std::string& out) {
    out.clear();
    char line[160];
    // 用 QPC 而不是 GetTickCount64：后者分辨率只有 ~15.6 ms，
    // 一帧 31 ms 会被四舍五入成 0/15/31，根本看不出真实耗时。
    auto nowUs = []() -> double {
        LARGE_INTEGER f{}, c{};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&c);
        return (double)c.QuadPart * 1e6 / (double)f.QuadPart;
    };
    auto section = [&](const char* name, void (*fn)(App&)) {
        // 每段测 3 次取最好成绩，避开首次栅格化/换页噪声
        double best = 1e18;
        int hitsN = 0;
        for (int i = 0; i < 3; i++) {
            const double t0 = nowUs();
            r.beginFrame();
            hits.clear();
            fn(*this);
            const double t1 = nowUs();
            if (t1 - t0 < best) best = t1 - t0;
            hitsN = (int)hits.size();
        }
        snprintf(line, sizeof line, "%-12s %7.2f ms  (hits=%d)\n", name, best / 1000.0, hitsN);
        out += line;
    };
    section("sidebar", &drawSidebar);
    section("topbar", &drawTopbar);
    section("list", &drawList);
    section("inspector", &drawInspector);
    // 整帧：同样取 3 次最好
    double bestFull = 1e18;
    for (int i = 0; i < 3; i++) {
        const double a0 = nowUs();
        draw();
        const double a1 = nowUs();
        if (a1 - a0 < bestFull) bestFull = a1 - a0;
    }
    snprintf(line, sizeof line, "%-12s %7.2f ms  (整帧)\n", "full", bestFull / 1000.0);
    out += line;
}

void App::hit(const char* id, float x, float y, float w, float h, Act a, int64_t arg,
              const std::string& sarg) {
    HitItem it;
    it.id = id;
    // 页面切换动画期间主区整体平移了 pageOffset_，命中区必须跟着一起移，
    // 否则 190 ms 的动画窗口里点击会偏 20 多像素（侧栏/顶栏不动，所以为 0）。
    it.x = x + pageOffset_;
    it.y = y;
    it.w = w;
    it.h = h;
    it.act = a;
    it.arg = arg;
    it.sarg = sarg;
    hits.push_back(std::move(it));

    // 同时登记到 Tab 顺序：只收"真的能操作"的命中区。
    //   · Act::None 是纯占位（点了没反应），Tab 不该停在上面
    //   · 太小的（<12px）多半是装饰性命中区
    // 顺序 = 绘制顺序 = 视觉从上到下。
    const HitItem& last = hits.back();
    if (last.act != Act::None && last.w >= 12.0f && last.h >= 12.0f) {
        st.tabOrder.push_back((int)hits.size() - 1);
    }
}

void App::resetTabOrder() { st.tabOrder.clear(); }
void App::updateImePos(HWND h) {
    // IME 的组合窗口和候选框都要**屏幕坐标**。
    //
    // 【为什么可能要临时画一帧】caret 矩形是绘制时算出来的（依赖字体度量、
    // 滚动偏移、搜索框实际宽度…），而 IME 消息和 WM_PAINT 是异步的 ——
    // 用户刚点进输入框就打拼音时，两次 draw 之间可能根本没有有效坐标。
    // 这时主动画一帧把坐标刷出来，比"读不到就放弃、让候选框飘着"可靠。
    // （这一帧只算不呈现，没有 BitBlt，代价可以忽略。）
    if (!st.caretValid) {
        if (st.searchBox.empty() && !st.addDlgOpen) return;   // 确实没有输入焦点
        draw();
    }
    if (!st.caretValid) return;
    HIMC imc = ImmGetContext(h);
    if (!imc) return;

    // 逻辑坐标 → 客户区像素（系统 caret 用客户区坐标）
    const int ccx = (int)(st.caretX * r.dpiScale());
    const int ccy = (int)((st.caretY + st.caretH) * r.dpiScale());

    // ── ① 系统 caret：**这是关键** ──────────────────────────────
    // 本程序全程自绘，从来没有 CreateCaret/SetCaretPos。结果：基于 TSF
    // 的输入法（微软拼音、Chatterfly 等）找不到系统 caret，就按自己的默认
    // 逻辑放候选框 —— 无论 ImmSet* 怎么设置都会飘。
    // 建一个 1px 宽、与光标同高的 caret 摆到位置，输入法才有锚点可依。
    if (!caretCreated_) {
        CreateCaret(h, nullptr, 1, (int)(st.caretH * r.dpiScale()));
        caretCreated_ = true;
    }
    SetCaretPos(ccx, ccy);

    POINT pt{};
    pt.x = ccx;
    pt.y = ccy;
    ClientToScreen(h, &pt);

    // 组合串（还没上屏的拼音）贴着光标
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = pt;
    ImmSetCompositionWindow(imc, &cf);

    // 候选框（选字列表）。**以前从没调用过这个** —— 系统就把它放在默认
    // 位置，用户看到的就是"候选框飘在别处"。
    CANDIDATEFORM cdf{};
    cdf.dwIndex = 0;
    cdf.dwStyle = CFS_CANDIDATEPOS;
    cdf.ptCurrentPos = pt;
    ImmSetCandidateWindow(imc, &cdf);

    ImmReleaseContext(h, imc);
}

float App::searchCaretScreenX() const {
    // 搜索框的矩形每帧登记在 hits 里（id = tb-search / rev-search / set-search）。
    // 直接从那里取，避免在第二处重算顶栏的右→左累加布局 —— 那种重复计算
    // 只要顶栏按钮宽度一变就会错位（IME 候选框飘到别处）。
    const char* want = (st.searchBox == "review")  ? "rev-search"
                       : (st.searchBox == "settings") ? "set-search"
                                                      : "tb-search";
    for (const auto& h : hits) {
        if (h.id != want) continue;
        // 文本起点 = 框左边 + 32（放大镜占位，与 drawSearchBox 的 textX 一致）
        const float textX = h.x + 32.0f;
        const int caret = std::clamp(st.searchCaret, 0, (int)st.searchText.size());
        const std::string prefix = st.searchText.substr(0, (size_t)caret);
        return textX + r.textWidth(prefix.c_str(), 11, FW::Regular);
    }
    return 0.0f;
}


// ════════════════════════════════════════════════
// 事件
// ════════════════════════════════════════════════

// 面板宽度持久化：独立的 ui-state.json。
// 不写 config.json（那里有注释，程序化改写会丢），也不走数据库（库没就绪时不能丢 UI 偏好）。
static std::wstring uiStatePath(const std::wstring& root) { return root + L"\\ui-state.json"; }

static const char* skinKey(Skin s) {
    switch (s) {
        case Skin::Dark: return "dark";
        case Skin::Navy: return "navy";
        case Skin::Sand: return "sand";
        case Skin::System: return "system";
        default: return "light";
    }
}
static Skin skinFromKey(const char* k) {
    if (!k) return Skin::Light;
    if (!strcmp(k, "dark")) return Skin::Dark;
    if (!strcmp(k, "navy")) return Skin::Navy;
    if (!strcmp(k, "sand")) return Skin::Sand;
    if (!strcmp(k, "system")) return Skin::System;
    return Skin::Light;
}

void App::persistUiState() {
    FILE* f = _wfopen(uiStatePath(rootDir).c_str(), L"wb");
    if (!f) return;
    std::string out;
    {
        char head[224];
        snprintf(head, sizeof head,
                 "{\n  \"sideWidth\": %.1f,\n  \"inspWidth\": %.1f,\n  \"skin\": \"%s\",\n",
                 layout::SideW, layout::InspW, skinKey(st.skin));
        out = head;
    }
    // 搜索历史：数组，最新的在前。只转义引号和反斜杠 —— 搜索内容通常是
    // 路径片段，这两类字符才是真正会破坏 JSON 的。
    out += "  \"searchHistory\": [";
    for (size_t i = 0; i < st.searchHistory.size(); i++) {
        if (i > 0) out += ", ";
        const std::string& v = st.searchHistory[i];
        std::string esc;
        for (char c : v) {
            if (c == '"' || c == '\\') {
                esc += '\\';
            } else if (c == '\n') {
                esc += ' ';
            } else {
                esc += c;
            }
        }
        out += "\"" + esc + "\"";
    }
    out += "]\n}\n";
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
}

void App::persistPaneWidths() { persistUiState(); }

// 系统当前是深色还是浅色：HKCU\...\Themes\Personalize\AppsUseLightTheme
// 0 = 深色，1 = 浅色；键不存在时按浅色处理。
// ── 系统无障碍偏好 ─────────────────────────────────────────────
// 只读高对比度。**不读**"减少动画"：动效是本产品的一部分，
// 跟随系统通用偏好静默关闭会让人以为功能坏了 —— 要关用设置里的 uiAnimations。
static bool readOsHighContrast() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof hc;
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0)) return false;
    return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

static bool readOsDarkMode() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 1, sz = sizeof val, type = 0;
    LONG rc = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type, (LPBYTE)&val, &sz);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) return false;
    return val == 0;   // 0 = 深色
}

// 系统主题变了：只在"跟随系统"时真正换肤，其他情况只更新 osDark 备用
void App::applyAnimEnabled() {
    // 动效只由用户在本程序里的设置决定（ui.animations）。
    //
    // 【刻意不跟随系统"减少动画"】系统的那个偏好是给跨应用的通用设置，
    // 但本程序的动效（hover 渐变 / ripple / 数字滚动 / 指示条滑动）是
    // 产品的一部分，静默关掉会让人以为功能坏了。要关请用设置页开关。
    anim::setEnabled(st.uiAnimations);
}

void App::refreshOsAccessibility() {
    const bool nowHc = readOsHighContrast();
    if (nowHc == st.osHighContrast) return;
    st.osHighContrast = nowHc;
    r.setHighContrast(st.osHighContrast);
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::onOsThemeChanged() {
    bool nowDark = readOsDarkMode();
    if (nowDark == st.osDark) return;   // 值没变（比如只改了标题栏色），不动
    st.osDark = nowDark;
    if (st.skin == Skin::System) {
        applySkin(Skin::System);
    }
}

void App::applySkin(Skin s) {
    st.skin = s;                        // 记住用户的选择（可能是 System）
    st.osDark = readOsDarkMode();
    // 高对比度也在这里刷一次：applySkin 在启动与换肤时都会跑，
    // 是"系统状态 → 界面状态"的天然同步点。
    st.osHighContrast = readOsHighContrast();

    Skin real = resolveSkin(s, st.osDark);   // 解析出真正要用的色板
    st.dark = skinIsDark(real);
    r.setSkin(real);
    r.setHighContrast(st.osHighContrast);
    r.purgeCaches();
    syncTitlebarTheme();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::loadPaneWidths() {
    // 极简解析：只在 ui-state.json 里找两个键，不引第三方库
    FILE* f = _wfopen(uiStatePath(rootDir).c_str(), L"rb");
    if (f) {
        char buf[512] = {0};
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        if (n > 0) {
            auto num = [&](const char* key) -> float {
                const char* p = strstr(buf, key);
                if (!p) return 0;
                p = strchr(p, ':');
                if (!p) return 0;
                return (float)atof(p + 1);
            };
            // 搜索历史：手工扫数组（启动路径，为一个字符串数组拉 JSON 库不值当）
            {
                const char* hp = strstr(buf, "\"searchHistory\"");
                if (hp) {
                    const char* lb = strchr(hp, '[');
                    const char* rb = lb ? strchr(lb, ']') : nullptr;
                    if (lb && rb) {
                        const char* p2 = lb + 1;
                        while (p2 < rb && st.searchHistory.size() < 10) {
                            const char* q1 = strchr(p2, '"');
                            if (!q1 || q1 >= rb) break;
                            const char* q2 = q1 + 1;
                            std::string val;
                            while (q2 < rb && *q2 != '"') {
                                if (*q2 == '\\' && q2 + 1 < rb) {
                                    q2++;
                                    val += *q2;
                                } else {
                                    val += *q2;
                                }
                                q2++;
                            }
                            if (!val.empty()) st.searchHistory.push_back(val);
                            p2 = (q2 < rb) ? q2 + 1 : rb;
                        }
                    }
                }
            }

            float sw = num("sideWidth");
            float iw = num("inspWidth");
            if (sw > 0) layout::SideW = sw;
            if (iw > 0) layout::InspW = iw;
            // skin 是字符串字段，单独找
            const char* sp = strstr(buf, "\"skin\"");
            if (sp) {
                const char* q1 = strchr(sp, ':');
                if (q1) {
                    q1 = strchr(q1, '"');
                    if (q1) {
                        const char* q2 = strchr(q1 + 1, '"');
                        if (q2) {
                            std::string key(q1 + 1, q2);
                            st.skin = skinFromKey(key.c_str());
                        }
                    }
                }
            }
        }
    }
    // 值域校验，防手改配置把界面搞坏
    layout::SideW = std::clamp(layout::SideW, layout::SideMin, layout::SideMax);
    layout::InspW = std::clamp(layout::InspW, layout::InspMin, layout::InspMax);
    if (layout::SideW + layout::InspW > layout::W - 400.0f) {
        layout::InspW = std::clamp(layout::W - layout::SideW - 400.0f, layout::InspMin,
                                   layout::InspMax);
    }
    layout::recalc();
}

void App::onMouseMove(float x, float y) {
    const bool moved = (x != st.mouseX || y != st.mouseY);
    bool needRepaint = false;

    // ── 悬停目标签名：只有"悬停的东西变了"才重绘
    //
    // 鼠标在同一条分组的组头/行里划来划去时，签名不变 → 不重绘；
    // 换到另一行、换到按钮、离开列表，签名就变 → 重绘一次。
    // 这样既保住悬停高亮的正确性，又不会让每个 WM_MOUSEMOVE 都排队
    // 触发一次 30 ms 的整窗重绘（那正是"点击延迟一秒"的真凶）。
    if (moved) {
        std::string sig;
        // 命中的最上层元素（逆序 = 后画的在上层，与 onClick 一致）
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            if (!it->contains(x, y)) continue;
            sig = it->id;
            if (it->arg) {
                char nb[24];
                snprintf(nb, sizeof nb, "#%lld", (long long)it->arg);
                sig += nb;
            }
            break;
        }
        // 分隔条悬停也要一个独立签名（它画在手型光标上）
        if (sig.empty() && hitSplitter(x, y) != 0) sig = "splitter";
        if (sig != st.hoverSig) {
            st.hoverSig = sig;
            needRepaint = true;
        }
    }

    // 搜索框拖选（2026-11-22）：按住左键在搜索框里移动 → 更新选区。
    //
    // 选区用 (searchSelFrom, searchSelTo) 表示，`searchSelTo` 跟着光标走，
    // 由 `caretFromClickOnSearch` 按比例换算。拖到框外时夹到两端，
    // 这是文本编辑器的常规行为（拖出边界仍然继续选）。
    if (st.searchDragAnchor >= 0 && st.mouseDown) {
        // 找到当前搜索框的命中区，拿它的布局反算字符位置
        const HitItem* box = nullptr;
        for (auto& it : hits) {
            if (it.act == Act::SearchFocus && it.sarg == st.searchBox) {
                box = &it;
                break;
            }
        }
        if (box) {
            int caret = caretFromClickOnSearch(box->x, box->w, x);
            // 拖出框右边 → 选到末尾；拖出左边 → 选到开头（比例法已天然夹住，
            // 这里再夹一次防止 box 宽度异常）
            st.searchCaret = caret;
            int a = std::min(st.searchDragAnchor, caret);
            int b = std::max(st.searchDragAnchor, caret);
            if (a != st.searchSelFrom || b != st.searchSelTo) {
                st.searchSelFrom = a;
                st.searchSelTo = b;
                st.searchSelAll = false;
                needRepaint = true;
            }
        }
    }

    // 拖动列表滚动条：位移按 thumb 剩余行程映射到滚动量
    if (st.dragScroll == 1) {
        const float trackH = layout::ListH - 8;
        const float maxScroll = std::max(0.0f, st.listContentH - layout::ListH);
        // 与 drawListScrollbar 的 thumb 尺寸保持一致（最小 24、不设上限），
        // 否则拖动灵敏度和视觉不符 —— 这也是"滑块位置和内容对不上"的一半原因
        float thumbH = 96.0f;
        if (st.listContentH > 1.0f) {
            thumbH = trackH * layout::ListH / st.listContentH;
        }
        thumbH = std::clamp(thumbH, 24.0f, trackH);
        const float travel = std::max(1.0f, trackH - thumbH);
        st.listScroll = std::clamp(st.dragScrollVal + (y - st.dragScrollY) * maxScroll / travel,
                                   0.0f, maxScroll);
        st.mouseX = x;
        st.mouseY = y;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    // 拖动中：按位移改宽度，clamp 到合法区间
    if (st.dragPane == 1) {
        layout::SideW = std::clamp(st.dragStartW + (x - st.dragStartX), layout::SideMin,
                                   std::min(layout::SideMax, layout::W - layout::InspW - 360.0f));
        layout::recalc();
        needRepaint = true;
    } else if (st.dragPane == 2) {
        // 检查器向右拖 = 变窄
        layout::InspW = std::clamp(st.dragStartW - (x - st.dragStartX), layout::InspMin,
                                   std::min(layout::InspMax, layout::W - layout::SideW - 360.0f));
        layout::recalc();
        needRepaint = true;
    } else {
        bool hov = hitSplitter(x, y) != 0;
        if (hov != st.hoveringSplitter) {
            st.hoveringSplitter = hov;
            needRepaint = true;
        }
    }

    st.mouseX = x;
    st.mouseY = y;
    if (needRepaint) {
        hoverRepaintReqs++;
        // 悬停重绘节流：最多 ~33 帧/秒（30 ms 一帧）。
        // 悬停高亮本来就是装饰性反馈，33 Hz 已经完全够顺；
        // 不节流的话鼠标扫过列表会积压几十帧 × 25 ms，把点击消息堵在后面。
        const int64_t now = (int64_t)GetTickCount64();
        if (now - lastHoverRepaintMs >= 30) {
            lastHoverRepaintMs = now;
            invalidateCount++;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

/// 把"点在搜索框里的 x 坐标"映射成 `searchText` 的字节位置（用于点哪停哪 + 拖选）。///
/// 没有逐字符的精确命中测试接口，这里用**比例近似**：
/// 搜索框内部文字区宽度已知，按 `(x - 左边界) / 文字区宽` 的比例乘以字符数。
/// 对 ASCII 关键字（路径、文件名，本工具的主要用法）足够准；
/// 中文占两倍宽度会有一两个字符的偏差，但比"永远跳到末尾"好得多。
int App::caretFromClickOnSearch(float boxX, float boxW, float x) {
    const int len = (int)st.searchText.size();
    if (len == 0 || boxW <= 0) return 0;

    // 与 screen_overview.cpp 里 drawSearchBox 的布局保持一致：
    // 左边距 32（放大镜 + 间隙），右边距 48（清空 × /K 徽标）
    const float textX = boxX + 32.0f;
    const float textW = boxW - 48.0f;
    if (textW <= 1.0f) return len;

    float rel = (x - textX) / textW;
    if (rel <= 0.0f) return 0;
    if (rel >= 1.0f) return len;

    int pos = (int)lroundf(rel * (float)len);
    if (pos < 0) pos = 0;
    if (pos > len) pos = len;
    // 退到 UTF-8 字符边界，否则后续 substr 会切坏多字节字符
    while (pos > 0 && pos < len && ((unsigned char)st.searchText[(size_t)pos] & 0xC0) == 0x80) {
        pos--;
    }
    return pos;
}

void App::onMouseDown(float x, float y) {    st.mouseDown = true;
    int which = hitSplitter(x, y);
    if (which) {
        st.dragPane = which;
        st.dragStartX = x;
        st.dragStartW = (which == 1) ? layout::SideW : layout::InspW;
        SetCapture(hwnd_);
        return;   // 分隔条不吃点击，避免与下方控件抢事件
    }
    onClick(x, y);
}

void App::onMouseUp(float x, float y) {
    (void)x;
    (void)y;
    st.mouseDown = false;
    // 结束搜索框拖选。选区**保留**（用户可以接着按退格删除选中内容），
    // 只把锚点清掉，表示"不再跟随鼠标"。
    if (st.searchDragAnchor >= 0) {
        st.searchDragAnchor = -1;
        // 单击（没有拖出选区）时把光标定位过去、选区清空 —— 与文本框行为一致
        if (st.searchSelTo <= st.searchSelFrom) {
            st.searchSelFrom = st.searchCaret;
            st.searchSelTo = st.searchCaret;
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    if (st.dragScroll) {
        st.dragScroll = 0;
        ReleaseCapture();
    }
    if (st.dragPane) {
        st.dragPane = 0;
        ReleaseCapture();
        persistPaneWidths();
    }
}

void App::onMouseWheel(float x, float y, int delta) {
    const float step = 48.0f;
    float d = (delta > 0 ? -step : step);

    if (st.screen == Screen::Overview) {
        if (x >= layout::InspX) {
            // 检查器可视高度 = drawInspector 里的 bodyBottom - bodyTop
            // （bodyTop = 123，bodyBottom = H - 118）。以前写死 660，
            // 高 DPI / 小窗口下可视区比 660 矮，滚到底还有内容露不出来。
            const float visH = std::max(120.0f, (layout::H - 118.0f) - 123.0f);
            float maxInsp = std::max(0.0f, st.inspContentH - visH);
            st.inspScroll = std::clamp(st.inspScroll + d, 0.0f, maxInsp);
        } else {
            float maxScroll = std::max(0.0f, st.listContentH - layout::ListH);
            st.listScroll = std::clamp(st.listScroll + d, 0.0f, maxScroll);
        }
    } else if (st.screen == Screen::Settings) {
        // 字体下拉展开时，滚轮优先滚列表（否则会滚页面，列表里看不到后面的字体）
        if (st.fontMenuOpen) {
            const int total = (int)st.fontFamiliesCache.size();
            const int visible = 10;
            const float maxOff = std::max(0.0f, (float)(total - visible) * 28.0f);
            st.fontMenuScroll = std::clamp(st.fontMenuScroll + d, 0.0f, maxOff);
        } else {
            // 上限 = 内容高 - 可视高。没上限时滚过头会把内容推出可视区，
            // 用户看到的是一片空白，还以为"设置页能一直滑"。
            // 可视高与绘制一致：从 102（内容顶）到状态栏。
            const float visH = std::max(80.0f, (float)layout::StatusY - 102.0f);
            const float maxScroll = std::max(0.0f, st.setContentH - visH);
            st.setScroll = std::clamp(st.setScroll + d, 0.0f, maxScroll);
        }
    } else if (st.screen == Screen::Review) {
        // 待复核卡片列表可滚动（以前写死只画 4 张，多出来的看不到）
        const float visH = std::max(100.0f, layout::StatusY - 220.0f - 103.0f);
        float maxScroll = std::max(0.0f, st.revContentH - visH);
        st.revScroll = std::clamp(st.revScroll + d, 0.0f, maxScroll);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::onKey(int vk, bool ctrl) {
    // 弹层打开时它独占键盘：路径输入里按 Ctrl+R 不该触发扫描
    if (st.addDlgOpen) { addDlgKey(vk, ctrl); return; }

    // ── Tab / Shift+Tab：键盘焦点遍历 ─────────────────────────
    // 放最前面：编辑态之外都能用。设置页字段编辑中 Tab = 跳到下一个字段，
    // 归 setEditHandleKey 管，所以要先排除它。
    if (vk == VK_TAB && st.setEditKey.empty()) {
        if (st.tabOrder.empty()) return;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        st.tabNavActive = true;
        const int n = (int)st.tabOrder.size();
        if (st.tabIndex < 0) {
            st.tabIndex = shift ? n - 1 : 0;
        } else {
            st.tabIndex += shift ? -1 : 1;
            if (st.tabIndex >= n) st.tabIndex = 0;      // 循环
            if (st.tabIndex < 0) st.tabIndex = n - 1;
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    // Enter / Space：激活当前焦点控件（等价于鼠标点它一下）
    if ((vk == VK_RETURN || vk == VK_SPACE) && st.tabNavActive && st.setEditKey.empty() &&
        st.searchBox.empty() && st.tabIndex >= 0 && st.tabIndex < (int)st.tabOrder.size()) {
        const int hi = st.tabOrder[(size_t)st.tabIndex];
        if (hi >= 0 && hi < (int)hits.size()) {
            const HitItem h = hits[(size_t)hi];   // 拷贝：处理时 hits 会重建
            if (h.alive && h.act != Act::None) {
                onClick(h.x + h.w * 0.5f, h.y + h.h * 0.5f);   // 复用鼠标点击路径
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
    }

    // 设置页字段编辑优先吃按键：回车提交、Esc 放弃、其余编辑键归它。
    // 必须放在最前面，否则 Ctrl+R（重新扫描）之类的全局快捷键
    // 会在用户正打字时把扫描启动起来。
    if (!st.setEditKey.empty()) {
        if (setEditHandleKey(vk, ctrl)) return;
    }
    if (ctrl && vk == 'R') {
        startScan();
        return;
    }
    // Ctrl+K：聚焦顶栏搜索框（之前这里只注释「本版仅提示」）
    if (ctrl && vk == 'K') {
        st.searchBox = (st.screen == Screen::Settings) ? "settings"
                       : (st.screen == Screen::Review) ? "review"
                                                       : "top";
        st.verdictMenuOpen = false;
        st.rangeMenuOpen = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    // 搜索框有焦点时：全部编辑键归输入框（光标左右移动 / 全选 / 剪贴板 / 退格删除）
    if (!st.searchBox.empty()) {
        const int len = (int)st.searchText.size();
        auto changedNow = [&]() {
            if (st.searchCaret < 0) st.searchCaret = 0;
            if (st.searchCaret > (int)st.searchText.size())
                st.searchCaret = (int)st.searchText.size();
            if (st.screen == Screen::Overview) refreshChanges();
            // 待复核页：关键词同样要作用于列表（下推到 SQL），否则输入了没反应
            if (st.screen == Screen::Review) {
                st.revScroll = 0;
                refreshBoard();
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        };
        auto prevChar = [&](int pos) {
            int i = pos - 1;
            while (i > 0 && ((unsigned char)st.searchText[(size_t)i] & 0xC0) == 0x80) i--;
            return i < 0 ? 0 : i;
        };
        auto nextChar = [&](int pos) {
            if (pos >= (int)st.searchText.size()) return (int)st.searchText.size();
            int i = pos + 1;
            while (i < (int)st.searchText.size() &&
                   ((unsigned char)st.searchText[(size_t)i] & 0xC0) == 0x80)
                i++;
            return i;
        };

        if (ctrl && vk == 'A') {
            st.searchSelAll = true;
            // 全选也同步到显式选区，让后续删除/复制的逻辑只认一套表示
            st.searchSelFrom = 0;
            st.searchSelTo = len;
            st.searchCaret = len;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (ctrl && (vk == 'C' || vk == 'X')) {
            if (st.searchSelAll && OpenClipboard(hwnd_)) {
                EmptyClipboard();
                int n = MultiByteToWideChar(CP_UTF8, 0, st.searchText.c_str(), -1, nullptr, 0);
                HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(wchar_t));
                if (h) {
                    wchar_t* p = (wchar_t*)GlobalLock(h);
                    if (p) {
                        MultiByteToWideChar(CP_UTF8, 0, st.searchText.c_str(), -1, p, n);
                        GlobalUnlock(h);
                        SetClipboardData(CF_UNICODETEXT, h);
                        h = nullptr;
                    }
                    if (h) GlobalFree(h);
                }
                CloseClipboard();
            }
            if (vk == 'X') {
                st.searchText.clear();
                st.searchCaret = 0;
                st.searchSelAll = false;
                changedNow();
            }
            return;
        }
        if (ctrl && vk == 'V') {
            std::string paste;
            if (OpenClipboard(hwnd_)) {
                HANDLE h = GetClipboardData(CF_UNICODETEXT);
                if (h) {
                    const wchar_t* p = (const wchar_t*)GlobalLock(h);
                    if (p) {
                        int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, nullptr, 0, nullptr, nullptr);
                        if (n > 0) {
                            std::string u8((size_t)n, '\0');
                            WideCharToMultiByte(CP_UTF8, 0, p, -1, &u8[0], n, nullptr, nullptr);
                            if (!u8.empty() && u8.back() == '\0') u8.pop_back();
                            paste = u8;
                        }
                        GlobalUnlock(h);
                    }
                }
                CloseClipboard();
            }
            // 去掉换行/制表，搜索框只接受单行
            std::string clean;
            for (char c : paste)
                if (c != '\n' && c != '\r' && c != '\t') clean.push_back(c);
            if (!clean.empty()) {
                if (st.searchSelAll) {
                    st.searchText.clear();
                    st.searchCaret = 0;
                    st.searchSelAll = false;
                }
                if (st.searchText.size() + clean.size() <= 120) {
                    st.searchText.insert((size_t)st.searchCaret, clean);
                    st.searchCaret += (int)clean.size();
                    changedNow();
                }
            }
            return;
        }
        // 统一选区判定：Ctrl+A 全选 或 鼠标拖选出的区间。
        // 有选区时，退格/Delete/输入字符都先删掉选区 —— 这是文本框的标准行为。
        auto selRange = [&](int* a, int* b) -> bool {
            if (st.searchSelAll) {
                *a = 0;
                *b = (int)st.searchText.size();
                return true;
            }
            if (st.searchSelTo > st.searchSelFrom) {
                *a = st.searchSelFrom;
                *b = st.searchSelTo;
                // 夹到合法范围，防止极端情况下越界
                if (*a < 0) *a = 0;
                if (*b > (int)st.searchText.size()) *b = (int)st.searchText.size();
                return *b > *a;
            }
            return false;
        };
        auto clearSel = [&]() {
            st.searchSelAll = false;
            st.searchSelFrom = 0;
            st.searchSelTo = 0;
        };

        if (vk == VK_BACK) {
            int a = 0, b = 0;
            if (selRange(&a, &b)) {
                st.searchText.erase((size_t)a, (size_t)(b - a));
                st.searchCaret = a;
                clearSel();
            } else if (st.searchCaret > 0) {
                int from = prevChar(st.searchCaret);
                st.searchText.erase((size_t)from, (size_t)(st.searchCaret - from));
                st.searchCaret = from;
            }
            changedNow();
            return;
        }
        if (vk == VK_DELETE) {
            int a = 0, b = 0;
            if (selRange(&a, &b)) {
                st.searchText.erase((size_t)a, (size_t)(b - a));
                st.searchCaret = a;
                clearSel();
            } else if (st.searchCaret < len) {
                int to = nextChar(st.searchCaret);
                st.searchText.erase((size_t)st.searchCaret, (size_t)(to - st.searchCaret));
            }
            changedNow();
            return;
        }
        if (vk == VK_LEFT) {
            st.searchSelAll = false;
            clearSel();
            st.searchCaret = prevChar(st.searchCaret);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (vk == VK_RIGHT) {
            st.searchSelAll = false;
            clearSel();
            st.searchCaret = nextChar(st.searchCaret);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (vk == VK_HOME) {
            st.searchSelAll = false;
            clearSel();
            st.searchCaret = 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (vk == VK_END) {
            st.searchSelAll = false;
            clearSel();
            st.searchCaret = len;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (vk == VK_RETURN) {
            // 回车 = 明确提交搜索，这是记录历史的天然时机。
            // 搜索是即时生效的，输入过程中不能记 —— 否则每敲一个字都进历史。
            if (!st.searchText.empty()) rememberSearch(st.searchText);
            if (st.screen == Screen::Overview) refreshChanges();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (vk == VK_ESCAPE) {
            st.searchBox.clear();
            st.searchText.clear();
            st.searchCaret = 0;
            st.searchSelAll = false;
            if (st.screen == Screen::Overview) refreshChanges();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
    }

    if (vk == VK_ESCAPE) {
        bool dirty = false;
        if (st.verdictMenuOpen || st.rangeMenuOpen || st.volMenuOpen || st.langMenuOpen ||
            st.skinMenuOpen) {
            st.verdictMenuOpen = st.rangeMenuOpen = st.volMenuOpen = false;
            st.langMenuOpen = st.skinMenuOpen = false;
            dirty = true;
        }
        if (dirty) InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (vk == VK_F5) {
        refreshSummary();
        refreshNav();
        refreshChanges();
        refreshBoard();
        refreshSettings();
        refreshLogs();
        if (st.screen == Screen::List) refreshList();
        if (st.screen == Screen::Report) refreshReport();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (vk == VK_SPACE) {
        if (st.screen == Screen::Overview && !groups.empty()) {
            groups[0].collapsed = !groups[0].collapsed;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;
    }
}

// 搜索框字符输入：把 UTF-16 单元转成 UTF-8 追加到 searchText。
// 只接受可打印字符；控制字符（除退格外）在 onKey 处理。
void App::handleTextChar(wchar_t ch) {
    // 弹层最优先：它有自己的缓冲
    if (st.addDlgOpen) { addDlgChar(ch); return; }

    // 设置页字段编辑优先吃字符（它有自己的缓冲，与搜索框互斥）
    if (!st.setEditKey.empty()) {
        setEditHandleChar(ch);
        return;
    }
    if (st.searchBox.empty()) return;
    if (ch < 32 || ch == 127) return;
    // 代理对（emoji 等）在搜索里意义不大，直接按单 BMP 处理
    if (ch >= 0xD800 && ch <= 0xDFFF) return;

    char buf[8]{};
    int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, buf, (int)sizeof buf - 1, nullptr, nullptr);
    if (n <= 0) return;

    // 有选区时（Ctrl+A 全选 或 鼠标拖选），输入字符 = 替换选区
    {
        int a = 0, b = 0;
        bool hasSel = false;
        if (st.searchSelAll) {
            a = 0;
            b = (int)st.searchText.size();
            hasSel = true;
        } else if (st.searchSelTo > st.searchSelFrom) {
            a = std::max(0, st.searchSelFrom);
            b = std::min((int)st.searchText.size(), st.searchSelTo);
            hasSel = b > a;
        }
        if (hasSel) {
            st.searchText.erase((size_t)a, (size_t)(b - a));
            st.searchCaret = a;
            st.searchSelAll = false;
            st.searchSelFrom = 0;
            st.searchSelTo = 0;
        }
    }
    if (st.searchCaret < 0) st.searchCaret = 0;
    if (st.searchCaret > (int)st.searchText.size()) st.searchCaret = (int)st.searchText.size();
    if (st.searchText.size() + (size_t)n > 120) return; // 上限，避免误按键糊满

    st.searchText.insert((size_t)st.searchCaret, buf, (size_t)n);
    st.searchCaret += n;

    if (st.screen == Screen::Overview) refreshChanges();
    if (st.screen == Screen::Review) {
        st.revScroll = 0;
        refreshBoard();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ───────────────────────── 设置页字段内联编辑 ─────────────────────────
//
// 设置页的 int / path / string 三类型控件以前**只有显示、没有输入入口**
// （`Act::SetInt` / `Act::SetPath` 定义了却零使用）。用户改不了扫描间隔、
// 深度上限、黑名单路径、日志目录…… 只能去改数据库。
//
// 这里用"内联编辑"补齐：点字段 → 进入编辑态接管键盘 → 回车提交。
// 提交统一走 `pt_set_setting`，所以校验矩阵 / 写库 / 回写 config.json /
// 改扫描根后重启监控，全部与"正常改设置"走同一条路径，不存在第二套逻辑。

void App::beginSetEdit(const std::string& key, const std::string& curValue) {
    st.setEditKey = key;
    st.setEditBuf = curValue;
    st.setEditCaret = (int)curValue.size();
    st.setEditError.clear();
    // 编辑字段时取消搜索框焦点，避免两处同时吃键盘
    st.searchBox.clear();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::commitSetEdit() {
    if (st.setEditKey.empty()) return;
    const std::string key = st.setEditKey;
    const std::string val = st.setEditBuf;

    // 先自己问一次校验结果，决定要不要退出编辑态。
    //
    // `setSetting` 返回 void（失败时把原因写进 SettingItem），但这里没有
    // 对应的 SettingItem 指针（编辑态是独立状态机），所以直接用
    // `pt_set_setting` 的返回码判断；成功后再让 `setSetting` 走一遍
    // 它自己的联动逻辑（主题切换、refreshSettings 等）。
    int32_t rc = pt_set_setting(key.c_str(), val.c_str());
    if (rc == 0) {
        st.setEditKey.clear();
        st.setEditBuf.clear();
        st.setEditError.clear();
        // 走公共路径做联动（ui.theme 换肤等）
        setSetting(key, val, nullptr);
        setToast("已保存：" + key);
    } else {
        std::string err(512, '\0');
        int32_t n = pt_last_error(&err[0], (int32_t)err.size());
        if (n > 0) {
            err.resize((size_t)n);
            st.setEditError = err;
        } else {
            st.setEditError = "保存失败（值不合法？）";
        }
        setToast("未保存：" + st.setEditError);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::cancelSetEdit() {
    st.setEditKey.clear();
    st.setEditBuf.clear();
    st.setEditError.clear();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool App::setEditHandleChar(wchar_t ch) {
    if (st.setEditKey.empty()) return false;
    if (ch < 32 || ch == 127) return false;

    char buf[8]{};
    int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, buf, (int)sizeof buf - 1, nullptr, nullptr);
    if (n <= 0) return false;

    // 长度上限：路径类最长给 512 字节，够用且防止误按键糊满
    if (st.setEditBuf.size() + (size_t)n > 512) return true;

    int caret = st.setEditCaret;
    if (caret < 0) caret = 0;
    if (caret > (int)st.setEditBuf.size()) caret = (int)st.setEditBuf.size();
    st.setEditBuf.insert((size_t)caret, buf, (size_t)n);
    st.setEditCaret = caret + n;
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

bool App::setEditHandleKey(int vk, bool ctrl) {
    if (st.setEditKey.empty()) return false;
    const int len = (int)st.setEditBuf.size();

    auto prevChar = [&](int pos) {
        int i = pos - 1;
        while (i > 0 && ((unsigned char)st.setEditBuf[(size_t)i] & 0xC0) == 0x80) i--;
        return i < 0 ? 0 : i;
    };
    auto nextChar = [&](int pos) {
        if (pos >= (int)st.setEditBuf.size()) return (int)st.setEditBuf.size();
        int i = pos + 1;
        while (i < (int)st.setEditBuf.size() &&
               ((unsigned char)st.setEditBuf[(size_t)i] & 0xC0) == 0x80)
            i++;
        return i;
    };

    if (vk == VK_RETURN) {
        // Ctrl+Enter = 插换行。`scan.root` 这类 dir 字段是多行（一行一个目录），
        // 而普通回车是「保存」。以前 WM_CHAR 里 ch<32 一律被挡掉，多目录只能
        // 靠从别处粘贴进来，键盘根本加不了第二行。
        if (ctrl) {
            int at = st.setEditCaret;
            if (at < 0) at = 0;
            if (at > (int)st.setEditBuf.size()) at = (int)st.setEditBuf.size();
            if (st.setEditBuf.size() + 1 <= 512) {
                st.setEditBuf.insert((size_t)at, "\n");
                st.setEditCaret = at + 1;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return true;
        }
        commitSetEdit();
        return true;
    }
    if (vk == VK_ESCAPE) {
        cancelSetEdit();
        return true;
    }
    if (ctrl && vk == 'A') {
        // 全选语义用"光标到末尾"近似：这类字段常见操作是整段替换
        st.setEditCaret = len;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (ctrl && vk == 'V') {
        if (OpenClipboard(hwnd_)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h) {
                const wchar_t* p = (const wchar_t*)GlobalLock(h);
                if (p) {
                    char u8[1024]{};
                    int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, u8, (int)sizeof u8 - 1,
                                                nullptr, nullptr);
                    if (n > 1) {
                        // 去掉末尾 NUL 带来的多余字节
                        std::string paste(u8, (size_t)(n - 1));
                        if (st.setEditBuf.size() + paste.size() <= 512) {
                            st.setEditBuf.insert((size_t)st.setEditCaret, paste);
                            st.setEditCaret += (int)paste.size();
                        }
                    }
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (vk == VK_BACK) {
        if (st.setEditCaret > 0) {
            int from = prevChar(st.setEditCaret);
            st.setEditBuf.erase((size_t)from, (size_t)(st.setEditCaret - from));
            st.setEditCaret = from;
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (vk == VK_DELETE) {
        if (st.setEditCaret < len) {
            int to = nextChar(st.setEditCaret);
            st.setEditBuf.erase((size_t)st.setEditCaret, (size_t)(to - st.setEditCaret));
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (vk == VK_LEFT) {
        st.setEditCaret = prevChar(st.setEditCaret);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (vk == VK_RIGHT) {
        st.setEditCaret = nextChar(st.setEditCaret);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (vk == VK_HOME) {
        st.setEditCaret = 0;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (vk == VK_END) {
        st.setEditCaret = len;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return true;   // 编辑态下吞掉其它按键，避免误触全局快捷键
}

// 轻提示：动作结果反馈（2.5 秒后自动消失）
void App::setToast(const std::string& msg) {
    st.toast = msg;
    st.toastUntil = (int64_t)GetTickCount64() + 2500;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// 打开列表页：0 名单 / 1 规则 / 2 归档 / 3 索引库
void App::openList(int kind) {
    st.screen = Screen::List;
    st.listKind = kind;
    st.listOffset = 0;
    // 归档没有独立侧栏入口，从待复核进入时高亮「待复核」
    st.navSel = (kind == 0) ? 4 : (kind == 1) ? 5 : (kind == 3) ? 6 : 3;
    refreshList();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::refreshList() {
    std::string js;
    for (int attempt = 0; attempt < 3; attempt++) {
        int32_t need = pt_get_list_page_size(st.listKind);
        if (need <= 0) return;
        js.resize((size_t)need + 1);
        int32_t got = pt_get_list_page(st.listKind, st.listOffset, 11, &js[0], (int32_t)js.size());
        if (got >= 0) {
            js.resize((size_t)got);
            break;
        }
        js.clear();
    }
    if (js.empty()) return;

    Json j = Json::parse(js);
    listTotal = j["total"].asInt();
    listRows.clear();
    const Json& rows = j["rows"];
    for (size_t i = 0; i < rows.size(); i++) {
        const Json& rj = rows.at(i);
        ListRowUI row;
        row.id = rj["id"].asInt();
        row.a = rj["a"].asStr();
        row.b = rj["b"].asStr();
        row.c = rj["c"].asStr();
        row.enabled = (int)rj["enabled"].asInt();
        listRows.push_back(std::move(row));
    }

    // 索引库页：追加进程内存两行（pt_mem_stats 的真实消费点）
    if (st.listKind == 3) {
        std::string mjs(256, '\0');
        if (pt_mem_stats(&mjs[0], (int32_t)mjs.size()) > 0) {
            Json mj = Json::parse(mjs);
            st.memCommitMb = mj["commit_mb"].asInt();
            st.memWorkingMb = mj["working_mb"].asInt();
            ListRowUI r1;
            r1.a = "进程内存（提交）";
            r1.b = fmtInt(st.memCommitMb) + " MB（上限 1.5 GB）";
            listRows.push_back(std::move(r1));
            ListRowUI r2;
            r2.a = "进程内存（工作集）";
            r2.b = fmtInt(st.memWorkingMb) + " MB";
            listRows.push_back(std::move(r2));
            listTotal = (int64_t)listRows.size();
        }
    }
}

void App::refreshReport() {
    // --demo：不拉真实数据，按当前窗口长度**重新生成**样例
    // （这样切 7/14/30 天都能看到"有起伏"的曲线，也才看得出设计效果）
    if (demoMode) {
        const int nd = std::clamp(st.reportDays, 7, 30);
        report = ReportData();
        report.days = nd;
        // 固定波形：按天序号取模，保证不同窗口形状一致、可复现
        for (int i = 0; i < nd; i++) {
            const int add = 6 + (i * 37) % 41;
            const int mod = 2 + (i * 13) % 11;
            const int del = (i * 7) % 6;
            report.kindTrend[0].push_back(add);
            report.kindTrend[1].push_back(mod);
            report.kindTrend[2].push_back(del);
            report.trend.push_back(add + mod + del);
        }
        // KPI 必须与趋势图**同口径**：直接按波形求和，不能各算一套
        // （否则出现"图上是 264 条、卡上写 378 条"的自相矛盾）
        int64_t sAdd = 0, sMod = 0, sDel = 0;
        for (int i = 0; i < nd; i++) {
            sAdd += report.kindTrend[0][(size_t)i];
            sMod += report.kindTrend[1][(size_t)i];
            sDel += report.kindTrend[2][(size_t)i];
        }
        const int64_t S = sAdd + sMod + sDel;
        report.kinds[0] = sAdd;
        report.kinds[1] = sMod;
        report.kinds[2] = sDel;
        report.kinds[3] = S / 30;
        // 上一周期：整体按 88% / 118% 造两个方向，保证环比既有 + 也有 -
        report.prev[0] = sAdd * 88 / 100;
        report.prev[1] = sMod * 118 / 100;
        report.prev[2] = sDel * 130 / 100;
        report.prev[3] = S / 40;
        report.verdicts = {
            {"high", 18}, {"mid", 42}, {"low", 96}, {"whitelist", 210}, {"noise", 12}};
        report.exts = {{"dll", 118}, {"tmp", 74}, {"png", 46}, {"log", 29}, {"ini", 11}};
        report.dirs = {{"C:\\Users\\Chen\\AppData\\Local", 199},
                       {"C:\\Users\\Chen\\Pictures", 73},
                       {"C:\\Users\\Chen\\Desktop", 71},
                       {"C:\\Users\\Chen\\Documents", 32},
                       {"C:\\Users\\Chen\\Downloads", 21}};
        report.dbMb = 46;
        report.baseline = 345607;
        report.changes = S;
        report.hashCount = S * 56 / 100;
        report.hashBytes = 1234567890;
        return;
    }
    // --demo：保留 loadDemo 里的报表样例，但窗口切换仍要生效（否则看不出 7/14/30 的差异）
    std::string js;
    for (int attempt = 0; attempt < 3; attempt++) {
        int32_t need = pt_get_report_size();
        if (need <= 0) return;
        js.resize((size_t)need + 1);
        int32_t got = pt_get_report(&js[0], (int32_t)js.size());
        if (got >= 0) {
            js.resize((size_t)got);
            break;
        }
        js.clear();
    }
    if (js.empty()) return;

    Json j = Json::parse(js);
    report = ReportData();
    report.days = (int)j["days"].asInt();
    if (report.days <= 0) report.days = 7;
    // 趋势长度跟着 days 走（7 / 14 / 30），不再固定 14
    const Json& tr = j["trend"];
    report.trend.clear();
    report.trend.reserve(tr.size());
    for (size_t i = 0; i < tr.size(); i++) report.trend.push_back((int)tr.at(i).asInt());
    report.kinds[0] = j["kinds"]["add"].asInt();
    report.kinds[1] = j["kinds"]["mod"].asInt();
    report.kinds[2] = j["kinds"]["del"].asInt();
    report.kinds[3] = j["kinds"]["ren"].asInt();
    // 上一周期（KPI 环比用）
    if (j["prev"].isObj()) {
        report.prev[0] = j["prev"]["add"].asInt();
        report.prev[1] = j["prev"]["mod"].asInt();
        report.prev[2] = j["prev"]["del"].asInt();
        report.prev[3] = j["prev"]["ren"].asInt();
    }
    // 分类型趋势（3 条序列：新增 / 修改 / 删除，长度 = days）
    const Json& kt = j["kind_trend"];
    for (size_t k = 0; k < kt.size() && k < 3; k++) {
        const Json& row = kt.at(k);
        report.kindTrend[k].clear();
        for (size_t i = 0; i < row.size(); i++) {
            report.kindTrend[k].push_back((int)row.at(i).asInt());
        }
    }
    const Json& vd = j["verdicts"];
    for (size_t i = 0; i < vd.size(); i++) {
        report.verdicts.emplace_back(vd.at(i)["key"].asStr(), vd.at(i)["count"].asInt());
    }
    // 热点：后端给的是 [[名称, 数量], ...]
    auto readPairs = [](const Json& arr, std::vector<std::pair<std::string, int64_t>>& out) {
        for (size_t i = 0; i < arr.size(); i++) {
            const Json& e = arr.at(i);
            if (e.isArr() && e.size() >= 2) {
                out.emplace_back(e.at(0).asStr(), e.at(1).asInt());
            }
        }
    };
    readPairs(j["exts"], report.exts);
    readPairs(j["dirs"], report.dirs);
    report.dbMb = j["storage"]["db_mb"].asInt();
    report.baseline = j["storage"]["baseline"].asInt();
    report.changes = j["storage"]["changes"].asInt();
    report.hashCount = j["storage"]["hash_count"].asInt();
    report.hashBytes = j["storage"]["hash_bytes"].asInt();
}

void App::onClick(float x, float y) {
    // 记下这次点击的位置：ripple 要"从手指落点扩散"，而不是永远从控件中心。
    st.clickX = x;
    st.clickY = y;

    // ── 批量确认/忽略的二次确认状态机
    //
    // 先把当前武装态取快照并清掉：只有"这一次点击正好落在同一个批量按钮上
    // 且没超时"才算确认，点任何其它地方都会自然解除武装（不用额外遍历）。
    const int armedBefore = st.batchArm;
    const bool armedFresh = armedBefore != 0 && (int64_t)GetTickCount64() < st.batchArmUntil;
    st.batchArm = 0;

    // 判定 / 时间 / 盘符 / 字体 / 语言 / 皮肤 下拉：点菜单外关闭
    //
    // 【曾经的 bug】这里的 if 只列了前四个，语言/皮肤菜单打开时整个块被跳过，
    // 导致它们永远不自动收起，只能再点一次按钮。新增下拉时必须同步加进这个条件。
    if (st.verdictMenuOpen || st.rangeMenuOpen || st.volMenuOpen || st.fontMenuOpen ||
        st.langMenuOpen || st.skinMenuOpen) {
        bool inside = false;
        for (auto& it : hits) {
            if ((it.id == "vd-menu" || it.id == "rg-menu" || it.id == "vol-menu" ||
                 it.id == "font-menu" || it.id == "font-item" || it.id == "lang-menu" ||
                 it.id == "lang-pick" || it.id == "skin-menu" || it.id == "skin-pick" ||
                 it.id == "vd-btn" || it.id == "rg-btn" || it.id == "vol-btn" ||
                 it.id == "font-btn" || it.id == "lang-row" || it.id == "skin-row") &&
                it.contains(x, y)) {
                inside = true;
                break;
            }
        }
        if (!inside) {
            st.verdictMenuOpen = st.rangeMenuOpen = st.volMenuOpen = st.fontMenuOpen = false;
            st.langMenuOpen = st.skinMenuOpen = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    // 搜索框失焦：点框外只清焦点，保留已输入的关键词（筛选结果继续生效）
    if (!st.searchBox.empty()) {
        bool onBox = false;
        for (auto& it : hits) {
            if ((it.id == "tb-search" || it.id == "rev-search" || it.id == "set-search" ||
                 it.id == "search-clear") &&
                it.contains(x, y)) {
                onBox = true;
                break;
            }
        }
        if (!onBox) {
            st.searchBox.clear();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    // 皮肤菜单：点菜单外关闭
    if (st.skinMenuOpen) {
        bool inside = false;
        for (auto& it : hits) {
            if ((it.id == "skin-pick" || it.id == "skin-btn") && it.contains(x, y)) {
                inside = true;
                break;
            }
        }
        if (!inside) {
            st.skinMenuOpen = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            // 不 return：让点击继续落到下层控件（比如导航项）
        }
    }

    // 逆序匹配（后画的在上层）
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if (!it->contains(x, y)) continue;

        switch (it->act) {
            case Act::NavOverview:
                st.screen = Screen::Overview;
                st.navSel = 0;
                st.viewMode = ViewMode::List;
                st.listScroll = 0;
                beginNavAnim();
                refreshChanges();
                break;
            case Act::NavStream:
                // 变更流 = 全部变更按列表铺开（不加风险过滤）
                st.screen = Screen::Overview;
                st.navSel = 1;
                st.filter = FilterKind::All;
                // 变更流用**平铺**视图：一行一条往下流，不分组不折叠。
                // 这就是它和「变更概览」（按目录分组的卡片）的本质区别。
                st.viewMode = ViewMode::Stream;
                st.listScroll = 0;
                beginNavAnim();
                refreshChanges();
                break;
            case Act::NavTimeline:
                // 时间轴 = 同一批变更按时间倒序展开
                st.screen = Screen::Overview;
                st.navSel = 2;
                st.viewMode = ViewMode::Timeline;
                st.listScroll = 0;
                refreshChanges();
                break;
            case Act::NavReview:
                st.screen = Screen::Review;
                st.navSel = 3;
                // 进入待复核页时把滚动归零（否则从别处切回来会停在半页位置）
                st.revScroll = 0;
                st.reviewSortMenuOpen = false;
                beginNavAnim();
                refreshBoard();
                break;
            case Act::NavWatchlist:
                openList(0);
                break;
            case Act::NavRules:
                openList(1);
                break;
            case Act::NavIndex:
                openList(3);
                break;
            case Act::NavReport:
                st.navSel = 7;
                st.screen = Screen::Report;
                beginNavAnim();
                refreshReport();
                break;

            case Act::StartScan:
                // 启动 ripple（350 ms / 半径 62 px）。之前只写了"读取 ripple"的
                // 绘制代码，却没人 start 它 —— 点下去永远不会扩散。
                anim::start(0x52495000u, 0.0f, 1.0f, anim::kRippleMs, anim::Curve::OutQuint);
                {
                    char d[128];
                    snprintf(d, sizeof d, "RIPSTART active=%d run=%d en=%d",
                             anim::activeCount(), anim::running(0x52495000u) ? 1 : 0,
                             anim::enabled() ? 1 : 0);
                    diag::stage(d);
                }
                startScan();
                break;
            case Act::PauseScan: pauseScan(); break;
            case Act::CancelScan: cancelScan(); break;
            case Act::MenuExpand:
                // 顶栏「展开」→ 全屏扫描页（这是进大窗口的唯一入口，
                // 点「立即扫描」不再自动弹这个页面）
                st.screen = Screen::Scan;
                beginNavAnim();
                refreshLogs();
                break;
            case Act::Theme:
                applyTheme(!st.dark);
                setSetting("ui.theme", st.dark ? "dark" : "light", nullptr);
                break;
            case Act::ReportHotspot: {
                // 点报表里的热点目录/扩展名 → 回概览页，把该值塞进搜索框做过滤。
                // 目录是前缀匹配、扩展名是后缀匹配，都靠概览页现有的 LIKE 查询。
                if (it->sarg.empty()) break;
                st.screen = Screen::Overview;
                st.navSel = 0;
                st.viewMode = ViewMode::List;
                st.listScroll = 0;
                st.searchText = it->sarg;
                st.searchCaret = (int)st.searchText.size();
                st.searchSelFrom = 0;
                st.searchSelTo = st.searchCaret;
                // 【不设 searchBox】这里是从下拉菜单选了个筛选条件，不是
                // 用户点进搜索框。以前把焦点硬塞给 "top"，搜索框会一直挂着
                // 绿色聚焦描边，直到用户点别处 —— 用户看到的就是"明明没点
                // 搜索框，边框却是绿的"。
                st.searchBox.clear();
                refreshChanges();
                setToast((it->arg == 0 ? "筛选目录：" : "筛选类型：") + it->sarg);
                break;
            }
            case Act::ReportRange: {
                const int d = (int)it->arg;
                if (pt_set_report_days(d) == 0) {
                    st.reportDays = d;
                    // demo 模式会按新窗口重建样例；真实模式从后端重新取数
                    refreshReport();
                    setToast("报表时间窗：" + std::to_string(d) + " 天");
                }
                break;
            }
            case Act::LangMenu:
                // 两个入口共用一套菜单：设置页「语言」行的按钮（向下展开）
                // 和底部栏地球按钮（向上展开）。用点击来源区分锚点，
                // 不能靠"上一帧画到哪"判断 —— 那会出现两套菜单同帧叠画。
                st.langMenuOpen = !st.langMenuOpen;
                st.langMenuFromSettings = (it->id == "lang-row");
                st.skinMenuOpen = false;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::LangPick: {
                const int lidx = (int)it->arg;
                if (lidx < 0 || lidx >= langOptionCount()) break;
                const LangOption& o = langOptions()[lidx];
                st.uiLanguage = o.code;
                st.langMenuOpen = false;
                setSetting("ui.language", st.uiLanguage, nullptr);
                // 语言已真正接通：切换后立刻 setLanguage，让 r.text 走新译文
                i18n::setLanguage(effectiveLanguage(st.uiLanguage));
                if (lidx == 0) {
                    setToast(std::string("界面语言：跟随系统（当前 ") +
                             langDisplayName(effectiveLanguage(st.uiLanguage)) + "）");
                } else {
                    setToast(std::string("界面语言：") + o.label);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case Act::SkinMenu:
                st.skinMenuOpen = !st.skinMenuOpen;
                st.langMenuOpen = false;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::SkinPick: {
                Skin sk = skinAt((int)it->arg);
                st.skin = sk;
                st.skinMenuOpen = false;
                st.langMenuOpen = false;
                applySkin(sk);
                persistUiState();
                break;
            }
            case Act::OpenSettings:
                st.screen = Screen::Settings;
                beginNavAnim();
                refreshSettings();
                // 从侧栏「扫描范围」块点进来的：直接定位到扫描根所在分组
                if (it->sarg == "scan") {
                    st.setGroup = "扫描与频率";   // 从「扫描范围」块进来 → 定位到扫描组
                    st.setScroll = 0;
                }
                break;
            case Act::CollapseScan:
                st.screen = Screen::Overview;
                beginNavAnim();
                if (st.scanState == ScanState::Idle) refreshSummary();
                break;

            case Act::Filter:
                st.filter = (FilterKind)it->arg;
                refreshChanges();
                break;
            case Act::ViewToggle:
                st.viewMode =
                    (st.viewMode == ViewMode::List) ? ViewMode::Timeline : ViewMode::List;
                st.navSel = (st.viewMode == ViewMode::Timeline) ? 2 : 1;
                st.listScroll = 0;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::ScrollList: {
                // 点轨道任意位置：先"跳"到那一段（滑块中心对齐点击点），
                // 再进入拖动。以前点轨道只有拖动、没有跳转，滑块在底部时
                // 点顶部完全没反应，用户只能滚轮一点点滚。
                const float trackY = layout::ListY + 4;
                const float trackH = layout::ListH - 8;
                const float maxScroll = std::max(0.0f, st.listContentH - layout::ListH);
                float thumbH = trackH;
                if (st.listContentH > 1.0f) thumbH = trackH * layout::ListH / st.listContentH;
                thumbH = std::clamp(thumbH, 24.0f, trackH);
                const float travel = std::max(1.0f, trackH - thumbH);
                const float thumbTop = trackY + (maxScroll > 0 ? st.listScroll / maxScroll : 0) *
                                                    travel;
                // 点在滑块上 = 纯拖动；点在滑块外 = 先把滑块挪过来
                if (y < thumbTop || y > thumbTop + thumbH) {
                    const float r = std::clamp((y - trackY - thumbH * 0.5f) / travel, 0.0f, 1.0f);
                    st.listScroll = r * maxScroll;
                }
                st.dragScroll = 1;
                st.dragScrollY = y;
                st.dragScrollVal = st.listScroll;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case Act::SelectRow:
                st.selFileId = it->arg;
                // sarg 里带的是 changeId（同一 fileId 可能对应多条变更记录）
                st.selChangeId = it->sarg.empty() ? 0 : (int64_t)atoll(it->sarg.c_str());
                refreshDetail(it->arg);
                break;
            case Act::ToggleGroup:
                for (auto& g : groups)
                    if (g.dirKey == it->arg) {
                        g.collapsed = !g.collapsed;
                        // 记住这次显式选择，否则下一次 refreshChanges() 会按
                        // 默认值覆盖掉，用户看到的就是"点了一点反应都没有"。
                        st.rememberGroupCollapse(g.dirKey, g.collapsed);
                        // 收起后内容变矮，滚动偏移可能超出新的最大行程，
                        // 这里退回顶部，避免列表"停在半空"。
                        if (g.collapsed) st.listScroll = 0;
                        needRedraw = true;
                        break;
                    }
                break;
            case Act::MetricCard:
                if (it->arg == 99) {
                    st.screen = Screen::Review;
                    beginNavAnim();
                    refreshBoard();
                } else {
                    st.filter = (FilterKind)it->arg;
                    refreshChanges();
                }
                break;

            case Act::CopyHash: {
                // 复制完整 SHA-256（不要显示用的分段格式，用户拿去核对的
                // 是裸的 64 位十六进制）
                const std::string& hv = it->sarg;
                if (hv.empty()) {
                    setToast("该文件还没有计算哈希");
                    break;
                }
                int n = MultiByteToWideChar(CP_UTF8, 0, hv.c_str(), -1, nullptr, 0);
                if (n > 0 && OpenClipboard(hwnd_)) {
                    EmptyClipboard();
                    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(wchar_t));
                    if (hmem) {
                        void* dst = GlobalLock(hmem);
                        if (dst) {
                            MultiByteToWideChar(CP_UTF8, 0, hv.c_str(), -1, (wchar_t*)dst, n);
                            GlobalUnlock(hmem);
                            SetClipboardData(CF_UNICODETEXT, hmem);
                            hmem = nullptr;
                        }
                        if (hmem) GlobalFree(hmem);
                    }
                    CloseClipboard();
                    setToast("SHA-256 已复制到剪贴板");
                }
                break;
            }
            case Act::CopyPath: {
                if (!detail.path.empty()) {
                    int n = MultiByteToWideChar(CP_UTF8, 0, detail.path.c_str(), -1, nullptr, 0);
                    if (n > 0) {
                        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(wchar_t));
                        if (hmem) {
                            void* dst = GlobalLock(hmem);
                            if (dst) {
                                MultiByteToWideChar(CP_UTF8, 0, detail.path.c_str(), -1,
                                                    (wchar_t*)dst, n);
                                GlobalUnlock(hmem);
                                if (OpenClipboard(hwnd_)) {
                                    EmptyClipboard();
                                    SetClipboardData(CF_UNICODETEXT, hmem);
                                    CloseClipboard();
                                    hmem = nullptr;  // 所有权已交给系统
                                }
                            }
                            if (hmem) GlobalFree(hmem);
                        }
                    }
                }
                break;
            }

            case Act::Verdict: setVerdict(it->sarg, "whitelist"); break;
            case Act::Whitelist: addWhitelist(it->sarg); break;
            case Act::Watch: toggleWatch(it->sarg, it->arg != 0); break;
            case Act::Locate: locate(it->sarg); break;
            case Act::Export: exportReport(); break;
            case Act::SetEditBegin: {
                // 点击设置页字段 → 进入内联编辑态，预填当前值
                std::string cur;
                for (const auto& grp : settings.groups) {
                    for (const auto& si : grp.items) {
                        if (si.key == it->sarg) {
                            cur = si.value;
                            break;
                        }
                    }
                }
                beginSetEdit(it->sarg, cur);
                break;
            }
            case Act::SetEditCommit:
                commitSetEdit();
                break;
            case Act::SetEditCancel:
                cancelSetEdit();
                break;
            case Act::RevSelect:
                // 选中待复核卡片（以前卡片 hit 是 Act::None，点击无任何反馈）
                st.selReviewId = it->sarg;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::ReviewSortMenu:
                st.reviewSortMenuOpen = !st.reviewSortMenuOpen;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::ReviewSortPick:
                // 0 = 按风险，1 = 按时间（与 rule.sort_default 同义）
                st.reviewSort = (int)it->arg;
                st.reviewSortMenuOpen = false;
                setSetting("rule.sort_default", st.reviewSort == 1 ? "time" : "risk", nullptr);
                refreshBoard();
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::ReviewChip: {
                // chips 真筛选：arg = -1 全部 / 0 高危 / 1 提醒 / 2 已忽略。
                // 再点一次当前已选中的 chip = 取消筛选（回到"全部"）。
                const int want = (int)it->arg;
                st.reviewFilter = (st.reviewFilter == want) ? -1 : want;
                st.revScroll = 0;
                refreshBoard();
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case Act::ReviewDefer: {
                // 「稍后处理」：本次运行内不再显示这张卡（可一键恢复）。
                // 以前这个按钮的 act 是 Act::None，点了完全没反应。
                if (!it->sarg.empty()) {
                    bool dup = false;
                    for (const auto& d : st.revDeferred)
                        if (d == it->sarg) dup = true;
                    if (!dup) st.revDeferred.push_back(it->sarg);
                    if (st.selReviewId == it->sarg) st.selReviewId.clear();
                    refreshBoard();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    setToast("已暂缓 " + std::to_string((int)st.revDeferred.size()) +
                             " 项（本次运行内不显示，可点「已暂缓」恢复）");
                }
                break;
            }
            case Act::ReviewUndefer: {
                const int n = (int)st.revDeferred.size();
                st.revDeferred.clear();
                refreshBoard();
                InvalidateRect(hwnd_, nullptr, FALSE);
                setToast("已恢复 " + std::to_string(n) + " 项暂缓的待复核");
                break;
            }
            case Act::BatchConfirm:
            case Act::BatchIgnore: {
                // 批量处理当前所有待复核卡片 —— **两段式确认**。
                //
                // 这两个按钮以前是 `Act::None`（点了没反应）；补上实现后又
                // 变成"点一下就立刻对全库几万条定性、且无法撤销"，误点代价
                // 极高（把一堆高危当成正常、或全部丢进忽略）。
                //
                // 现在：第一次点击只是"武装"，按钮转为红色确认态并给出
                // N 项的数量提示，10 秒内再点同一个按钮才真正执行；
                // 点任何其它地方都会自动解除武装（见 onClick 开头）。
                const bool confirm = (it->act == Act::BatchConfirm);
                const int wantArm = confirm ? 1 : 2;
                if (!(armedFresh && armedBefore == wantArm)) {
                    // 拷贝一份 id 只为计数（真正执行时再取一次）
                    const int n = (int)board.cards.size();
                    if (n == 0) {
                        setToast("当前没有待复核项");
                        break;
                    }
                    st.batchArm = wantArm;
                    st.batchArmUntil = (int64_t)GetTickCount64() + 10000;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    setToast(std::string("再点一次「") + (confirm ? "全部确认" : "批量忽略") +
                             "」以处理 " + std::to_string(n) + " 项（10 秒内有效）");
                    break;
                }

                const char* target = confirm ? "confirmed" : "ignored";
                int okN = 0, failN = 0;
                // 先拷一份 id：setVerdict 会 refreshBoard，不能边遍历边改容器
                std::vector<std::string> ids;
                ids.reserve(board.cards.size());
                for (const auto& c : board.cards) ids.push_back(c.id);
                if (ids.empty()) {
                    setToast("当前没有待复核项");
                    break;
                }
                for (const auto& id : ids) {
                    if (pt_set_verdict(id.c_str(), target) == 0) {
                        okN++;
                    } else {
                        failN++;
                    }
                }
                refreshBoard();
                refreshNav();
                refreshChanges();
                InvalidateRect(hwnd_, nullptr, FALSE);
                setToast(std::string(confirm ? "已确认 " : "已忽略 ") + std::to_string(okN) +
                         " 项" + (failN > 0 ? "（" + std::to_string(failN) + " 项失败）" : ""));
                break;
            }

            // ── 搜索 / 筛选
            case Act::SearchFocus: {
                st.searchBox = it->sarg; // "top" / "review" / "settings"
                st.searchSelAll = false;
                st.verdictMenuOpen = false;
                st.rangeMenuOpen = false;
                st.volMenuOpen = false;

                // 鼠标点进搜索框时，按点击位置定位光标，并记录拖选的锚点。
                //
                // 以前是固定把光标放到末尾（`searchCaret = size()`），
                // 点中间某个字也跳到最后 —— 顺手做掉"点哪停哪"。
                // 拿不到精确字符宽度时退化为"点左半边=开头、右半边=末尾"，
                // 这比跳末尾可用得多，也不需要额外测量接口。
                int caret = caretFromClickOnSearch(it->x, it->w, x);
                st.searchCaret = caret;
                st.searchDragAnchor = caret;
                st.searchSelFrom = caret;
                st.searchSelTo = caret;
                break;
            }
            case Act::SearchClear:
                st.searchText.clear();
                st.searchBox.clear();
                st.searchCaret = 0;
                st.searchSelAll = false;
                if (st.screen == Screen::Overview) refreshChanges();
                if (st.screen == Screen::Review) refreshBoard();
                break;
            case Act::ToggleFold:
                st.hideWhite = !st.hideWhite;
                // 关掉折叠时清空逐条放行列表：此时全部显示，peek 没有意义
                if (!st.hideWhite) st.whitePeek.clear();
                refreshChanges();
                setToast(st.hideWhite ? "已折叠白名单命中项" : "已显示全部变更（含白名单）");
                break;
            case Act::WhitePeek: {
                // 单独放行某条被折叠的路径
                if (!it->sarg.empty()) {
                    bool exists = false;
                    for (const auto& p : st.whitePeek)
                        if (p == it->sarg) exists = true;
                    if (!exists) st.whitePeek.push_back(it->sarg);
                    refreshChanges();
                    setToast("已单独显示该条目（其余白名单项仍折叠）");
                }
                break;
            }
            case Act::WhiteUnpeek: {
                // 收回单独放行的路径
                if (!it->sarg.empty()) {
                    for (size_t i2 = 0; i2 < st.whitePeek.size(); ++i2) {
                        if (st.whitePeek[i2] == it->sarg) {
                            st.whitePeek.erase(st.whitePeek.begin() + (long)i2);
                            break;
                        }
                    }
                    refreshChanges();
                    setToast("已重新折叠该条目");
                }
                break;
            }
            case Act::VolMenu: {
                // 首次打开时拉一次卷列表（pt_list_volumes 的真实消费点）
                if (st.volumes.empty()) {
                    std::string vjs(4096, '\0');
                    int32_t got = pt_list_volumes(&vjs[0], (int32_t)vjs.size());
                    if (got > 0) {
                        vjs.resize((size_t)got);
                        Json vj = Json::parse(vjs);
                        const Json& dr = vj["drives"];
                        for (size_t i = 0; i < dr.size(); i++) st.volumes.push_back(dr.at(i).asStr());

                        // 剩余空间（2026-11-22 新增）：`volumes` 与 `drives` 同序，
                        // 逐个补上可读文案与剩余比例。
                        st.volumeFreeText.clear();
                        st.volumeFreeRatio.clear();
                        const Json& vols = vj["volumes"];
                        for (size_t i = 0; i < vols.size(); i++) {
                            const Json& v = vols.at(i);
                            std::string freeTxt = v["free_text"].asStr();
                            std::string totalTxt = v["total_text"].asStr();
                            char line[128];
                            if (!freeTxt.empty() && !totalTxt.empty()) {
                                snprintf(line, sizeof line, "剩余 %s / 共 %s",
                                         freeTxt.c_str(), totalTxt.c_str());
                            } else {
                                snprintf(line, sizeof line, "容量未知");
                            }
                            st.volumeFreeText.push_back(line);

                            double total = v["total"].asNum();
                            double freeB = v["free"].asNum();
                            st.volumeFreeRatio.push_back(
                                total > 0 ? (float)(freeB / total) : 0.0f);
                        }
                    }
                }
                st.volMenuOpen = !st.volMenuOpen;
                break;
            }
            case Act::VolPick: {
                const std::string vol =
                    st.volumes.empty() ? std::string("C:\\") : st.volumes[(size_t)it->arg];
                std::string cur;
                for (auto& g : settings.groups)
                    for (auto& s : g.items)
                        if (s.key == "scan.root") cur = s.value;
                // 当前是多目录时，选盘符不能整段覆盖 —— 那会把用户配好的其它
                // 目录静默丢掉，且没有撤销。改成追加（已含该盘符就不重复加）。
                std::string next = vol;
                bool appended = false;
                if (cur.find('\n') != std::string::npos) {
                    bool has = (cur.find(vol) != std::string::npos);
                    if (!has) {
                        next = cur + "\n" + vol;
                        appended = true;
                    } else {
                        next = cur;
                    }
                }
                setSetting("scan.root", next, nullptr);
                st.volMenuOpen = false;
                refreshSettings();
                if (appended)
                    setToast("已追加 " + vol + "，原有 " +
                             std::to_string((int)std::count(cur.begin(), cur.end(), '\n') + 1) +
                             " 个目录保留");
                else
                    setToast("扫描根已切换到 " + vol + "，下一轮扫描生效");
                break;
            }
            case Act::VerdictMenu:
                st.verdictMenuOpen = !st.verdictMenuOpen;
                st.rangeMenuOpen = false;
                break;
            case Act::FontMenu: {
                // 首次打开时枚举一次系统字体（几十毫秒 → 缓存起来别每帧枚举）
                if (st.fontFamiliesCache.empty()) {
                    st.fontFamiliesCache = r.fontFamilies();
                    if (st.fontFamiliesCache.empty()) {
                        setToast("没读到系统字体列表，请检查系统字体库");
                        break;
                    }
                    // 列表里**不放**"（系统默认）"：它由设置页固定画在第一行
                    // （arg = -1），这样滚到中间时也能一键回到默认。
                }
                st.fontMenuOpen = !st.fontMenuOpen;
                if (st.fontMenuOpen) {
                    // 打开时把当前选中项滚到可见位置
                    const auto& fams = st.fontFamiliesCache;
                    for (size_t i = 0; i < fams.size(); i++) {
                        if (fams[i] == st.uiFontFamily) {
                            st.fontMenuScroll = std::max(0.0f, (float)i * 28.0f - 28.0f);
                            break;
                        }
                    }
                }
                // 同时收起其它浮层，避免叠在一起
                st.volMenuOpen = false;
                st.verdictMenuOpen = false;
                st.rangeMenuOpen = false;
                break;
            }
            case Act::FontPick: {
                std::string val;
                if (it->arg < 0) {
                    // arg = -1：设置页顶部固定的「（系统默认）」行
                    val = std::string();
                } else {
                    if (it->arg >= (int64_t)st.fontFamiliesCache.size()) break;
                    val = st.fontFamiliesCache[(size_t)it->arg];
                }
                st.uiFontFamily = val;
                st.fontMenuOpen = false;
                r.setFontFamily(val);
                setSetting("ui.font_family", val, nullptr);
                if (!val.empty() && r.fontFamily() != val) {
                    setToast("系统里没有「" + val + "」，已回退到 " + r.fontFamily());
                } else {
                    setToast("界面字体已切换为 " + (val.empty() ? std::string("系统默认") : val));
                }
                break;
            }
            case Act::RangeMenu:
                st.rangeMenuOpen = !st.rangeMenuOpen;
                st.verdictMenuOpen = false;
                break;
            case Act::MenuPick:
                if (it->sarg == "verdict") {
                    st.filterVerdict = (int)it->arg;
                    st.verdictMenuOpen = false;
                    refreshChanges();
                } else {
                    st.filterRange = (int)it->arg;
                    st.rangeMenuOpen = false;
                    refreshChanges();
                }
                break;
            case Act::ArchiveOpen:
                openList(2);
                break;

            // ── 列表页动作（sarg = "kind:action"）
            case Act::ListAction: {
                int k = 0, act = 0;
                if (sscanf(it->sarg.c_str(), "%d:%d", &k, &act) == 2) {
                    if (pt_list_action(k, it->arg, act) == 0) {
                        refreshList();
                        refreshNav();
                        const char* msg = (act == 2)   ? "已删除"
                                          : (act == 1) ? "已启用"
                                                       : "已停用";
                        setToast(std::string(msg) + "（白名单/规则列表已刷新）");
                    } else {
                        std::string e(256, '\0');
                        int32_t n = pt_last_error(&e[0], (int32_t)e.size());
                        if (n > 0) {
                            e.resize((size_t)n);
                            setToast("操作失败：" + e);
                        } else {
                            setToast("操作失败");
                        }
                    }
                }
                break;
            }
            case Act::AddOpen:
                addDlgOpenFor((int)it->arg);
                break;
            case Act::AddLevel:
                st.addDlgLevel = (int)it->arg;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            case Act::ListFold: {
                // 折叠/展开：再点一次切换，并跑高度过渡动画。
                //
                // 为什么要动画：收起 3 条 / 展开 5 条，下面整块会瞬移 52px，
                // 用户主观感受是"卡了一下"。插值让高度在 200ms 内平滑变化。
                const bool willExpand = (st.listExpandedKey != it->sarg);
                if (willExpand)
                    st.listExpandedKey = it->sarg;
                else
                    st.listExpandedKey.clear();
                anim::start(0x4C494654u, /*LISTFOLD*/ st.listFoldT,
                            willExpand ? 1.0f : 0.0f, 200, anim::Curve::OutCubic);
                // 【必须】启动 16ms 帧定时器，否则动画只画一帧就停住 ——
                // anim::start 只登记插值，重绘要靠 beginNavAnim 起定时器。
                beginNavAnim();
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case Act::ListAdd: {
                // 「+ 添加」→ 打开弹层（kind=3 扫描根 / kind=4 排除路径），手动输入
                addDlgOpenFor(it->sarg == "scan.root" ? 3 : 4);
                break;
            }
            case Act::ListBrowse: {
            // 「浏览…」→ 系统目录选择器，选完直接加入
                {
                    BROWSEINFOW bi{};
                    bi.hwndOwner = hwnd_;
                    bi.lpszTitle = L"选择要加入的目录";
                    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
                    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
                    if (pidl) {
                        wchar_t wp[MAX_PATH]{};
                        if (SHGetPathFromIDListW(pidl, wp)) {
                            std::string u8;
                            int wn = WideCharToMultiByte(CP_UTF8, 0, wp, -1, nullptr, 0,
                                                      nullptr, nullptr);
                            u8.resize((size_t)wn);
                            WideCharToMultiByte(CP_UTF8, 0, wp, -1, &u8[0], wn, nullptr,
                                                nullptr);
                            if (!u8.empty() && u8.back() == 0) u8.pop_back();
                            listAppend(it->sarg, u8);
                        }
                        CoTaskMemFree(pidl);
                    }
                }
                break;
            }
            case Act::ListDel: {
                // 「删除」→ 记下待确认，弹确认框（不直接删）
                st.delConfirmKey = it->sarg;
                st.delConfirmIdx = (int)it->arg;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case Act::ListDelConfirm: {
                // 确认删除
                if (!st.delConfirmKey.empty() && st.delConfirmIdx >= 0) {
                    listRemoveAt(st.delConfirmKey, st.delConfirmIdx);
                }
                st.delConfirmKey.clear();
                st.delConfirmIdx = -1;
                break;
            }
            case Act::ListDelCancel: {
                st.delConfirmKey.clear();
                st.delConfirmIdx = -1;
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
            case Act::AddSubmit:
                // 测试模式下「确定」= 执行测试，不提交表单
                if (st.addDlgKind == 2)
                    runRuleTest();
                else
                    addDlgSubmit();
                break;
            case Act::AddTest:
                // 「测试」按钮：开 kind=2 弹层（需要用户先填路径）
                addDlgOpenFor(2);
                break;
            case Act::AddCancel:
                addDlgClose();
                break;
            case Act::ListPage: {
                int64_t no = (int64_t)st.listOffset + (int64_t)it->arg * 11;
                if (no < 0) no = 0;
                st.listOffset = (int)no;
                refreshList();
                break;
            }
            case Act::ReclaimNow:
                pt_reclaim_now();
                r.purgeCaches();
                refreshList();
                refreshReport();
                break;

            case Act::SetHeadReset: {
                // sarg = "all" 表示全部；否则是当前分组名
                const std::string grp = (it->sarg == "all") ? std::string() : it->sarg;
                resetSettings(grp);
                break;
            }
            case Act::ExportSettings:
                exportSettings();
                break;
            case Act::ImportSettings:
                importSettings();
                break;

            case Act::SetGroup:
                st.setGroup = it->sarg;
                st.setScroll = 0;
                break;
            case Act::SetBool: {
                SettingItem* item = nullptr;
                for (auto& g : settings.groups)
                    for (auto& s : g.items)
                        if (s.key == it->sarg) item = &s;
                if (item) {
                    setSetting(item->key, item->value == "true" ? "false" : "true", item);
                }
                break;
            }
            case Act::SetEnum: {
                SettingItem* item = nullptr;
                for (auto& g : settings.groups)
                    for (auto& s : g.items)
                        if (s.key == it->sarg) item = &s;
                if (item && it->arg >= 0 && it->arg < (int64_t)item->options.size()) {
                    setSetting(item->key, item->options[(size_t)it->arg], item);
                }
                break;
            }
            case Act::Browse: {
                // 选择目录
                BROWSEINFOW bi{};
                bi.hwndOwner = hwnd_;
                bi.lpszTitle = L"选择目录";
                bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
                LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
                if (pidl) {
                    wchar_t path[MAX_PATH]{};
                    if (SHGetPathFromIDListW(pidl, path)) {
                        std::string u8;
                        int n = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
                        u8.resize((size_t)n);
                        WideCharToMultiByte(CP_UTF8, 0, path, -1, &u8[0], n, nullptr, nullptr);
                        if (!u8.empty() && u8.back() == '\0') u8.pop_back();
                        for (auto& g : settings.groups)
                            for (auto& s : g.items)
                                if (s.key == it->sarg) {
                                    // 多行 dir 字段（scan.root）：选目录 = 追加，
                                    // 否则点一次「浏览…」就把其它目录整段覆盖掉。
                                    std::string next = u8;
                                    if (s.value.find('\n') != std::string::npos &&
                                        s.value.find(u8) == std::string::npos)
                                        next = s.value + "\n" + u8;
                                    setSetting(s.key, next, &s);
                                }
                    }
                    CoTaskMemFree(pidl);
                }
                break;
            }
            default: break;
        }

        needRedraw = true;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
}

// ════════════════════════════════════════════════
// 刷新（FFI）
// ════════════════════════════════════════════════

void App::refreshSummary() {
    std::string js;
    if (!fetch(pt_get_summary, pt_get_summary_size, js)) return;
    Json j = Json::parse(js);

    const Json& series = j["series"];
    for (int i = 0; i < 9; i++) {
        summary.addSeries[i] = (int)series["add"].at((size_t)i).asInt();
        summary.modSeries[i] = (int)series["mod"].at((size_t)i).asInt();
        summary.delSeries[i] = (int)series["del"].at((size_t)i).asInt();
    }
    const Json& prev = j["prev"];
    summary.prevAdd = prev["add"].asInt();
    summary.prevMod = prev["mod"].asInt();
    summary.prevDel = prev["del"].asInt();
    summary.renamed = j["mv"].asInt();

    const Json& rv = j["review"];
    summary.reviewTotal = rv["total"].asInt();
    summary.reviewHigh = rv["high"].asInt();
    summary.reviewMid = rv["mid"].asInt();

    const Json& sc = j["scan"];
    summary.pct = (int)sc["pct"].asInt();
    summary.scanState = (int)sc["state"].asInt();
    summary.currentPath = sc["current_path"].asStr();
    const Json& stats = sc["stats"];
    summary.stEntries = stats["entries"].asInt();
    summary.stUnstable = stats["unstable"].asInt();
    summary.stSkipped = stats["skipped"].asInt();
    // 哈希进度优先读专用 FFI（`pt_scan_hashed`）：
    // summary 走的是 `pt_get_summary`，它要跑好几条 SQL，扫描期调用频率低；
    // 而哈希计数是纯原子量，UI 每帧读一次都很便宜，能让"已算 N 个"实时跳动。
    // JSON 里的 hashed 作为兜底（万一 FFI 不可用）。
    summary.stHashed = pt_scan_hashed();
    if (summary.stHashed == 0) summary.stHashed = stats["hashed"].asInt();
    summary.stepNow = (int)sc["step"]["now"].asInt();
    summary.stepTotal = (int)sc["step"]["total"].asInt();
    summary.elapsedSec = sc["elapsed_sec"].asFloat();

    st.scanState = (ScanState)summary.scanState;
    st.scanPct = summary.pct;
    st.curPath = summary.currentPath;

    std::string sb = fetchFixed(pt_get_statusbar);
    if (!sb.empty()) {
        Json s = Json::parse(sb);
        summary.baseline = s["baseline"].asInt();
        summary.lastScanMs = s["last_scan_ms"].asInt();
        summary.lastScanTs = s["last_scan_ts"].asInt();
        summary.skippedRounds = s["skipped_rounds"].asInt();
        summary.nextScanMin = s["next_scan_min"].asInt();
        // 真实倒计时（后端调度器算的秒数），-1 表示定时扫描关闭。
        // 状态栏据此渲染「下次扫描 mm:ss」或「定时扫描已关闭」。
        // 用 -1 作为缺省值：老版本后端不返回该字段时也不至于显示成 0 秒。
        summary.nextScanSec = s["next_scan_sec"].asInt(-1);
        summary.autoScanCount = s["auto_scan_count"].asInt();
        summary.pendingEvents = s["pending_events"].asInt();
        summary.hashCount = s["hash_count"].asInt();
        summary.hashBytes = s["hash_bytes"].asInt();
        summary.whitelistCount = s["whitelist"].asInt();
    }
}

void App::refreshNav() {
    std::string js = fetchFixed(pt_get_nav_counts);
    if (js.empty()) return;
    Json j = Json::parse(js);
    nav.review = j["review"].asInt();
    nav.watchlist = j["watchlist"].asInt();
    nav.rules = j["rules"].asInt();
    nav.indexMb = j["index_mb"].asInt();
    nav.timeline = j["timeline"].asInt();
    nav.whitelist = j["whitelist"].asInt();
    nav.recent = j["recent"].asInt();
}

// 本地时间「今天 0 点」的 Unix 毫秒（给时间范围下拉用；秒级精度足够过滤）
static int64_t localTodayStartMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    int64_t now = (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
    SYSTEMTIME st2;
    GetLocalTime(&st2);
    int64_t secOfDay = (int64_t)st2.wHour * 3600 + (int64_t)st2.wMinute * 60 + st2.wSecond;
    return now - secOfDay * 1000;
}

void App::refreshChanges() {
    int32_t filter = (int32_t)st.filter;
    // 判定下拉 → verdict 字符串；时间下拉 → since_ts
    const char* verdict = "";
    switch (st.filterVerdict) {
        case 1: verdict = "high"; break;
        case 2: verdict = "mid"; break;
        case 3: verdict = "low"; break;
        case 4: verdict = "whitelist"; break;
        default: break;
    }
    int64_t sinceTs = 0;
    if (st.filterRange == 1) {
        sinceTs = localTodayStartMs();
    } else if (st.filterRange == 2) {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        ULARGE_INTEGER u;
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        sinceTs = (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000ULL) - 7LL * 86400000;
    }
    const char* query = st.searchText.c_str();

    std::string js;
    for (int attempt = 0; attempt < 3; attempt++) {
        int32_t need = pt_get_changes_page_size_ex(filter, verdict, sinceTs, query);
        if (need <= 0) return;
        js.resize((size_t)need + 1);
        // 单页 200 条：与后端 page_size 的估算上限一致，再大缓冲会不够
        //
        // 【逐条展开】`hide_white` 只在"没有单独放行的条目"时才交给 SQL。
        // 一旦用户点了某条的「显示此项」，就必须拿**全量**（含白名单命中行），
        // 否则那一行根本不在返回结果里，前端无从放行。
        // 代价是数据量大时返回行数变多，但页面只取前 200 条，可接受。
        const int hideWhiteArg = (st.hideWhite && st.whitePeek.empty()) ? 1 : 0;
        int32_t got = pt_get_changes_page_ex(0, 200, filter, verdict, sinceTs, query,
                                             hideWhiteArg, &js[0],
                                             (int32_t)js.size());
        if (got >= 0) {
            js.resize((size_t)got);
            break;
        }
        js.clear();
    }
    if (js.empty()) return;

    Json j0 = Json::parse(js);
    st.foldedCount = j0["folded"].asInt();

    Json j = Json::parse(js);
    changesTotal = j["total"].asInt();
    groups.clear();

    const Json& gs = j["groups"];
    for (size_t i = 0; i < gs.size(); i++) {
        const Json& gj = gs.at(i);
        ChangeGroup g;
        g.dirKey = gj["dir_key"].asInt();
        g.path = gj["path"].asStr();
        g.count = (int)gj["count"].asInt();
        g.lastTs = gj["last_ts"].asInt();
        g.alert = gj["alert"].asBool();
        const Json& rows = gj["rows"];
        for (size_t k = 0; k < rows.size(); k++) {
            const Json& rj = rows.at(k);
            ChangeRow row;
            row.changeId = rj["id"].asInt();   // 变更记录唯一 id（选中态用）
            row.fileId = rj["file_id"].asInt();
            row.name = rj["name"].asStr();
            row.kind = rj["kind"].asStr();
            row.size = (uint64_t)rj["size"].asInt();
            row.hasDelta = !rj["size_delta"].isNull();
            row.sizeDelta = rj["size_delta"].asInt();
            row.mtime = rj["mtime"].asInt();
            row.verdict = rj["verdict"].asStr();
            row.whiteHit = (rj["white"].asInt() != 0);

            // 「逐条展开」的前端过滤：
            //   白名单折叠开启时，命中白名单的行默认不显示；
            //   但如果用户在 `whitePeek` 里单独放行过这一条，就显示它。
            //
            // 为什么要在前端做：走 SQL 的 hide_white 是一刀切，
            // 后端根本不会返回被折叠的行，前端就无从"单独放行某一条"。
            if (st.hideWhite && row.whiteHit) {
                // 用完整路径判断（组路径 + 文件名），与后端 white 标记同源
                std::string fullPath = g.path;
                if (!fullPath.empty() && fullPath.back() != '\\') fullPath.push_back('\\');
                fullPath += row.name;
                bool peek = false;
                for (const auto& p : st.whitePeek) {
                    if (p == fullPath) {
                        peek = true;
                        break;
                    }
                }
                if (!peek) continue; // 默认折叠掉
            }
            g.rows.push_back(std::move(row));
        }
        // 整组都被折叠掉时不保留这个空分组（否则列表里会出现只有组头的空卡）
        if (g.rows.empty()) continue;
        // 默认状态：整组默认展开（ui.group_expanded），但**用户手动切换过的
        // 分组要保留**。以前这里无条件重置成默认值，用户点一次折叠、随便
        // 触发一次刷新（改筛选/搜索/扫描结束）就又全展开了。
        g.collapsed = !st.uiGroupExpanded;
        for (auto& kv : st.groupCollapseOverride) {
            if (kv.first == g.dirKey) {
                g.collapsed = kv.second;
                break;
            }
        }
        groups.push_back(std::move(g));
    }

    // 选中项如果不在新列表里（或首次进入），自动选一条并加载详情，
    // 否则右侧永远是"未选中文件"的空面板。优先选"修改"项，更接近设计稿。
    bool stillThere = false;
    for (auto& g : groups)
        for (auto& row : g.rows)
            if (row.changeId == st.selChangeId && st.selChangeId != 0) stillThere = true;
    if (!stillThere) {
        st.selFileId = 0;
        st.selChangeId = 0;
        detail.valid = false;
        const ChangeRow* pick = nullptr;
        for (auto& g : groups) {
            for (auto& row : g.rows) {
                if (row.kind == "modified") {
                    pick = &row;
                    break;
                }
            }
            if (pick) break;
        }
        if (!pick) {
            for (auto& g : groups) {
                if (!g.rows.empty()) {
                    pick = &g.rows.front();
                    break;
                }
            }
        }
        if (pick) {
            st.selFileId = pick->fileId;
            st.selChangeId = pick->changeId;   // 同步选中态锚点
            refreshDetail(st.selFileId);
        }
    }
}

void App::loadDiffFor(int64_t changeId) {
    // 先问大小再分配：5000 行差异的 JSON 约 400 KB，写死缓冲区会截断。
    const int32_t need = pt_get_diff_size(changeId);
    detail.diffLines.clear();
    detail.diffAdded = 0;
    detail.diffRemoved = 0;
    detail.diffTruncated = false;

    if (need <= 0) {
        detail.diffStatus = "noold";
        return;
    }
    std::string buf((size_t)need + 64, '\0');
    const int32_t got = pt_get_diff(changeId, &buf[0], (int32_t)buf.size());
    if (got <= 0) {
        detail.diffStatus = "noold";
        return;
    }
    buf.resize((size_t)got);

    Json j = Json::parse(buf);
    detail.diffStatus = j["status"].asStr();
    detail.diffAdded = (int)j["added"].asInt();
    detail.diffRemoved = (int)j["removed"].asInt();
    detail.diffTruncated = j["truncated"].asBool();

    const Json& ls = j["lines"];
    detail.diffLines.reserve(ls.size());
    for (size_t i = 0; i < ls.size(); i++) {
        const Json& e = ls.at(i);
        FileDetail::DiffLine d;
        d.type = (int)e["k"].asInt();
        d.oldNo = (int)e["o"].asInt();
        d.newNo = (int)e["n"].asInt();
        d.text = e["t"].asStr();
        detail.diffLines.push_back(std::move(d));
    }
}

void App::rememberSearch(const std::string& q) {
    // 去首尾空白；少于 2 字符不记（单字符搜索没有复用价值）
    std::string v = q;
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
    if (v.size() < 2) return;

    // 已存在就提到最前（重复搜同一项说明它常用）
    for (auto it = st.searchHistory.begin(); it != st.searchHistory.end(); ++it) {
        if (*it == v) {
            st.searchHistory.erase(it);
            break;
        }
    }
    st.searchHistory.insert(st.searchHistory.begin(), v);
    if (st.searchHistory.size() > 10) st.searchHistory.resize(10);
    persistUiState();
}

std::vector<std::string> splitLines(const std::string& v) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : v) {
        if (ch == '\n') {
            size_t b = cur.find_first_not_of(" \t\r");
            if (b != std::string::npos) {
                size_t e = cur.find_last_not_of(" \t\r");
                out.push_back(cur.substr(b, e - b + 1));
            }
            cur.clear();
        } else {
            cur += ch;
        }
    }
    size_t b = cur.find_first_not_of(" \t\r");
    if (b != std::string::npos) {
        size_t e = cur.find_last_not_of(" \t\r");
        out.push_back(cur.substr(b, e - b + 1));
    }
    return out;
}

static std::string joinLines(const std::vector<std::string>& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) {
        if (i > 0) out += "\n";
        out += v[i];
    }
    return out;
}

/// 找某个设置项的当前值（从 settings.groups 里查）
static std::string findSettingValue(const Settings& st2, const std::string& key) {
    for (const auto& g : st2.groups) {
        for (const auto& it : g.items) {
            if (it.key == key) return it.value;
        }
    }
    return std::string();
}

void App::listAppend(const std::string& key, const std::string& path) {
    std::string p = path;
    // 去首尾空白与尾部反斜杠（除盘符根 C:\ 外）
    size_t b = p.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return;
    size_t e = p.find_last_not_of(" \t\r\n");
    p = p.substr(b, e - b + 1);
    while (p.size() > 3 && (p.back() == '\\' || p.back() == '/')) p.pop_back();
    if (p.size() < 3 || p[1] != ':') {
        setToast("必须是绝对路径（如 D:\\Data）");
        return;
    }

    const std::string cur = findSettingValue(settings, key);
    auto items = splitLines(cur);
    // 去重（大小写不敏感）
    std::string lp = p;
    for (auto& c : lp) c = (char)tolower((unsigned char)c);
    for (const auto& x : items) {
        std::string lx = x;
        for (auto& c : lx) c = (char)tolower((unsigned char)c);
        if (lx == lp) {
            setToast("该路径已在列表里");
            return;
        }
    }
    items.push_back(p);
    setSetting(key, joinLines(items), nullptr);
    setToast("已添加：" + p);
}

void App::listRemoveAt(const std::string& key, int idx) {
    const std::string cur = findSettingValue(settings, key);
    auto items = splitLines(cur);
    if (idx < 0 || idx >= (int)items.size()) return;
    const std::string gone = items[(size_t)idx];
    items.erase(items.begin() + idx);
    setSetting(key, joinLines(items), nullptr);
    setToast("已删除：" + gone);
}

void App::runRuleTest() {
    std::string v = st.addDlgBuf;
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();

    st.testHasResult = false;
    st.testHits.clear();
    if (v.empty()) {
        st.addDlgErr = "请填一个路径，例如 C:\\Windows\\Temp\\a.exe";
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    std::string buf(4096, '\0');
    const int32_t got = pt_test_rule(v.c_str(), &buf[0], (int32_t)buf.size());
    if (got <= 0) {
        std::string e(256, '\0');
        const int32_t n = pt_last_error(&e[0], (int32_t)e.size());
        st.addDlgErr = (n > 0) ? std::string(e.data(), (size_t)n) : "测试失败";
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    buf.resize((size_t)got);
    Json j = Json::parse(buf);

    st.addDlgErr.clear();
    st.testVerdict = j["verdict"].asStr();
    st.testRuleId = j["rule_id"].asInt();
    st.testBlacklist = j["blacklist"].asBool();
    st.testHighExt = j["high_ext"].asBool();
    st.testCatalog = j["catalog"].asBool();

    const Json& hits = j["hits"];
    for (size_t i = 0; i < hits.size(); i++) {
        const Json& h = hits.at(i);
        AppState::TestHit th;
        th.id = h["id"].asInt();
        th.pattern = h["pattern"].asStr();
        th.verdict = h["verdict"].asStr();
        st.testHits.push_back(std::move(th));
    }
    st.testHasResult = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::refreshBoard() {
    // 搜索关键词与 chips 筛选**下推给 SQL**（pt_get_review_board_ex）。
    //
    // 以前这里调的是无参版本，然后 `drawReview` 在前端过滤已加载的卡片：
    // 后端按 `rule.max_cards`（默认 20）取回卡片，库里 25,121 条待复核时
    // 搜索只在 20 张里找，等于搜不到；chips 更是 `Act::None` 纯装饰。
    //
    // 关键词只在待复核页生效（其它页的用户也可能在顶栏输入过词），
    // 切到待复核页时按当前输入框内容过滤，符合同一个搜索框的直觉。
    const std::string q = (st.screen == Screen::Review) ? st.searchText : std::string();
    std::string js;
    {
        // 固定 64 KB 缓冲：一次调用拿不到就扩容重试（与 fetchFixed 同策略）
        for (int attempt = 0; attempt < 3; attempt++) {
            size_t cap = (size_t)64 * 1024 * ((size_t)1 << attempt);
            js.assign(cap, '\0');
            int32_t got = pt_get_review_board_ex(q.c_str(), st.reviewFilter, &js[0], (int32_t)js.size());
            if (got >= 0 && (size_t)got < cap) {
                js.resize((size_t)got);
                break;
            }
            js.clear();
        }
    }
    if (js.empty()) return;
    Json j = Json::parse(js);

    board.high = (int)j["head"]["chips"]["high"].asInt();
    board.mid = (int)j["head"]["chips"]["mid"].asInt();
    board.ignored = (int)j["head"]["chips"]["ignored"].asInt();

    board.cards.clear();
    const Json& cs = j["cards"];
    for (size_t i = 0; i < cs.size(); i++) {
        const Json& c = cs.at(i);
        ReviewCard rc;
        rc.id = c["id"].asStr();
        rc.level = c["level"].asStr();
        rc.verdict = c["verdict"].asStr();
        rc.title = c["title"].asStr();
        rc.ts = c["ts"].asInt();
        rc.path = c["path"].asStr();
        rc.size = (uint64_t)c["meta"]["size"].asInt();
        rc.entryType = c["meta"]["entry_type"].asStr();
        rc.source = c["meta"]["source"].asStr();
        rc.signed_ = c["meta"]["signed"].asBool();
        board.cards.push_back(std::move(rc));
    }
    // 「稍后处理」暂缓：会话级过滤（后端不知道这个概念，也没必要为它加 schema）
    if (!st.revDeferred.empty()) {
        board.cards.erase(
            std::remove_if(board.cards.begin(), board.cards.end(),
                           [this](const ReviewCard& c) {
                               for (const auto& d : st.revDeferred)
                                   if (d == c.id) return true;
                               return false;
                           }),
            board.cards.end());
    }

    board.archive.clear();
    const Json& ar = j["archive"]["rows"];
    for (size_t i = 0; i < ar.size(); i++) {
        ArchiveRow r;
        r.dot = ar.at(i)["dot"].asStr();
        r.text = ar.at(i)["text"].asStr();
        r.verdict = ar.at(i)["verdict"].asStr();
        r.ts = ar.at(i)["ts"].asInt();
        board.archive.push_back(std::move(r));
    }

    board.folded.clear();
    const Json& fo = j["folded"]["rows"];
    for (size_t i = 0; i < fo.size(); i++) {
        ArchiveRow r;
        r.dot = fo.at(i)["dot"].asStr();
        r.text = fo.at(i)["text"].asStr();
        r.verdict = fo.at(i)["verdict"].asStr();
        r.ts = fo.at(i)["ts"].asInt();
        board.folded.push_back(std::move(r));
    }

    const Json& pn = j["panel"];
    for (int i = 0; i < 14; i++) board.trend14[i] = (int)pn["trend14"].at((size_t)i).asInt();
    board.quotaCap = (int)pn["quota"]["cap"].asInt();
    board.quotaUsed = (int)pn["quota"]["used"].asInt();
    board.quotaPct = (int)pn["quota"]["pct"].asInt();
    board.oldestHours = (int)pn["oldest_hours"].asInt();
    board.rules.clear();
    const Json& rl = pn["rules"];
    for (size_t i = 0; i < rl.size(); i++) board.rules.push_back(rl.at(i).asStr());
}

void App::refreshSettings() {
    std::string js = fetchFixed(pt_get_settings, 128 * 1024);
    if (js.empty()) return;
    Json j = Json::parse(js);


    settings.groups.clear();
    const Json& gs = j["groups"];
    for (size_t i = 0; i < gs.size(); i++) {
        SettingGroup g;
        g.uiGroup = gs.at(i)["ui_group"].asStr();
        const Json& items = gs.at(i)["items"];
        for (size_t k = 0; k < items.size(); k++) {
            const Json& it = items.at(k);
            SettingItem s;
            s.key = it["key"].asStr();
            s.title = it["title"].asStr();
            s.desc = it["desc"].asStr();
            s.type = it["type"].asStr();
            s.value = it["value"].asStr();
            s.defaultValue = it["default"].asStr();
            s.min = it["min"].asInt();
            s.max = it["max"].asInt();
            s.effect = it["effect"].asStr();
            s.hardLocked = it["hard_locked"].asBool();
            s.dangerous = it["dangerous"].asBool();
            const Json& op = it["options"];
            for (size_t m = 0; m < op.size(); m++) s.options.push_back(op.at(m).asStr());
            g.items.push_back(std::move(s));
        }
        settings.groups.push_back(std::move(g));
    }

    settings.navsum.clear();
    const Json& ns = j["navsum"]["rows"];
    for (size_t i = 0; i < ns.size(); i++) {
        NavSumRow r;
        r.k = ns.at(i)["k"].asStr();
        r.v = ns.at(i)["v"].asStr();
        settings.navsum.push_back(std::move(r));
    }
    settings.progressPct = (int)j["navsum"]["progress_pct"].asInt();

    // 日志实际目录：只在刷新设置时取一次（不是每帧）。
    // 界面用它显示"日志到底写在哪儿"（当 log.directory 为空 = 跟随软件根时）。
    {
        std::string buf(1024, '\0');
        const int32_t n = pt_get_log_dir(&buf[0], (int32_t)buf.size());
        if (n > 0) {
            buf.resize((size_t)n);
            st.logActualDir = buf;
        }
    }

    applyUiSettings();
}

// 读取 ui.* 六项真正生效。
//
// 这批设置此前只有 catalog 条目、**没有任何执行方**：设置页能改、能存库、
// 导入导出也能带走，但界面纹丝不动。这里统一从 pt_get_all_settings()
// （55 项全量）读出来，应用到 AppState，渲染层按这些值画。
//
// 为什么不用 refreshSettings 那份（pt_get_settings 只含 28 项 UI 可见项）：
// ui.font_scale 等 6 项里只有 ui.theme 进了 UI，其余靠 all_settings 才能拿到。
void App::applyUiSettings() {
    std::string js;
    for (int attempt = 0; attempt < 3; attempt++) {
        int32_t need = pt_get_all_settings_size();
        if (need <= 0) return;
        js.resize((size_t)need + 1);
        int32_t got = pt_get_all_settings(&js[0], (int32_t)js.size());
        if (got >= 0) {
            js.resize((size_t)got);
            break;
        }
        js.clear();
    }
    if (js.empty()) return;

    Json j = Json::parse(js);
    const Json& arr = j["settings"];
    if (!arr.isArr()) return;

    for (size_t i = 0; i < arr.size(); i++) {
        const Json& it = arr.at(i);
        std::string key = it["key"].asStr();
        std::string val = it["value"].asStr();
        if (key == "ui.font_scale") {
            st.uiFontScale = std::clamp(atoi(val.c_str()), 80, 150);
        } else if (key == "ui.scrollbar_width") {
            st.uiScrollbarWidth = std::clamp(atoi(val.c_str()), 4, 16);
        } else if (key == "ui.animations") {
            st.uiAnimations = (val != "false");
            anim::setEnabled(st.uiAnimations);
        } else if (key == "ui.group_expanded") {
            // 分组默认展开。注意：以前这行被误写进 ui.animations 分支，
            // 导致读动画设置时把分组也设成"展开"，分组永远收不起来。
            st.uiGroupExpanded = (val == "true");
        } else if (key == "ui.group_preview_count") {
            // 0 = 折叠即完全收起；1..20 = 预览几行
            st.uiGroupPreview = std::clamp(atoi(val.c_str()), 0, 20);
        } else if (key == "ui.language") {
            // zh-CN / zh-TW / en。本版只有 zh-CN 真正翻译完，其余先存着。
            st.uiLanguage = val.empty() ? "zh-CN" : val;
        } else if (key == "ui.hidpi") {
            st.uiHiDpi = (val != "false");
        } else if (key == "ui.font_family") {
            // 界面字体：空 = 系统默认；否则是系统字体族名（设置页下拉选的）
            st.uiFontFamily = val;
        }
    }

    // 界面语言落到 i18n 层：之后所有 r.text() 都会自动查表翻译。
    // 注意要传**已解析**的语言（system → 实际语言），渲染层不认识 "system"。
    i18n::setLanguage(effectiveLanguage(st.uiLanguage));

    // 界面字体落到 Renderer（内部族名没变会直接返回，不会每帧重建 typeface）
    //
    // 语言相关的默认字体：
    //   · 用户显式选了字体 → 用它（覆盖下面的一切）
    //   · 没选 且 界面是英文 → 优先 Segoe UI：拉丁字形比雅黑的拉丁部分更准确，
    //     中文仍逐字回退到雅黑（FontBank 的缺字回退），不会出方框
    //   · 其余情况 → 空串，走 FontBank 的默认链（Microsoft YaHei UI）
    {
        std::string family = st.uiFontFamily;
        if (family.empty() && i18n::language() == "en") family = "Segoe UI";
        r.setFontFamily(family);
    }


    // 字体缩放落到 Renderer 上：它改变的是"整体缩放"（fit_ = DPI × 字体缩放），
    // 字号与控件尺寸共用同一个系数，所以 150% 下不会出现文字撑破控件。
    r.setFontScale((float)st.uiFontScale / 100.0f);
    // 放大后同样的布局需要更多像素，窗口太小就补足（见函数注释）
    ensureMinWindowForZoom();

    // 高 DPI 开关同样必须落到 Renderer：关掉就强制 1.0（100%），
    // 打开则回到当前窗口所在显示器的真实比例。
    //
    // `--dpi` 只影响"模拟的显示器 DPI"，不覆盖开关本身 —— 验收时要能
    // 同时测「200% 显示器 + 开关关闭」这种组合。
    r.setHiDpiEnabled(st.uiHiDpi);
}

float App::pageSlide() const {
    // 【已停用】切页时"整块主区从右往左滑入"。
    //
    // 用户反馈：从变更概览切到时间轴/待复核/统计报表时，右侧内容整体
    // 横向平移，显得晃眼且没有必要 —— 侧栏已经明确指示了当前页。
    // 现在恒返回 0：页面切换是瞬时换内容，不再平移。
    // 函数保留是为了不改两处调用点的结构（它们还要处理 pageOffset_ 归零）。
    return 0.0f;
}

void App::beginNavAnim() {
    if (!st.uiAnimations || !hwnd_) return;
    st.navAnimStart = (int64_t)GetTickCount64();
    // 16 ms 的动画帧定时器（id=2），tickAnim 结束时 KillTimer
    SetTimer(hwnd_, 2, 16, nullptr);
}

void App::ensureMinWindowForZoom() {
    if (!hwnd_) return;
    // `--size` 是验收用参数（强制客户区尺寸截基准图），不能被自动放大破坏
    if (winW > 0 || winH > 0) return;
    const float fit = r.scale();   // 1 逻辑单位多少设备像素（含字体缩放）
    if (fit <= 0.05f) return;
    const int needW = (int)std::lround(layout::MinW * fit);
    const int needH = (int)std::lround(layout::MinH * fit);
    RECT crc{};
    if (!GetClientRect(hwnd_, &crc)) return;
    int cw = crc.right - crc.left, ch = crc.bottom - crc.top;
    if (cw >= needW && ch >= needH) return;

    // 不能超过显示器工作区，否则窗口跑到屏幕外
    int wantW = std::max(cw, needW), wantH = std::max(ch, needH);
    RECT outer{0, 0, wantW, wantH};
    AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
    int ow = outer.right - outer.left, oh = outer.bottom - outer.top;

    HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    if (mon) {
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        if (GetMonitorInfoW(mon, &mi)) {
            ow = std::min(ow, (int)(mi.rcWork.right - mi.rcWork.left));
            oh = std::min(oh, (int)(mi.rcWork.bottom - mi.rcWork.top));
        }
    }
    SetWindowPos(hwnd_, nullptr, 0, 0, ow, oh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void App::refreshLogs() {
    std::string js((size_t)64 * 1024, '\0');
    int32_t got = pt_get_log_tail(60, &js[0], (int32_t)js.size());
    if (got < 0) return;
    js.resize((size_t)got);
    Json j = Json::parse(js);
    logs.clear();
    const Json& rows = j["rows"];
    for (size_t i = 0; i < rows.size(); i++) {
        LogRow r;
        r.ts = rows.at(i)["ts"].asInt();
        r.tag = rows.at(i)["tag"].asStr();
        r.text = rows.at(i)["text"].asStr();
        logs.push_back(std::move(r));
    }
}

void App::refreshDetail(int64_t fileId) {
    std::string js((size_t)32 * 1024, '\0');
    int32_t got = pt_get_file_detail(fileId, &js[0], (int32_t)js.size());
    if (got < 0) {
        detail.valid = false;
        return;
    }
    js.resize((size_t)got);
    Json j = Json::parse(js);

    detail.valid = true;
    detail.fileId = j["file_id"].asInt();
    detail.path = j["path"].asStr();
    detail.name = j["name"].asStr();
    detail.size = (uint64_t)j["size"].asInt();
    detail.sizeDelta = j["size_delta"].asInt();
    detail.mtime = j["mtime"].asInt();
    detail.firstSeen = j["first_seen"].asInt();
    detail.attrs = (uint32_t)j["attrs"].asInt();
    detail.entryType = j["entry_type"].asStr();
    detail.watched = j["watched"].asBool();
    detail.hashValue = j["hash"]["value"].asStr();
    detail.hashOk = j["hash"]["ok"].asBool();
    detail.hashAlgo = j["hash"]["algo"].asStr();
    detail.hashSize = (uint64_t)j["hash"]["size"].asInt();
    detail.hashMtime = j["hash"]["mtime"].asInt();
    detail.verdict = j["verdict"]["value"].asStr();
    detail.reason = j["verdict"]["reason"].asStr();

    // ── 内容差异（0.3.0）──
    // 差异是"某一次变更"的属性，不是文件的属性：同一文件可能有多条变更，
    // 每条对应的旧版本内容都不同。所以用 selChangeId 而不是 fileId。
    if (st.selChangeId != 0) {
        loadDiffFor(st.selChangeId);
    }

    // 签名校验（P1-2）：WinVerifyTrust 同步验签，几十毫秒，
    // 只在换文件时做一次（path 相同直接复用），不放到列表/扫描循环里。
    if (detail.signPath != detail.path) {
        detail.signPath = detail.path;
        std::string sj(512, '\0');
        int32_t sgot = pt_verify_signature(detail.path.c_str(), &sj[0], (int32_t)sj.size());
        if (sgot > 0) {
            sj.resize((size_t)sgot);
            Json s = Json::parse(sj);
            detail.signStatus = s["status"].asStr();
            detail.signText = s["text"].asStr();
        } else {
            detail.signStatus = "unknown";
            detail.signText = "校验失败";
        }
    }

    detail.timeline.clear();
    const Json& tl = j["timeline"];
    for (size_t i = 0; i < tl.size(); i++) {
        FileDetail::TL t;
        t.ts = tl.at(i)["ts"].asInt();
        t.kind = tl.at(i)["kind"].asStr();
        t.text = tl.at(i)["text"].asStr();
        detail.timeline.push_back(std::move(t));
    }
}

// Win11 标题栏跟随主题：深色模式开关 + 标题栏/边框/文字三色。
// 老系统上这些属性不存在，调用会返回非 0，忽略即可。
static void applyTitlebarTheme(HWND hwnd, bool dark, SkColor bg, SkColor text) {
    BOOL useDark = dark ? TRUE : FALSE;
    HRESULT hr20 = DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &useDark,
                                         sizeof useDark);
    // Win10 1809 之前用 19
    DwmSetWindowAttribute(hwnd, 19, &useDark, sizeof useDark);

    auto toColorref = [](SkColor c) -> COLORREF {
        return RGB(SkColorGetR(c), SkColorGetG(c), SkColorGetB(c));
    };
    COLORREF cap = toColorref(bg);
    COLORREF txt = toColorref(text);
    COLORREF bdr = toColorref(bg);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof cap);
    DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof txt);
    DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &bdr, sizeof bdr);

    // 非客户区重绘，否则要等拖动才变色
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    // 诊断：DWM 属性在不支持的系统上返回 E_INVALIDARG，写日志便于排查
    char lg[160];
    snprintf(lg, sizeof lg, "titlebar:dark=%d bg=%06X hr=%ld", dark ? 1 : 0, (unsigned)bg,
             (long)hr20);
    diag::stage(lg);
}

void App::applyTheme(bool dark) {
    st.dark = dark;
    r.setDark(dark);
    r.purgeCaches(); // 换主题必须清缓存，否则圆角/描边串色
    syncTitlebarTheme();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::syncTitlebarTheme() {
    if (!hwnd_) return;
    const Theme& t = r.t();
    // 标题栏要和"应用自己的顶栏"连成一片，所以取顶栏的底色（深色 Side / 浅色 Card），
    // 而不是取侧栏。取侧栏(近白)会让标题栏和顶栏之间出现一道色差。
    SkColor barBg = st.dark ? t.Side : t.Card;
    applyTitlebarTheme(hwnd_, st.dark, barBg, t.Ink2);
}

// ════════════════════════════════════════════════
// 动作
// ════════════════════════════════════════════════

void App::startScan() {
    int32_t rc = pt_scan_start();
    if (rc == 0) {
        st.scanState = ScanState::Running;
        summary.pct = 0;
        // 【不跳页】点「立即扫描」只在原地把按钮换成环形进度，**不打开**
        // 全屏扫描页 —— 用户明确要求"不是一点击就弹大窗口"。
        // 想看详情时点顶栏的「展开」按钮（Act::MenuExpand）再进扫描页。
        if (st.screen == Screen::Scan) refreshLogs();   // 在扫描页里直接开扫时刷新日志
        setToast("已开始扫描，右上角环形进度可随时点一下取消");
    } else {
        std::string err(512, '\0');
        int32_t n = pt_last_error(&err[0], (int32_t)err.size());
        if (n > 0) {
            err.resize((size_t)n);
            lastError = err;
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::pauseScan() {
    if (pt_scan_pause() == 0) st.scanState = ScanState::Paused;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::cancelScan() {
    if (pt_scan_cancel() == 0) {
        st.scanState = ScanState::Cancelled;
        // 取消后停在当前页（以前 cancelScan 之后可能还留在扫描页）
        setToast("已取消本轮扫描");
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::setVerdict(const std::string& id, const std::string& v) {
    if (pt_set_verdict(id.c_str(), v.c_str()) == 0) {
        // 联动：重拉 board + 侧栏计数
        refreshBoard();
        refreshNav();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void App::addWhitelist(const std::string& path) {
    if (path.empty()) return;
    if (pt_add_whitelist(path.c_str(), "手动加入") == 0) {
        refreshChanges();
        refreshNav();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void App::toggleWatch(const std::string& path, bool on) {
    if (path.empty()) return;
    if (pt_toggle_watch(path.c_str(), on ? 1 : 0) == 0) {
        detail.watched = on;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void App::locate(const std::string& path) {
    if (path.empty()) return;
    // 归档/历史条目的路径可能已被删除：先确认存在，再决定是否打开资源管理器
    std::wstring wp = utf8ToW(path);
    if (GetFileAttributesW(wp.c_str()) == INVALID_FILE_ATTRIBUTES) {
        setToast("文件已不存在：" + path);
        return;
    }
    pt_locate_file(path.c_str());
}

void App::focusPath(const std::string& path) {
    if (path.empty()) return;
    // 用文件名做过滤词：拖进来的可能是目录或文件，完整路径通常匹配不到
    // （列表只存显示名），文件名最稳。
    std::string name = path;
    const size_t sp = name.find_last_of("\\/");
    if (sp != std::string::npos && sp + 1 < name.size()) name = name.substr(sp + 1);
    if (name.empty()) name = path;

    st.screen = Screen::Overview;
    st.navSel = 1;
    st.viewMode = ViewMode::List;
    st.listScroll = 0;
    st.listOffset = 0;
    st.searchText = name;
    st.searchBox.clear();        // 别让搜索框抢焦点，否则键盘导航被吃掉
    beginNavAnim();
    refreshChanges();

    setToast("已定位：" + name);
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::exportReport() {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"CSV 文件\0*.csv\0JSON 文件\0*.json\0HTML 报告\0*.html\0Markdown 报告\0*.md\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"csv";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;

    std::string u8;
    int n = WideCharToMultiByte(CP_UTF8, 0, file, -1, nullptr, 0, nullptr, nullptr);
    u8.resize((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, file, -1, &u8[0], n, nullptr, nullptr);
    if (!u8.empty() && u8.back() == '\0') u8.pop_back();

    // nFilterIndex 从 1 开始：1=CSV 2=JSON 3=HTML 4=Markdown
    // 与后端 pt_export_report 的 kind 对应：kind = index - 1
    int kind = (int)ofn.nFilterIndex - 1;
    if (kind < 0 || kind > 3) kind = 0;
    if (pt_export_report(u8.c_str(), kind) == 0) {
        setToast("已导出到 " + u8);
    } else {
        std::string e(256, '\0');
        int32_t en = pt_last_error(&e[0], (int32_t)e.size());
        if (en > 0) {
            e.resize((size_t)en);
            setToast("导出失败：" + e);
        } else {
            setToast("导出失败");
        }
    }
}

// 恢复默认：group 为空 = 全部。路径类项跳过 —— 它们由安装位置决定，
// 重置成空会把数据库指回 <软件根>\data，属于"换库"而不是"恢复偏好"。
int App::resetSettings(const std::string& group) {
    int n = 0;
    for (auto& g : settings.groups) {
        if (!group.empty() && g.uiGroup != group) continue;
        for (auto& s : g.items) {
            if (s.hardLocked) continue;
            if (s.type == "path") continue;
            if (s.value == s.defaultValue) continue;
            if (pt_set_setting(s.key.c_str(), s.defaultValue.c_str()) == 0) n++;
        }
    }
    refreshSettings();
    InvalidateRect(hwnd_, nullptr, FALSE);
    return n;
}

// ────────────────────────────────────────────────────────────
// 配置导出 / 导入
//
// 文件格式（pantrace-settings / formatVersion 1）刻意做成「只看 key」：
// 导入端按 key 逐项合并，所以跨版本、跨机器都能用：
//   - 未知 key（新版本文件 → 旧版本）       → 跳过，不报错
//   - 文件里没有的 key（旧文件 → 新版本）   → 保持当前值，不重置
//   - 值非法（被校验矩阵拒绝）              → 跳过并记入报告
//   - 路径类设置本机不存在（跨系统导入）     → 跳过并记入报告，不写坏配置
// 元字段（format/formatVersion/platform/appVersion...）只做提示，导入时不 hard fail。
// ────────────────────────────────────────────────────────────

namespace {

std::string jsonEsc(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", (unsigned)(unsigned char)c);
                    o += b;
                } else {
                    o.push_back(c);
                }
        }
    }
    return o;
}

// Json 值 → 字符串（导入时容错：数字/布尔也能落进字符串设置）
std::string jsonToString(const Json& v) {
    if (v.type() == Json::T::Str) return v.asStr();
    if (v.type() == Json::T::Bool) return v.asBool() ? "true" : "false";
    if (v.type() == Json::T::Num) {
        double d = v.asNum();
        long long i = (long long)d;
        if ((double)i == d) return std::to_string(i);
        char b[64];
        snprintf(b, sizeof b, "%.6g", d);
        return b;
    }
    return std::string();
}

std::string nowLocalText() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char b[64];
    snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour,
             st.wMinute, st.wSecond);
    return b;
}

// 当前 Unix 毫秒（导出文件的时间戳，跨系统也能读懂）
int64_t unixMsNow() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

// 把导入报告追加到 <软件根>\log\settings-import.log（UTF-8，便于排查）
void appendImportLog(const std::wstring& rootDir, const std::string& text) {
    std::wstring path = rootDir + L"\\log\\settings-import.log";
    CreateDirectoryW((rootDir + L"\\log").c_str(), nullptr);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
    std::string s = "---- " + nowLocalText() + " ----\r\n" + text + "\r\n";
    WriteFile(h, s.data(), (DWORD)s.size(), &w, nullptr);
    CloseHandle(h);
}

} // namespace

bool App::exportSettingsTo(const std::string& path, std::string& err) {
    // 1) 从后端取全部 55 项（含不进 UI 的高级项）
    std::string js;
    for (int attempt = 0; attempt < 3; attempt++) {
        int32_t need = pt_get_all_settings_size();
        if (need <= 0) {
            err = "后端未就绪，无法读取配置";
            return false;
        }
        js.resize((size_t)need + 1);
        int32_t got = pt_get_all_settings(&js[0], (int32_t)js.size());
        if (got >= 0) {
            js.resize((size_t)got);
            break;
        }
        js.clear();
    }
    if (js.empty()) {
        err = "读取配置失败";
        return false;
    }

    Json j = Json::parse(js);
    const Json& arr = j["settings"];
    if (!arr.isArr() || arr.size() == 0) {
        err = "后端返回的配置为空";
        return false;
    }

    // 2) 写出带元信息的稳定格式
    std::string out;
    out += "{\n";
    out += "  \"format\": \"pantrace-settings\",\n";
    out += "  \"formatVersion\": 1,\n";
    out += "  \"app\": \"PanTrace\",\n";
    out += "  \"schema\": 4,\n";
    out += "  \"platform\": \"windows-x64\",\n";
    out += "  \"exportedAt\": " + std::to_string((long long)unixMsNow()) + ",\n";
    out += "  \"exportedAtLocal\": \"" + jsonEsc(nowLocalText()) + "\",\n";
    out += "  \"settingsCount\": " + std::to_string((int)arr.size()) + ",\n";
    out +=
        "  \"compat\": \"按 key 合并：未知项跳过 / 文件缺失项保持当前值 / 路径不存在跳过；"
        "格式版本仅作提示\",\n";
    out += "  \"settings\": [\n";
    for (size_t i = 0; i < arr.size(); i++) {
        const Json& it = arr.at(i);
        out += "    {\"key\": \"" + jsonEsc(it["key"].asStr()) + "\", \"value\": \"" +
               jsonEsc(it["value"].asStr()) + "\", \"kind\": \"" + jsonEsc(it["kind"].asStr()) +
               "\", \"default\": \"" + jsonEsc(it["default"].asStr()) + "\", \"effect\": \"" +
               jsonEsc(it["effect"].asStr()) + "\"";
        const std::string title = it["title"].asStr();
        if (!title.empty()) out += ", \"title\": \"" + jsonEsc(title) + "\"";
        out += "}";
        if (i + 1 < arr.size()) out += ",";
        out += "\n";
    }
    out += "  ]\n}\n";

    std::wstring wp = utf8ToW(path);
    FILE* f = _wfopen(wp.c_str(), L"wb");
    if (!f) {
        err = "无法写入文件（路径不可写？）：" + path;
        return false;
    }
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return true;
}

int App::importSettingsFrom(const std::string& path, std::string& report) {
    std::wstring wp = utf8ToW(path);
    FILE* f = _wfopen(wp.c_str(), L"rb");
    if (!f) {
        report = "无法打开文件：" + path;
        return -1;
    }
    std::string text;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        text.append(buf, n);
        if (text.size() > 4u * 1024 * 1024) { // 防御：配置文件不该超过 4MB
            fclose(f);
            report = "文件过大（>4MB），已中止";
            return -1;
        }
    }
    fclose(f);
    // 去 UTF-8 BOM
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF) {
        text.erase(0, 3);
    }

    Json root = Json::parse(text);
    if (!root.isObj()) {
        report = "不是合法的设置文件（JSON 解析失败或根节点不是对象）";
        return -1;
    }

    // 3) 兼容三种形态：settings 数组（标准）/ settings 对象 / 根对象就是 key→value（早期导出）
    struct Pair {
        std::string key, value;
    };
    std::vector<Pair> pairs;
    const Json& arr = root["settings"];
    if (arr.isArr()) {
        for (size_t i = 0; i < arr.size(); i++) {
            const Json& it = arr.at(i);
            Pair p;
            p.key = it["key"].asStr();
            p.value = jsonToString(it["value"]);
            if (!p.key.empty()) pairs.push_back(std::move(p));
        }
    } else if (arr.isObj()) {
        for (auto& kv : arr.entries()) {
            pairs.push_back({kv.first, jsonToString(kv.second)});
        }
    } else {
        // 早期版本导出的就是扁平 {key: value}
        for (auto& kv : root.entries()) {
            if (kv.first == "format" || kv.first == "formatVersion" || kv.first == "app" ||
                kv.first == "schema" || kv.first == "platform" || kv.first == "exportedAt" ||
                kv.first == "exportedAtLocal" || kv.first == "settingsCount" ||
                kv.first == "compat")
                continue;
            pairs.push_back({kv.first, jsonToString(kv.second)});
        }
    }
    if (pairs.empty()) {
        report = "文件里没有可导入的设置项";
        return -1;
    }

    // 4) 逐项应用（后端负责校验/路径存在性判断）
    int applied = 0, unknown = 0, invalid = 0, missingPath = 0;
    std::string detail;
    for (auto& p : pairs) {
        int32_t rc = pt_import_setting(p.key.c_str(), p.value.c_str());
        if (rc == 0) {
            applied++;
            continue;
        }
        std::string why(256, '\0');
        int32_t en = pt_last_error(&why[0], (int32_t)why.size());
        if (en > 0) {
            why.resize((size_t)en);
        } else {
            why = "未提供原因";
        }
        const char* tag = "无效";
        if (rc == 1) {
            unknown++;
            tag = "未知项";
        } else if (rc == 2) {
            invalid++;
            tag = "值非法";
        } else if (rc == 3) {
            missingPath++;
            tag = "路径不存在";
        } else {
            invalid++;
            tag = "写入失败";
        }
        detail += "[" + std::string(tag) + "] " + p.key + " = " + p.value + "  // " + why + "\n";
    }

    // 5) 收尾：刷新界面/主题，写报告
    refreshSettings();
    refreshNav();
    refreshSummary();
    for (auto& g : settings.groups) {
        for (auto& s : g.items) {
                // 5 个值都要认（原来只处理 dark/light，导致导入配置时
                // 深蓝/暖沙/跟随系统被静默忽略）
                if (s.key == "ui.theme") applySkin(skinFromKey(s.value.c_str()));
        }
    }

    char head[512];
    snprintf(head, sizeof head,
             "导入完成：应用 %d 项；跳过 %d 项（未知 %d / 非法 %d / 路径不存在 %d）",
             applied, unknown + invalid + missingPath, unknown, invalid, missingPath);
    report = head;
    std::string logText = std::string(head) + "\n源文件：" + path + "\n";
    if (!detail.empty()) logText += "---- 跳过明细 ----\n" + detail;
    appendImportLog(rootDir, logText);
    return applied;
}

void App::exportSettings() {
    wchar_t file[MAX_PATH] = L"pantrace-settings.json";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"PanTrace 设置文件\0*.json\0所有文件\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"导出设置（全版本兼容）";
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;

    std::string path;
    int n = WideCharToMultiByte(CP_UTF8, 0, file, -1, nullptr, 0, nullptr, nullptr);
    path.resize((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, file, -1, &path[0], n, nullptr, nullptr);
    if (!path.empty() && path.back() == '\0') path.pop_back();

    std::string err;
    if (exportSettingsTo(path, err)) {
        setToast("设置已导出：" + path);
    } else {
        lastError = err;
        setToast("导出失败：" + err);
    }
}

void App::importSettings() {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"PanTrace 设置文件\0*.json\0所有文件\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"导入设置（按 key 合并，未知/无效项自动跳过）";
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    std::string path;
    int n = WideCharToMultiByte(CP_UTF8, 0, file, -1, nullptr, 0, nullptr, nullptr);
    path.resize((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, file, -1, &path[0], n, nullptr, nullptr);
    if (!path.empty() && path.back() == '\0') path.pop_back();

    std::string report;
    int applied = importSettingsFrom(path, report);
    setToast(report.empty() ? std::string("导入失败") : report);
    if (applied < 0) lastError = report;
}

// ───────────────────────── 「添加」弹层 ─────────────────────────

void App::addDlgOpenFor(int kind) {
    st.addDlgOpen = true;
    st.addDlgKind = kind;
    st.addDlgBuf.clear();
    st.addDlgCaret = 0;
    st.addDlgLevel = 1;      // 默认「提醒」：规则里最常见的一档
    st.addDlgErr.clear();
    // 弹层抢走键盘焦点，别让搜索框继续吃字符
    st.searchBox.clear();
    st.setEditKey.clear();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::addDlgClose() {
    st.addDlgOpen = false;
    st.addDlgErr.clear();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::addDlgSubmit() {
    std::string v = st.addDlgBuf;
    // 去掉首尾空白：用户从别处复制路径常常带空格或换行
    auto trim = [](std::string& s) {
        const char* ws = " \t\r\n";
        const size_t b = s.find_first_not_of(ws);
        if (b == std::string::npos) { s.clear(); return; }
        const size_t e = s.find_last_not_of(ws);
        s = s.substr(b, e - b + 1);
    };
    trim(v);
    if (v.empty()) {
        st.addDlgErr = (st.addDlgKind == 0 || st.addDlgKind >= 3) ? "路径不能为空"
                                                             : "匹配模式不能为空";
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    // kind 3 = 扫描根，kind 4 = 排除路径：都是"往多路径列表追加一条"，
    // 不走后端 pt_add_*，直接改设置（setSetting 会触发校验 + 落库）。
    if (st.addDlgKind == 3 || st.addDlgKind == 4) {
        const char* key = (st.addDlgKind == 3) ? "scan.root" : "scan.exclude";
        listAppend(key, v);
        st.addDlgOpen = false;
        st.addDlgErr.clear();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    int32_t rc = -1;
    if (st.addDlgKind == 0) {
        // 监控名单：路径必须像路径（含分隔符或盘符），否则用户填个词就进去了
        const bool looksPath = (v.find('\\') != std::string::npos) ||
                               (v.find('/') != std::string::npos) ||
                               (v.size() >= 2 && v[1] == ':');
        if (!looksPath) {
            st.addDlgErr = "请填完整路径（如 C:\\Users\\me\\文档\\a.docx）";
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        rc = pt_add_whitelist(v.c_str(), "手动添加");
    } else {
        static const char* kVal[] = {"high", "mid", "low"};
        const int lv = std::clamp(st.addDlgLevel, 0, 2);
        rc = pt_add_rule(v.c_str(), kVal[lv], "手动添加");
    }

    if (rc == 0) {
        st.addDlgOpen = false;
        st.addDlgErr.clear();
        refreshList();
        refreshNav();
        setToast((st.addDlgKind == 0 ? "已加入监控名单：" : "已添加规则：") + v);
    } else {
        std::string e(256, '\0');
        const int32_t n = pt_last_error(&e[0], (int32_t)e.size());
        if (n > 0) { e.resize((size_t)n); st.addDlgErr = e; }
        else { st.addDlgErr = "添加失败"; }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

bool App::addDlgKey(int vk, bool ctrl) {
    if (!st.addDlgOpen) return false;
    if (vk == VK_ESCAPE) { addDlgClose(); return true; }
    if (vk == VK_RETURN) { addDlgSubmit(); return true; }
    if (vk == VK_BACK) {
        int& c = st.addDlgCaret;
        if (c > 0) {
            int from = c - 1;
            while (from > 0 && ((unsigned char)st.addDlgBuf[(size_t)from] & 0xC0) == 0x80) from--;
            st.addDlgBuf.erase((size_t)from, (size_t)(c - from));
            c = from;
            st.addDlgErr.clear();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }
    if (vk == VK_DELETE) {
        int& c = st.addDlgCaret;
        if (c < (int)st.addDlgBuf.size()) {
            int to = c + 1;
            while (to < (int)st.addDlgBuf.size() &&
                   ((unsigned char)st.addDlgBuf[(size_t)to] & 0xC0) == 0x80) to++;
            st.addDlgBuf.erase((size_t)c, (size_t)(to - c));
            st.addDlgErr.clear();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }
    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_HOME || vk == VK_END) {
        int& c = st.addDlgCaret;
        if (vk == VK_LEFT && c > 0) {
            int from = c - 1;
            while (from > 0 && ((unsigned char)st.addDlgBuf[(size_t)from] & 0xC0) == 0x80) from--;
            c = from;
        } else if (vk == VK_RIGHT && c < (int)st.addDlgBuf.size()) {
            int to = c + 1;
            while (to < (int)st.addDlgBuf.size() &&
                   ((unsigned char)st.addDlgBuf[(size_t)to] & 0xC0) == 0x80) to++;
            c = to;
        } else if (vk == VK_HOME) {
            c = 0;
        } else if (vk == VK_END) {
            c = (int)st.addDlgBuf.size();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    // 弹层打开时其它键一律吃掉：避免 Ctrl+R 之类全局快捷键在输入路径时触发扫描
    (void)ctrl;
    return true;
}

bool App::addDlgChar(wchar_t ch) {
    if (!st.addDlgOpen) return false;
    if (ch < 32 || ch == 127) return true;   // 控制字符吞掉
    if (ch >= 0xD800 && ch <= 0xDFFF) return true;
    char buf[8]{};
    const int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, buf, (int)sizeof buf - 1, nullptr,
                                      nullptr);
    if (n <= 0) return true;
    int& c = st.addDlgCaret;
    if (c < 0) c = 0;
    if (c > (int)st.addDlgBuf.size()) c = (int)st.addDlgBuf.size();
    if (st.addDlgBuf.size() + (size_t)n > 500) return true;   // 路径上限
    st.addDlgBuf.insert((size_t)c, buf, (size_t)n);
    c += n;
    st.addDlgErr.clear();
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

void App::setSetting(const std::string& key, const std::string& value, SettingItem* item) {
    int32_t rc = pt_set_setting(key.c_str(), value.c_str());
    if (rc == 0) {
        if (item) {
            item->value = value;
            item->error = false;
            item->errorMsg.clear();
        }
        if (key == "ui.theme") {
        // 5 个值全认：skinFromKey 覆盖 light/dark/navy/sand/system，
        // 原来只处理 dark/light，选深蓝/暖沙/跟随系统等于点了没反应。
        applySkin(skinFromKey(value.c_str()));
        }
        refreshSettings();
        // 分组折叠相关的两项会改变列表的默认折叠 / 预览行数：改完立刻按新值
        // 重建分组，否则用户改完设置切回概览页还是旧样子，以为没生效。
        if (key == "ui.group_expanded" || key == "ui.group_preview_count") {
            // 用户改的是"默认值"，把本次运行里手动切换过的记忆清掉，
            // 否则旧的手动状态会盖住新默认值（表现为"改了没反应"）。
            st.groupCollapseOverride.clear();
            refreshChanges();
        }
    } else {
        std::string err(512, '\0');
        int32_t n = pt_last_error(&err[0], (int32_t)err.size());
        if (n > 0) {
            err.resize((size_t)n);
            if (item) {
                item->error = true;
                item->errorMsg = err;
            } else {
                lastError = err;
            }
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ════════════════════════════════════════════════
// 定时器：扫描进度
// ════════════════════════════════════════════════

void App::tick() {
    // 推进动效时钟（每帧一次）。tick 只做一件事：把到期的动画槽标记完成。
    // 池是静态数组，这里不分配任何内存。
    anim::tick((int64_t)GetTickCount64());
    anim::clearDirty();

    if (!backendReady) return;

    int32_t pct = 0, state = 0;
    pt_scan_progress(&pct, &state);

    bool changed = false;
    if (pct != summary.pct || state != summary.scanState) changed = true;

    bool wasRunning = (st.scanState == ScanState::Running || st.scanState == ScanState::Paused);
    st.scanState = (ScanState)state;
    summary.pct = pct;
    summary.scanState = state;
    st.scanPct = pct;   // 顶栏扫描球直接读这个，之前从没在 tick 里同步过，永远显示 0

    // 扫描进行中：只拉原子量（不碰 DB），否则每 150 ms 一次全量 summary 会
    // 和扫描线程抢 SQLite 写锁，把扫描速度拖垮一半以上。
    if (state == 1 || state == 2) {
        int64_t ent = 0, uns = 0, skp = 0, el = 0;
        char pathBuf[1024]{};
        pt_scan_stats(&ent, &uns, &skp, &el, pathBuf, (int32_t)sizeof pathBuf);

        if (ent != summary.stEntries || el != (int64_t)(summary.elapsedSec * 1000)) changed = true;
        summary.stEntries = ent;
        summary.stUnstable = uns;
        summary.stSkipped = skp;
        summary.elapsedSec = (float)el / 1000.0f;
        if (pathBuf[0]) summary.currentPath = pathBuf;
    }

    // 扫描结束 → 联动刷新（§8 跨屏联动）
    if (wasRunning && state == 0) {
        refreshSummary();
        refreshNav();
        refreshChanges();
        refreshBoard();
        if (st.screen == Screen::Scan) refreshLogs();   // 扫描页的日志尾巴跟上
        pt_reclaim_now(); // T1 全套回收
        r.purgeCaches();
        changed = true;
    }

    // 状态栏「下次扫描 mm:ss」实时倒计时。
    //
    // `nextScanSec` 只在 refreshSummary() 时填充，而那只在扫描结束等
    // 少数时机调用 —— 倒计时在界面上是静止的。这里用专用的轻量 FFI
    // 每 150 ms 读一次原子量，秒数变化时重绘。
    {
        int64_t left = pt_next_scan_sec();
        if (left != summary.nextScanSec) {
            summary.nextScanSec = left;
            changed = true;
        }
    }

    // 搜索框获得焦点时让光标闪烁（150ms 定时器驱动重绘）
    //
    // 用 FALSE：我们是全自绘（Skia 画满整个客户区），不需要系统擦背景。
    // 用 TRUE 会让每 150 ms 都触发一次 WM_ERASEBKGND + 全窗口重绘，
    // 在低配机器上有可感知的额外开销。
    if (!st.searchBox.empty()) InvalidateRect(hwnd_, nullptr, FALSE);

    // 「添加」弹层的输入框同样要闪光标：它没有自己的定时器，
    // 靠这条 150ms 的 tick 重绘驱动明灭。漏了它光标就定格在某一帧。
    if (st.addDlgOpen) InvalidateRect(hwnd_, nullptr, FALSE);

    // 批量确认的武装态超时（10 秒）→ 按钮回到普通态
    if (st.batchArm != 0 && (int64_t)GetTickCount64() >= st.batchArmUntil) {
        st.batchArm = 0;
        changed = true;
    }

    // Toast 到期 → 清掉并重绘
    if (!st.toast.empty() && (int64_t)GetTickCount64() >= st.toastUntil) {
        st.toast.clear();
        changed = true;
    }

    // 只有数值真的变了才重绘（否则 150ms 定时器会拖满 CPU）
    if (changed) InvalidateRect(hwnd_, nullptr, FALSE);
}

// 页面切换动画帧：动画期间用 16 ms 的独立定时器驱动重绘。
//
// 为什么不挂在 150 ms 的主定时器上：那样 190 ms 的动画只有 1~2 帧，
// 看起来像"闪一下"而不是滑动。这里只在切换后的 ~200 ms 内临时开一个
// 高频定时器，结束立刻 KillTimer —— 稳态下没有任何额外开销。
void App::tickAnim() {
    // 动画帧驱动：只要还有动画在跑，就以 ~60 fps 重绘，直到全部结束再销毁定时器。
    //
    // 【曾经的 bug】动画只在"开始的那一帧"算了一次值，之后没人再请求重绘，
    // 于是画面停在第 0 帧 —— 用户看到的就是"没有效果"。
    // 现在：绘制末尾（App::draw）发现有活动动画就 InvalidateRect，
    // 这个定时器负责在动画期间把时钟推进下去。
    anim::tick((int64_t)GetTickCount64());

    const bool pageAnim = (st.navAnimStart != 0);
    if (pageAnim) {
        const int64_t el = (int64_t)GetTickCount64() - st.navAnimStart;
        if (el >= 190) st.navAnimStart = 0;
    }

    if (!pageAnim && anim::activeCount() == 0) {
        KillTimer(hwnd_, 2);
        // 收尾一帧：让动画结束后落在准确的目标值上
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}
} // namespace pt
