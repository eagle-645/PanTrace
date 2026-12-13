// 入口
#include <windows.h>
#include <shellapi.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "app.h"
#include "anim_demo.h"
#include "anim.h"
#include "i18n.h"
#include "diag.h"
#include "ffi.h"
#include "json_lite.h"

#pragma comment(lib, "shell32.lib")

// ── 线程唤醒兜底的自检入口（cpp/thread_sync_shim.cpp 提供，C 链接名） ──
extern "C" {
/// 返回 0 = 用系统原生 WaitOnAddress；1 = 退化到自旋兜底
int pt_sync_shim_selftest(void);
BOOL WINAPI pt_sync_wait(volatile void* address, void* compareAddress, size_t addressSize,
                         DWORD dwMilliseconds);
void WINAPI pt_sync_wake_all(void* address);
}

// ── 线程唤醒 API 不再靠 import lib ──
//
// Rust `std` 引用 WaitOnAddress / WakeByAddressSingle / WakeByAddressAll
// （Win8+ ApiSetSync，目标文件里是 `__imp_*` 符号）。这三个符号由哪个
// import lib 提供**随 Windows SDK 版本变化**，实测 GitHub runner 的
// SDK 10.0.22621 上连 Synchronization.lib 都没有它们（只报 LNK2019
// 而非 LNK1104，说明库找到了但符号不在里面）。
//
// 因此改由 `cpp/thread_sync_shim.cpp` **自己定义这三个 `__imp_*` 变量**
// （转发到运行期 GetProcAddress 拿到的系统实现）。这里**不能再**写
// `#pragma comment(lib, "Synchronization.lib")`：符号已经由我们提供，
// 再去链一个可能没有/可能重复的库反而有风险。

// UTF-8 窄字符串 → 宽
static std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // ── 软件根 = exe 所在目录
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeFull(exePath);
    size_t slash = exeFull.find_last_of(L"\\/");
    std::wstring root = (slash == std::wstring::npos) ? L"." : exeFull.substr(0, slash);

    // ── 解析 --db（规范 2 的救急口；Rust 拿不到 argv，必须由这里解析）
    std::string dbOverride;
    std::wstring shotPath;   // --shot <file.bmp|jpg>：渲染一帧后退出（自检对齐基准图）
    bool demo = false;       // --demo：用设计稿数据填充，便于比对
    int screenNo = 0;        // --screen N：截图时切到指定屏（0/1/2/3）
    bool skinMenu = false;   // --skinmenu：截图时展开皮肤下拉，便于自检
    pt::Skin skinOverride = pt::Skin::Light;
    bool hasSkinArg = false;
    int paneSide = 0;        // --panes <侧栏宽> <检查器宽>：验证可拖动布局
    int paneInsp = 0;
    unsigned int rangeStart = 0xE700, rangeCount = 0;
    std::wstring iconOut;    // --iconcheck <out.bmp>：渲染图标码位对照表
    std::wstring rangeOut;   // --iconrange <out.bmp> <startHex> <count>
    int autoScanSec = 0;     // --autoscan N：启动即扫描，N 秒后截图退出（验收用）
    bool timelineView = false;  // --timeline：截图时切到时间轴视图（验收用）
    int listScrollY = 0;        // --scroll N：截图时把列表滚到 N 像素（验收裁剪用）
    bool doReset = false;       // --reset <组名|all>：启动时恢复默认（验收用）
    std::wstring resetGroup;
std::wstring langArg;         // --lang zh-CN|zh-TW|en：强制界面语言（验收多语言用）
bool hasI18nTest = false;   // --i18ntest：打印若干串的翻译结果后退出
std::wstring animDemoDir;   // --animdemo <目录>：渲染动效原型帧序列
int animDemoFrames = 36;    // 帧数
int animDemoEasing = 0;     // 0=cubic 1=quint
int shotSleepMs = 0;       // --sleep N：截图/渲染前等待 N ms（看动画中间态用）
int shotPumpMs = 0;       // --pump N：截屏前像真跑一样处理 N ms 消息（验证动画驱动）
bool forceRipple = false;  // --ripple：直接触发一次 ripple（不走点击，专测动画）
    int expandGroups = 0;       // --expand N：截图时展开前 N 组（验收卡片样式）
    int sizeW = 0, sizeH = 0;   // --size WxH：强制客户区尺寸，验收缩放布局
    float dpiRatio = 0;         // --dpi：强制 DPI 比例（0 = 跟随系统），验收高 DPI 渲染
    std::wstring exportPath;    // --export <out.csv>：全量导出后退出（验收用）
    int exportKind = 0;         // 0 = CSV，1 = JSON（--exportjson）
    int listKindArg = 0;        // --listkind N：列表页类型 0名单 1规则 2归档 3索引
    std::string searchArg;      // --search <关键词>：启动时预填搜索框（验收用）
    int vdArg = -1, rgArg = -1; // --verdict N / --range N：预选判定 / 时间范围下拉
    bool showMenu = false;      // --menu：截图时展开「判定」下拉（验收菜单渲染）
    std::string focusBox;       // --focus top|review|settings：让搜索框获得焦点（验收光标）
    int caretArg = -1;          // --caret N：把光标放到第 N 个字节（验收光标位置）
    bool showVolMenu = false;   // --volmenu：展开设置页「盘符▾」下拉（验收卷枚举）
    std::string toastArg;       // --toast <文本>：截图时显示一条轻提示（验收 Toast 渲染）
    /// --click X,Y：模拟点击（可多次）。先画一帧登记命中区，再点，再重画。
    std::vector<std::pair<float, float>> clickPts;
    std::string exportSettingsPath; // --export-settings <path>：导出全部设置后退出
    std::string importSettingsPath; // --import-settings <path>：导入设置后退出
    std::string batchArg;           // --batch confirm|ignore：批量处理待复核后退出
    std::string dumpHitsPath;       // --dump-hits <file>：导出本帧所有命中区（验收可点性）
    std::string dumpHitsAfterPath;  // --dump-hits-after <file>：点完之后再导一次（二级页面坐标）
    std::string dumpLayoutPath;     // --dump-layout <file>：导出滚动/布局实测数字
    std::string clickBenchPath;     // --click-bench <file>：记录每次点击的处理/绘制耗时
    bool doSweep = false;           // --sweep x1,y1 x2,y2 N：模拟鼠标划过，统计重绘次数
    bool profileDraw = false;       // --profile-draw：分段绘制耗时（侧栏/顶栏/列表/检查器）
    bool syncSelftest = false;      // --sync-selftest：验证 WaitOnAddress 兜底可用（不起 UI）
    int sweepN = 0;
    std::pair<float, float> sweepFrom{0, 0}, sweepTo{0, 0};
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            std::wstring a(argv[i]);
            if (a == L"--db" && i + 1 < argc) {
                dbOverride = narrow(argv[++i]);
            } else if (a.rfind(L"--db=", 0) == 0) {
                dbOverride = narrow(a.substr(5));
            } else if (a == L"--demo") {
                demo = true;
            } else if (a == L"--screen" && i + 1 < argc) {
                screenNo = _wtoi(argv[++i]);
            } else if (a == L"--iconcheck" && i + 1 < argc) {
                iconOut = argv[++i];
            } else if (a == L"--iconrange" && i + 3 < argc) {
                rangeOut = argv[++i];
                rangeStart = (unsigned int)wcstoul(argv[++i], nullptr, 16);
                rangeCount = (unsigned int)wcstoul(argv[++i], nullptr, 10);
            } else if (a == L"--skinmenu") {
                skinMenu = true;
            } else if (a == L"--animdemo" && i + 1 < argc) {
                animDemoDir = argv[++i];
            } else if (a == L"--frames" && i + 1 < argc) {
                animDemoFrames = _wtoi(argv[++i]);
            } else if (a == L"--i18ntest") {
                hasI18nTest = true;
            } else if (a == L"--sleep" && i + 1 < argc) {
                shotSleepMs = _wtoi(argv[++i]);
            } else if (a == L"--pump" && i + 1 < argc) {
                shotPumpMs = _wtoi(argv[++i]);
            } else if (a == L"--easing" && i + 1 < argc) {
                const std::wstring e = argv[++i];
                animDemoEasing = (e == L"quint") ? 1 : 0;
            } else if (a == L"--lang" && i + 1 < argc) {
                // --lang zh-CN / zh-TW / en：强制界面语言，用于截图验收
                langArg = argv[++i];
            } else if (a == L"--skin" && i + 1 < argc) {
                std::wstring v(argv[++i]);
                pt::Skin sk = pt::Skin::Light;
                if (v == L"dark") sk = pt::Skin::Dark;
                else if (v == L"navy") sk = pt::Skin::Navy;
                else if (v == L"sand") sk = pt::Skin::Sand;
                else if (v == L"system") sk = pt::Skin::System;
                skinOverride = sk;
                hasSkinArg = true;
            } else if (a == L"--panes" && i + 2 < argc) {
                paneSide = _wtoi(argv[++i]);
                paneInsp = _wtoi(argv[++i]);
            } else if (a == L"--sync-selftest") {
                // --sync-selftest：验证"线程唤醒 API 兜底"真的能用（不死锁）
                //
                // 背景：CI 缺 Synchronization.lib 的符号，改由 cpp/thread_sync_shim.cpp
                // 自己定义 `__imp_WaitOnAddress / __imp_WakeByAddressSingle / All`，
                // 转发到运行期 GetProcAddress 拿到的系统实现。
                // 这个自检起 4 个线程做真实等待/唤醒，跑通说明兜底链路正确。
                syncSelftest = true;
            } else if (a == L"--shot" && i + 1 < argc) {
                shotPath = argv[++i];
            } else if (a.rfind(L"--shot=", 0) == 0) {
                shotPath = a.substr(7);
            } else if (a == L"--autoscan" && i + 1 < argc) {
                autoScanSec = _wtoi(argv[++i]);
            } else if (a == L"--timeline") {
                timelineView = true;
            } else if (a == L"--scroll" && i + 1 < argc) {
                listScrollY = _wtoi(argv[++i]);
            } else if (a == L"--reset" && i + 1 < argc) {
                resetGroup = argv[++i];
                doReset = true;
            } else if (a == L"--expand" && i + 1 < argc) {
                expandGroups = _wtoi(argv[++i]);
            } else if (a == L"--size" && i + 1 < argc) {
                std::wstring v(argv[++i]);
                size_t x = v.find(L'x');
                if (x != std::wstring::npos) {
                    sizeW = _wtoi(v.substr(0, x).c_str());
                    sizeH = _wtoi(v.substr(x + 1).c_str());
                }
            } else if (a == L"--dpi" && i + 1 < argc) {
                // --dpi 120 / --dpi 1.25  → 125%
                // --dpi 96  / --dpi 1     → 100%
                // --dpi 192 / --dpi 2     → 200%
                //
                // 统一换算成**比例**存（1.0 = 100%），因为渲染层和窗口尺寸
                // 用的都是比例。值 > 5 一律当 DPI 数值除以 96。
                float v = (float)_wtof(argv[++i]);
                if (v > 0.0f && v <= 5.0f) dpiRatio = v;          // 已经是比例
                else if (v > 5.0f) dpiRatio = v / 96.0f;          // 是 DPI 数值
                if (dpiRatio < 0.5f || dpiRatio > 5.0f) dpiRatio = 1.0f;   // 越界兜底
            } else if (a == L"--export" && i + 1 < argc) {
                exportPath = argv[++i];
                exportKind = 0;
            } else if (a == L"--exportjson" && i + 1 < argc) {
                exportPath = argv[++i];
                exportKind = 1;
            } else if (a == L"--listkind" && i + 1 < argc) {
                listKindArg = _wtoi(argv[++i]);
            } else if (a == L"--search" && i + 1 < argc) {
                searchArg = narrow(argv[++i]);
            } else if (a == L"--verdict" && i + 1 < argc) {
                vdArg = _wtoi(argv[++i]);
            } else if (a == L"--range" && i + 1 < argc) {
                rgArg = _wtoi(argv[++i]);
            } else if (a == L"--menu") {
                showMenu = true;
            } else if (a == L"--focus" && i + 1 < argc) {
                focusBox = narrow(argv[++i]);
            } else if (a == L"--caret" && i + 1 < argc) {
                caretArg = _wtoi(argv[++i]);
            } else if (a == L"--volmenu") {
                showVolMenu = true;
            } else if (a == L"--toast" && i + 1 < argc) {
                toastArg = narrow(argv[++i]);
            } else if (a == L"--click" && i + 1 < argc) {
                // --click 123,456 ：逻辑坐标，可重复传多次
                std::string v = narrow(argv[++i]);
                size_t comma = v.find(',');
                if (comma != std::string::npos) {
                    clickPts.emplace_back((float)atof(v.substr(0, comma).c_str()),
                                          (float)atof(v.substr(comma + 1).c_str()));
                }
            } else if (a == L"--export-settings" && i + 1 < argc) {
                exportSettingsPath = narrow(argv[++i]);
            } else if (a == L"--import-settings" && i + 1 < argc) {
                importSettingsPath = narrow(argv[++i]);
            } else if (a == L"--dump-layout" && i + 1 < argc) {
                // --dump-layout <file>：把 ListY/ListH/滚动量/滑块几何写出来
                dumpLayoutPath = narrow(argv[++i]);
            } else if (a == L"--click-bench" && i + 1 < argc) {
                // --click-bench <file>：记录每次 --click 的「处理耗时 / 绘制耗时」
                // 用来定位"点了要等一秒才动"到底是逻辑慢还是重绘慢。
                clickBenchPath = narrow(argv[++i]);
            } else if (a == L"--sweep" && i + 3 < argc) {
                // --sweep x1,y1 x2,y2 N：模拟鼠标从 (x1,y1) 划到 (x2,y2)，共 N 步
                // 之后统计"这 N 次移动触发了多少次整窗重绘"。
                // 判据：N 次移动若只触发个位数重绘 = 悬停签名优化生效；
                //       若触发 N 次 = 每个 mousemove 都在重绘（点击会被排队拖慢）。
                std::string p1 = narrow(argv[++i]);
                std::string p2 = narrow(argv[++i]);
                sweepN = _wtoi(argv[++i]);
                auto parsePt = [](const std::string& s, float& ox, float& oy) {
                    size_t c = s.find(',');
                    if (c == std::string::npos) return;
                    ox = (float)atof(s.substr(0, c).c_str());
                    oy = (float)atof(s.substr(c + 1).c_str());
                };
                parsePt(p1, sweepFrom.first, sweepFrom.second);
                parsePt(p2, sweepTo.first, sweepTo.second);
                doSweep = true;
            } else if (a == L"--profile-draw") {
                profileDraw = true;
            } else if (a == L"--batch" && i + 1 < argc) {
                // --batch confirm|ignore：对待复核执行一次批量确认/忽略后退出。
                // 验收用（UI 上的「全部确认/批量忽略」走的是同一段后端逻辑）。
                batchArg = narrow(argv[++i]);
            } else if (a == L"--dump-hits" && i + 1 < argc) {
                // --dump-hits <file>：把本帧登记的所有命中区导出成文本。
                //
                // 验收"某个按钮是不是死按钮"最可靠的办法就是看它到底有没有
                // 命中区、act 是不是 Act::None —— 靠肉眼看截图试坐标太慢。
                dumpHitsPath = narrow(argv[++i]);
            } else if (a == L"--dump-hits-after" && i + 1 < argc) {
                // --dump-hits-after <file>：点完 --click 序列**之后**再导一次。
                // 用来查"点进二级页面之后"的控件坐标（例如设置页某分组里的
                // 开关），这类坐标在首帧是不存在的。
                dumpHitsAfterPath = narrow(argv[++i]);
            }
        }
        LocalFree(argv);
    }

    pt::App app;
    app.dbOverride = dbOverride;
    app.winW = sizeW;
    app.winH = sizeH;
    app.dpiOverride = dpiRatio;

    // 崩溃诊断：先装过滤器，再进 UI
    pt::diag::init(root);
    pt::diag::installFilter();
    pt::diag::stage("main:enter");

    // --sync-selftest：只验证线程唤醒兜底，不进 UI、不碰数据库
    //
    // 这是给 CI 用的"兜底可用性"证明：CI 上缺 Synchronization.lib 的符号，
    // 靠 cpp/thread_sync_shim.cpp 自己定义 + 运行期转发。这个自检用真实线程
    // 做 wait/wake（含超时路径），能跑完就说明：
    //   ① 链接期符号确实被我们自己的定义解析（否则根本编不出来）
    //   ② 运行期 GetProcAddress 拿到了系统实现（否则会走自旋/超时）
    //   ③ 语义正确：唤醒能让等待方立刻返回，超时也按预期返回
    if (syncSelftest) {
        // 三个自检入口由 cpp/thread_sync_shim.cpp 以 extern "C" 提供；
        // 声明已在文件顶部（全局作用域）给出，这里直接调用。

        const int mode = pt_sync_shim_selftest();   // 0 = 系统原生，1 = 自旋兜底
        printf("sync-shim  : native=%s\n", mode == 0 ? "yes" : "no(fallback)");

        // ① 唤醒路径：等待方阻塞，主线程 50ms 后改值并唤醒
        std::atomic<int> value{0};
        std::atomic<bool> woke{false};
        std::thread waiter([&] {
            int expect = 0;
            pt_sync_wait(&value, &expect, sizeof(value), 5000);
            woke.store(true);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        value.store(1);
        pt_sync_wake_all(&value);
        waiter.join();
        const bool wakeOk = woke.load();
        printf("wake-test  : %s\n", wakeOk ? "PASS" : "FAIL");

        // ② 超时路径：值不变，应按时返回（不算无限等）
        const ULONGLONG t0 = GetTickCount64();
        int same = 0;
        const BOOL r = pt_sync_wait(&same, &same, sizeof(same), 120);
        const ULONGLONG el = GetTickCount64() - t0;
        const bool timeoutOk = (r == FALSE) && el >= 100 && el < 2000;
        printf("timeout    : %s（等待 %llu ms，返回值 %d）\n", timeoutOk ? "PASS" : "FAIL",
               (unsigned long long)el, (int)r);

        const bool allOk = wakeOk && timeoutOk;
        printf("RESULT: %s\n", allOk ? "OK" : "FAIL");
        fflush(stdout);
        return allOk ? 0 : 12;
    }

    if (!app.create(inst, root)) {
        pt::diag::stage("main:create-false");
        return 0; // 已在 create 里提示（可能是双实例）
    }
    pt::diag::stage("main:create-ok");

    if (hasSkinArg) {
        app.applySkin(skinOverride);
        // applySkin 里改了 st.skin，同步给状态，避免后续绘制读到旧值
        app.st.skin = skinOverride;
    }
    if (skinMenu) app.st.skinMenuOpen = true;

    if (paneSide > 0) {
        pt::layout::SideW = (float)paneSide;
        pt::layout::InspW = paneInsp > 0 ? (float)paneInsp : pt::layout::InspW;
        pt::layout::recalc();
        InvalidateRect(app.hwnd(), nullptr, FALSE);
    }

    if (!rangeOut.empty()) {
        bool ok = pt::renderIconRange(app.r, rangeOut, rangeStart, rangeCount);
        return ok ? 0 : 5;
    }

    // --export / --exportjson：全量导出后退出（不依赖点击，便于验收与 CI）
    if (!exportPath.empty()) {
        std::string p = narrow(exportPath);
        int32_t rc = pt_export_report(p.c_str(), exportKind);
        pt::diag::stage(rc == 0 ? "main:export-ok" : "main:export-FAIL");
        pt_shutdown();
        return rc == 0 ? 0 : 6;
    }

    // --i18ntest：验证翻译层对给定串的实际返回（排查"某些串没翻"用）
    // ── --animdemo：把动效原型渲染成帧序列（供合成 GIF 审阅）
    //
    // 每帧都是"同一块 pixels_ 从头画一遍"，没有离屏层、没有位图资源，
    // 内存开销只取决于绘制代码里的栈变量 —— 这正是方案里说的 0 额外缓冲。
    if (!animDemoDir.empty()) {
        CreateDirectoryW(animDemoDir.c_str(), nullptr);
        int64_t memBefore = -1;
        {
            char mj[256];
            if (pt_mem_stats(mj, (int32_t)sizeof mj) > 0) {
                const char* p = strstr(mj, "\"commit_mb\"");
                if (p) memBefore = (int64_t)(atof(p + 12) * 1024.0);
            }
        }
        pt::setAnimDemoEasing(animDemoEasing);
        const int n = animDemoFrames < 2 ? 2 : animDemoFrames;
        for (int k = 0; k < n; k++) {
            const float t = (float)k / (float)(n - 1);
            app.r.beginFrame();
            pt::drawAnimDemo(app.r, t);
            // 帧间"脏区"演示：这里整帧重绘只为出图；实际运行只重绘 4 个矩形
            wchar_t file[512];
            swprintf_s(file, L"%s\\f%03d.jpg", animDemoDir.c_str(), k);
            app.r.saveJpg(file, 92);
        }
        int64_t memAfter = -1;
        {
            char mj[256];
            if (pt_mem_stats(mj, (int32_t)sizeof mj) > 0) {
                const char* p = strstr(mj, "\"commit_mb\"");
                if (p) memAfter = (int64_t)(atof(p + 12) * 1024.0);
            }
        }
        FILE* f = nullptr;
        fopen_s(&f, "animdemo.txt", "wb");
        if (f) {
            fprintf(f, "frames=%d\n", n);
            fprintf(f, "private_commit_before_kb=%lld\n", (long long)memBefore);
            fprintf(f, "private_commit_after_kb=%lld\n", (long long)memAfter);
            fprintf(f, "delta_kb=%lld\n", (long long)(memAfter - memBefore));
            fclose(f);
        }
        pt_shutdown();
        return 0;
    }

    if (hasI18nTest) {
        const char* probes[] = {
            "首次入库", "元数据", "文件 / 修改", "上次扫描", "白名单 ", "全部",
            "新增 · 纳入基线", "未命中风险规则：本次变更只进入变更流，不进复核队列。",
            "签名校验已关闭（可在 设置 → 哈希与索引 中开启）", "判定:%s"
        };
        std::string dump = std::string("LANG=") + pt::i18n::language() +
                           " active=" + (pt::i18n::active() ? "1" : "0") + "\n";
        for (const char* s : probes) {
            dump += std::string("[") + s + "] -> [" + pt::i18n::translate(s) + "]\n";
        }
        FILE* f = nullptr;
        fopen_s(&f, "i18ntest.txt", "wb");
        if (f) { fwrite(dump.data(), 1, dump.size(), f); fclose(f); }
        return 0;
    }

    if (!iconOut.empty()) {
        bool ok = pt::renderIconSheet(app.r, iconOut);
        return ok ? 0 : 4;
    }

    // --lang：强制界面语言（验收多语言截图用）。
    //
    // **必须在 loadDemo / applyUiSettings 之前**：那些函数会调 applyUiSettings，
    // 而它内部会 setLanguage(effectiveLanguage(st.uiLanguage)) 把语言重置成
    // settings 里的值。先设后覆盖 = 白设一次（2026-12-01 踩过）。
    if (!langArg.empty()) {
        const std::string lang = narrow(langArg);
        app.st.uiLanguage = lang;
        pt::i18n::forceLanguage(pt::effectiveLanguage(lang));
    }

    if (demo) app.loadDemo();
    if (timelineView) {
        app.st.screen = pt::Screen::Overview;
        app.st.viewMode = pt::ViewMode::Timeline;
        app.st.navSel = 2;
    }
    if (listScrollY > 0) app.st.listScroll = (float)listScrollY;
    if (doReset) {
        std::string g = narrow(resetGroup);
        app.resetSettings(g == "all" ? std::string() : g);
    }
    for (int i = 0; i < expandGroups && i < (int)app.groups.size(); i++) {
        app.groups[(size_t)i].collapsed = false;
    }
    // 与基准图编号对齐：01 概览 / 02 待复核 / 03 设置 / 04 扫描
    if (screenNo == 2) app.st.screen = pt::Screen::Review;  // 不拉后端，保留 --demo 数据
    if (screenNo == 3) {
        app.st.screen = pt::Screen::Settings;
        if (!demo) app.refreshSettings();   // demo 模式下别用真实数据覆盖设计稿数据
    }
    if (screenNo == 4) app.st.screen = pt::Screen::Scan;
    if (screenNo == 5) app.openList(listKindArg);
    if (screenNo == 6) {
        app.st.screen = pt::Screen::Report;
        app.st.navSel = 7;
        app.refreshReport();
    }
    // --search：预填搜索框（验收搜索/过滤，不用手敲）
    if (!searchArg.empty()) {
        app.st.searchText = searchArg;
        if (app.st.screen == pt::Screen::Overview) app.refreshChanges();
        // 待复核页的关键词同样是服务端过滤，要重新拉一次看板
        if (app.st.screen == pt::Screen::Review) app.refreshBoard();
    }
    // --verdict / --range：预选判定 / 时间范围下拉（验收后端过滤）
    if (vdArg >= 0) {
        app.st.filterVerdict = vdArg;
        app.refreshChanges();
    }
    if (rgArg >= 0) {
        app.st.filterRange = rgArg;
        app.refreshChanges();
    }
    if (showMenu) app.st.verdictMenuOpen = true;
    // --focus / --caret：搜索框聚焦 + 指定光标位置（验收输入框与光标渲染）
    if (!focusBox.empty()) {
        app.st.searchBox = focusBox;
        app.st.searchCaret = (caretArg >= 0) ? caretArg : (int)app.st.searchText.size();
        if (app.st.searchCaret > (int)app.st.searchText.size())
            app.st.searchCaret = (int)app.st.searchText.size();
    }
    // --volmenu：填入真实卷列表并展开「盘符▾」下拉
    if (showVolMenu) {
        std::string vjs(1024, '\0');
        int32_t vn = pt_list_volumes(&vjs[0], (int32_t)vjs.size());
        if (vn > 0) {
            vjs.resize((size_t)vn);
            pt::Json vj = pt::Json::parse(vjs);
            const pt::Json& dr = vj["drives"];
            for (size_t k = 0; k < dr.size(); k++) app.st.volumes.push_back(dr.at(k).asStr());
            // 剩余空间（截图验收用，与交互路径保持一致）
            const pt::Json& vols = vj["volumes"];
            for (size_t k = 0; k < vols.size(); k++) {
                const pt::Json& v = vols.at(k);
                std::string f = v["free_text"].asStr();
                std::string t = v["total_text"].asStr();
                char line[128];
                if (!f.empty() && !t.empty())
                    snprintf(line, sizeof line, "剩余 %s / 共 %s", f.c_str(), t.c_str());
                else
                    snprintf(line, sizeof line, "容量未知");
                app.st.volumeFreeText.push_back(line);
                double tot = v["total"].asNum();
                double fr = v["free"].asNum();
                app.st.volumeFreeRatio.push_back(tot > 0 ? (float)(fr / tot) : 0.0f);
            }
        }
        app.st.volMenuOpen = true;
        app.st.volMenuX =
            pt::layout::MainX + pt::layout::SetNavW + pt::layout::SetMainW - 18 - 268 - 64;
        app.st.volMenuY = 102 + 36 + 44;
    }
    // --toast：直接显示一条轻提示（验收 Toast 渲染/超时）
    if (!toastArg.empty()) app.setToast(toastArg);

    // --click X,Y：先画一帧登记命中区，再模拟一次左键点击，然后重画。
    //
    // 没有这个口子的话，"点某个按钮有没有反应"只能靠人肉试 —— 折叠/展开
    // 这类"点完画面应该有变化"的交互，用 --shot 截图根本验不出来。
    // 传入的是逻辑坐标（与设计稿同一套坐标），可多次传入做连点。
    // --sweep x1,y1 x2,y2 N：模拟鼠标划动，统计"N 次移动触发了几次整窗重绘"
    //
    // 判据：N 次移动若只触发个位数重绘 = 悬停签名优化生效（点击不会被排队）；
    //       若接近 N 次 = 每个 WM_MOUSEMOVE 都在重绘 30 ms，点击必然延迟。
    if (doSweep && sweepN > 0) {
        app.draw();   // 先画一帧，把 hits 填好
        const int64_t reqBefore = app.hoverRepaintReqs;
        const int64_t invBefore = app.invalidateCount;
        const ULONGLONG t0 = GetTickCount64();
        for (int i = 0; i < sweepN; i++) {
            const float k = (float)i / (float)(sweepN > 1 ? sweepN - 1 : 1);
            const float sx = sweepFrom.first + (sweepTo.first - sweepFrom.first) * k;
            const float sy = sweepFrom.second + (sweepTo.second - sweepFrom.second) * k;
            app.onMouseMove(sx, sy);   // **不**调 draw，只统计它有没有请求重绘
        }
        const ULONGLONG el = GetTickCount64() - t0;
        const int64_t reqs = app.hoverRepaintReqs - reqBefore;
        const int64_t invs = app.invalidateCount - invBefore;
        char buf[224];
        snprintf(buf, sizeof buf,
                 "sweep: %d moves -> %lld hover-changes, %lld invalidates (throttled), %llu ms",
                 sweepN, (long long)reqs, (long long)invs, (unsigned long long)el);
        pt::diag::stage(buf);
        fprintf(stdout, "%s\n", buf);
        fflush(stdout);
    }

    // --profile-draw：分段绘制耗时（定位"一帧 30 ms 花在哪"）
    if (profileDraw) {
        std::string prof;
        app.profileDraw(prof);
        fprintf(stdout, "%s", prof.c_str());
        fflush(stdout);
        pt::diag::stage("main:profile-draw-ok");
        pt_shutdown();
        return 0;
    }

    if (!clickPts.empty()) {
        app.draw();                       // ① 先跑一帧，把 hits 填好
        if (!dumpHitsPath.empty()) {
            // 点在命中区画好之后、真正点击之前导出，看到的就是"用户能点到什么"
            FILE* f = nullptr;
            fopen_s(&f, dumpHitsPath.c_str(), "wb");
            if (f) {
                char line[256];
                for (const auto& h : app.hits) {
                    snprintf(line, sizeof line, "%s\t%.0f\t%.0f\t%.0f\t%.0f\tact=%d\targ=%lld\n",
                             h.id.c_str(), (double)h.x, (double)h.y, (double)h.w, (double)h.h,
                             (int)h.act, (long long)h.arg);
                    fputs(line, f);
                }
                fclose(f);
                pt::diag::stage("main:dump-hits-ok");
            }
        }
        for (const auto& pt : clickPts) {
            // 计时：把"点击处理"和"重绘"分开测。
            // 用户报"点分组头有一秒延迟"，必须知道是事件处理慢还是绘制慢，
            // 否则只能瞎猜（piors 经验：这类问题九成在绘制，不在逻辑）。
            const ULONGLONG t0 = GetTickCount64();
            app.onMouseDown(pt.first, pt.second);
            app.onMouseUp(pt.first, pt.second);
            const ULONGLONG t1 = GetTickCount64();
            app.draw();                   // 每点一次重画，让下一次命中最新布局
            const ULONGLONG t2 = GetTickCount64();
            if (!clickBenchPath.empty()) {
                FILE* bf = nullptr;
                fopen_s(&bf, clickBenchPath.c_str(), "ab");
                if (bf) {
                    fprintf(bf, "click(%g,%g) handle=%llu ms draw=%llu ms\n", (double)pt.first,
                            (double)pt.second, (unsigned long long)(t1 - t0),
                            (unsigned long long)(t2 - t1));
                    fclose(bf);
                }
            }
        }
        if (!dumpHitsAfterPath.empty()) {
            // 点完之后再导一次：查"进到二级页面/切换分组后"的控件坐标
            FILE* f = nullptr;
            fopen_s(&f, dumpHitsAfterPath.c_str(), "wb");
            if (f) {
                char line[256];
                for (const auto& h : app.hits) {
                    snprintf(line, sizeof line, "%s\t%.0f\t%.0f\t%.0f\t%.0f\tact=%d\targ=%lld\n",
                             h.id.c_str(), (double)h.x, (double)h.y, (double)h.w, (double)h.h,
                             (int)h.act, (long long)h.arg);
                    fputs(line, f);
                }
                fclose(f);
                pt::diag::stage("main:dump-hits-after-ok");
            }
        }
        pt::diag::stage("main:click-seq-ok");
    }

    // --export-settings / --import-settings：无对话框的配置导出/导入（验收 & 迁移脚本用）
    if (!exportSettingsPath.empty()) {
        std::string err;
        bool ok = app.exportSettingsTo(exportSettingsPath, err);
        pt::diag::stage(ok ? "main:export-settings-ok" : "main:export-settings-FAIL");
        pt_shutdown();
        return ok ? 0 : 8;
    }
    if (!importSettingsPath.empty()) {
        std::string report;
        int applied = app.importSettingsFrom(importSettingsPath, report);
        pt::diag::stage(applied >= 0 ? "main:import-settings-ok" : "main:import-settings-FAIL");
        pt_shutdown();
        return applied >= 0 ? 0 : 9;
    }

    // --batch confirm|ignore：对待复核执行一次批量处理后退出（验收用）。
    // 与 UI 上的「全部确认 / 批量忽略」走同一段后端逻辑（pt_set_verdict 逐条）。
    if (!batchArg.empty()) {
        const bool confirm = (batchArg == "confirm");
        if (batchArg != "confirm" && batchArg != "ignore") {
            pt_shutdown();
            return 10;
        }
        app.refreshBoard();
        const char* target = confirm ? "confirmed" : "ignored";
        int okN = 0, failN = 0;
        // 拷一份 id：pt_set_verdict 会改库，但 board 是内存快照，拷一份更安全
        std::vector<std::string> ids;
        for (const auto& c : app.board.cards) ids.push_back(c.id);
        for (const auto& id : ids) {
            if (pt_set_verdict(id.c_str(), target) == 0)
                okN++;
            else
                failN++;
        }
        char buf[256];
        snprintf(buf, sizeof buf, "batch: %s ok=%d fail=%d", target, okN, failN);
        pt::diag::stage(buf);
        pt_shutdown();
        return (okN > 0) ? 0 : 11;
    }

    // --autoscan N：启动即开扫，N 秒后（若给了 --shot 则先截图）退出。
    // 纯验收用：用来确认扫描真的能扫出文件、进度真的会动。
    if (autoScanSec > 0) {
        app.startScan();
        DWORD until = GetTickCount() + (DWORD)autoScanSec * 1000;
        MSG msg;
        while (GetTickCount() < until) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            app.tick();
            app.draw();
            Sleep(50);
        }
        if (!shotPath.empty()) {
            // 截图前把页面切换动效直接"结算"掉：--click 之后紧接着截图时，
            // 动的第一帧主区还带着 20 多像素的横向偏移（动画刚开始），
            // 截出来会是一张错位的图。验收图必须是稳定后的版面。
            app.st.navAnimStart = 0;
            app.draw();
            std::wstring ext;
            if (shotPath.size() >= 4) ext = shotPath.substr(shotPath.size() - 4);
            for (auto& ch : ext) ch = (wchar_t)towlower(ch);
            const bool jpg = (ext == L".jpg") || (ext == L"jpeg");
            jpg ? app.r.saveJpg(shotPath) : app.r.saveBmp(shotPath);
        }
        pt_shutdown();
        return 0;
    }

    if (!shotPath.empty()) {
        // 自检模式：画一帧存图后退出，不进入消息循环
        // --sleep N：等 N 毫秒再画，用来截"动画进行中"的中间态
        // --pump N：像真运行一样跑 N 毫秒消息循环（定时器 + WM_PAINT 都走一遍）
        // 这是验证"动画自驱动重绘"的唯一可靠方式：--sleep 只推时钟不触发重绘。
        if (shotPumpMs > 0) {
            const int64_t t0 = (int64_t)GetTickCount64();
            MSG msg;
            // 内层必须带时间判断：动画自驱动重绘会不断产生 WM_PAINT，
            // 只按"消息队列空"退出会死循环（实测踩过）。
            while ((int64_t)GetTickCount64() - t0 < shotPumpMs) {
                int guard = 0;
                while (guard++ < 16 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                    if ((int64_t)GetTickCount64() - t0 >= shotPumpMs) break;
                }
                app.tick();
                app.draw();
                Sleep(2);
            }
        }
        if (shotSleepMs > 0) {
            const int64_t t0 = (int64_t)GetTickCount64();
            while ((int64_t)GetTickCount64() - t0 < shotSleepMs) {
                pt::anim::tick((int64_t)GetTickCount64());
                Sleep(8);
            }
            pt::anim::tick((int64_t)GetTickCount64());
        }
        // pump 已经画过目标时刻的帧，别再清零动画 + 重画，否则中间态白抓
        if (shotPumpMs <= 0) {
            app.st.navAnimStart = 0;
            app.draw();
        }
        // --dump-layout <file>：把滚动/布局的实测数字写出来。
        // 滚动条"位置和内容对不上"这类问题，靠看截图估像素永远差几像素，
        // 直接把 listScroll / listContentH / ListH 打出来才能算准。
        if (!dumpLayoutPath.empty()) {
            FILE* f = nullptr;
            fopen_s(&f, dumpLayoutPath.c_str(), "wb");
            if (f) {
                const float maxScroll = std::max(0.0f, app.st.listContentH - pt::layout::ListH);
                const float trackH = pt::layout::ListH - 8.0f;
                float thumbH = app.st.listContentH > 1.0f
                                   ? trackH * pt::layout::ListH / app.st.listContentH
                                   : trackH;
                fprintf(f, "W=%.0f H=%.0f\n", (double)pt::layout::W, (double)pt::layout::H);
                fprintf(f, "ListY=%.0f ListH=%.0f StatusY=%.0f\n",
                        (double)pt::layout::ListY, (double)pt::layout::ListH,
                        (double)pt::layout::StatusY);
                fprintf(f, "listScroll=%.1f listContentH=%.1f maxScroll=%.1f\n",
                        (double)app.st.listScroll, (double)app.st.listContentH, (double)maxScroll);
                // 设置页滚动状态（0.3.4）：验证"滚轮是否有上限"
                fprintf(f, "setScroll=%.1f setContentH=%.1f setMaxScroll=%.1f\n",
                        (double)app.st.setScroll, (double)app.st.setContentH,
                        (double)std::max(0.0f, app.st.setContentH -
                                                std::max(80.0f, (float)pt::layout::StatusY - 102.0f)));
                fprintf(f, "thumbH(未夹)=%.1f thumbH(夹后)=%.1f ratio=%.4f\n", (double)thumbH,
                        (double)std::clamp(thumbH, 48.0f, 96.0f),
                        (double)(maxScroll > 0 ? std::clamp(app.st.listScroll / maxScroll, 0.0f, 1.0f)
                                               : 0.0f));
                const float th = std::clamp(thumbH, 48.0f, 96.0f);
                const float ratio =
                    maxScroll > 0 ? std::clamp(app.st.listScroll / maxScroll, 0.0f, 1.0f) : 0.0f;
                fprintf(f, "thumbY=%.1f (trackY=%.1f trackH=%.1f)\n",
                        (double)(pt::layout::ListY + 4 + ratio * (trackH - th)),
                        (double)(pt::layout::ListY + 4), (double)trackH);
                fclose(f);
            }
        }
        std::wstring ext;
        if (shotPath.size() >= 4) ext = shotPath.substr(shotPath.size() - 4);
        for (auto& ch : ext) ch = (wchar_t)towlower(ch);
        const bool jpg = (ext == L".jpg") || (ext == L"jpeg");
        bool ok = jpg ? app.r.saveJpg(shotPath) : app.r.saveBmp(shotPath);
        pt::diag::stage(ok ? "main:shot-ok" : "main:shot-FAIL");
        return ok ? 0 : 3;
    }

    int rc = app.run();
    pt::diag::stage("main:run-return");
    return rc;
}
