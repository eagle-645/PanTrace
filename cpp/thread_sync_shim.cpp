// 线程唤醒 API 的链接兜底（WaitOnAddress / WakeByAddressSingle / WakeByAddressAll）
//
// ════════════════════════════════════════════════════════════════════
// 为什么需要这个文件
// ════════════════════════════════════════════════════════════════════
//
// Rust 标准库的线程同步（`std::sync::mpmc`、`OnceLock`、`Condvar` 等）在
// Windows 上通过 **WaitOnAddress / WakeByAddressSingle / WakeByAddressAll**
// 实现。这三个是 Win8+ 的 ApiSetSync 接口，Rust 以 `dllimport` 方式引用它们，
// 目标文件里表现为外部符号：
//
//     __imp_WaitOnAddress
//     __imp_WakeByAddressSingle
//     __imp_WakeByAddressAll
//
// 问题在于：**这三个符号由哪个 import lib 提供，随 Windows SDK 版本变化**。
//
//   实测（2026-11-26/27）：
//     SDK 10.0.26100（开发机）    ntdll.lib / mincore.lib / OneCore*.lib /
//                                 Synchronization.lib / vertdll.lib 都含
//                                 → 不显式链接也能过
//     SDK 10.0.22621（GitHub
//     windows-2022 runner）       显式链 Synchronization.lib 之后
//                                 **仍然报 LNK2019 ×3**
//                                 → 该 lib 里没有这三个符号（或只是空壳）
//
// 前几轮的修法都是"猜一个正确的 lib 名"（Synchronization / mincore /
// DEFAULTLIB 参数），但库名本身是版本相关的，猜不中就一直红。
//
// ════════════════════════════════════════════════════════════════════
// 这里怎么解决
// ════════════════════════════════════════════════════════════════════
//
// 与其找库，不如**自己把这三个符号定义出来**。
//
// MSVC 把 `dllimport` 函数调用编译成 `call [__imp_Xxx]` —— 也就是说
// `__imp_Xxx` 只是一个"函数指针变量"，链接器要的是**这个变量有定义**，
// 并不关心它指向谁。所以我们定义三个同名变量，初始值指向自己的转发函数；
// 转发函数在运行时用 GetProcAddress 拿到系统真实地址（Win8+ 必然存在），
// 只在极端情况下（XP/未加固系统）才退化成自旋等待。
//
// 这样：
//   · 链接期完全不依赖任何 SDK import lib → 任何 SDK / VS 版本都能过
//   · 运行期走系统原生实现，语义与 Rust 期望的完全一致
//   · 系统库存在时零额外开销（只有一次 GetProcAddress，懒加载）
//
// 注意：MSVC 不保留 `__imp_` 前缀，定义同名变量是合法的；链接器优先使用
// 显式对象里的强定义，不会再去 archive 里取同名导入符号，因此不存在
// "重复定义"风险（即使某个 SDK 的 lib 恰好在场也没关系）。
//
// ════════════════════════════════════════════════════════════════════

#include <windows.h>

#include <atomic>
#include <cstddef>

namespace {

// ── 真实 API 的函数指针类型（Win8+ ApiSetSync 的函数签名） ──
//
// WaitOnAddress: 等待 *Address 的值不再等于 CompareAddress（或超时）
//   返回 TRUE = 被唤醒 / 值已变；FALSE = 超时
using PfnWaitOnAddress = BOOL(WINAPI*)(volatile void* address, void* compareAddress,
                                       size_t addressSize, DWORD dwMilliseconds);
using PfnWakeByAddressSingle = void(WINAPI*)(void* address);
using PfnWakeByAddressAll = void(WINAPI*)(void* address);

std::atomic<PfnWaitOnAddress> g_realWait{nullptr};
std::atomic<PfnWakeByAddressSingle> g_realWakeOne{nullptr};
std::atomic<PfnWakeByAddressAll> g_realWakeAll{nullptr};
std::atomic<bool> g_resolved{false};
// 是否成功拿到系统原生实现（用于自检输出；false 表示在用自旋兜底）
std::atomic<bool> g_nativeAvailable{false};

/// 懒解析：把三个函数地址从 kernelbase / ntdll 里取出来。
/// 用 `compare_exchange` 保证多线程下只解析一次。
void resolveOnce() {
    bool expected = false;
    if (!g_resolved.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        // 已经在解析或解析完了；等它完成，避免其它线程拿到半初始化状态
        while (!g_nativeAvailable.load(std::memory_order_acquire) &&
               g_resolved.load(std::memory_order_acquire) &&
               g_realWait.load(std::memory_order_acquire) == nullptr) {
            ::Sleep(0);
        }
        return;
    }

    // kernelbase.dll 是这些 API 的实际宿主（Win8+ 都有）；
    // 老系统上它们可能直接在 ntdll 里，所以两个都试。
    const wchar_t* mods[] = {L"kernelbase.dll", L"ntdll.dll"};
    for (const wchar_t* m : mods) {
        HMODULE h = ::GetModuleHandleW(m);
        if (!h) h = ::LoadLibraryW(m);
        if (!h) continue;
        auto w = reinterpret_cast<PfnWaitOnAddress>(::GetProcAddress(h, "WaitOnAddress"));
        auto s = reinterpret_cast<PfnWakeByAddressSingle>(
            ::GetProcAddress(h, "WakeByAddressSingle"));
        auto a = reinterpret_cast<PfnWakeByAddressAll>(::GetProcAddress(h, "WakeByAddressAll"));
        if (w && s && a) {
            g_realWait.store(w, std::memory_order_release);
            g_realWakeOne.store(s, std::memory_order_release);
            g_realWakeAll.store(a, std::memory_order_release);
            g_nativeAvailable.store(true, std::memory_order_release);
            return;
        }
    }
    // 拿不到（理论上只会在远古系统上发生）→ 保持 nullptr，走自旋兜底
}

/// 自旋兜底：语义等价于 WaitOnAddress，但会空转占 CPU。
/// 只在前面的 GetProcAddress 全部失败时才会用到。
BOOL fallbackWait(volatile void* address, void* compareAddress, size_t addressSize,
                  DWORD dwMilliseconds) {
    const ULONGLONG deadline = dwMilliseconds == INFINITE
                                   ? ~0ull
                                   : ::GetTickCount64() + (ULONGLONG)dwMilliseconds;
    for (;;) {
        // 按 1/2/4/8 字节宽度比较（与 WaitOnAddress 的 addressSize 语义一致）
        bool same = false;
        switch (addressSize) {
            case 1: same = *static_cast<volatile unsigned char*>(address) ==
                           *static_cast<unsigned char*>(compareAddress); break;
            case 2: same = *static_cast<volatile unsigned short*>(address) ==
                           *static_cast<unsigned short*>(compareAddress); break;
            case 4: same = *static_cast<volatile unsigned long*>(address) ==
                           *static_cast<unsigned long*>(compareAddress); break;
            case 8: same = *static_cast<volatile unsigned long long*>(address) ==
                           *static_cast<unsigned long long*>(compareAddress); break;
            default: same = false; break;
        }
        if (!same) return TRUE;   // 值已经变了，等价于"被唤醒"
        if (::GetTickCount64() >= deadline) return FALSE;   // 超时
        ::Sleep(1);
    }
}

// ── 三个转发函数（真正的对外入口） ──

BOOL WINAPI shimWaitOnAddress(volatile void* address, void* compareAddress, size_t addressSize,
                              DWORD dwMilliseconds) {
    resolveOnce();
    PfnWaitOnAddress f = g_realWait.load(std::memory_order_acquire);
    if (f) return f(address, compareAddress, addressSize, dwMilliseconds);
    return fallbackWait(address, compareAddress, addressSize, dwMilliseconds);
}

void WINAPI shimWakeByAddressSingle(void* address) {
    resolveOnce();
    PfnWakeByAddressSingle f = g_realWakeOne.load(std::memory_order_acquire);
    if (f) {
        f(address);
        return;
    }
    // 自旋兜底：没有真实唤醒能力，靠 fallbackWait 的轮询超时退出
}

void WINAPI shimWakeByAddressAll(void* address) {
    resolveOnce();
    PfnWakeByAddressAll f = g_realWakeAll.load(std::memory_order_acquire);
    if (f) {
        f(address);
        return;
    }
}

}  // namespace

// ════════════════════════════════════════════════════════════════════
// 对外暴露的 `__imp_*` 变量
//
// Rust 的静态库引用的是这三个带 `__imp_` 前缀的符号。我们在这里给出**定义**
// （类型是函数指针变量），链接器就能解析，不必去任何 import lib 里找。
// 变量被初始化成指向上面的转发函数，所以运行时行为完全正常。
// ════════════════════════════════════════════════════════════════════

extern "C" {

// 注意：不要加 `static`/`__declspec(selectany)` —— 这里就是要一份强定义。
__declspec(dllexport) void* __imp_WaitOnAddress = reinterpret_cast<void*>(&shimWaitOnAddress);
__declspec(dllexport) void* __imp_WakeByAddressSingle =
    reinterpret_cast<void*>(&shimWakeByAddressSingle);
__declspec(dllexport) void* __imp_WakeByAddressAll =
    reinterpret_cast<void*>(&shimWakeByAddressAll);

/// 自检入口：返回 0 = 用的是系统原生 API；1 = 退化到了自旋兜底。
/// `cpp/main.cpp` 的 `--sync-selftest` 调它，用来证明兜底确实生效且能工作。
int pt_sync_shim_selftest() {
    // 触发一次解析
    int probe = 0;
    shimWaitOnAddress(&probe, &probe, sizeof probe, 0);   // 0ms：立即超时
    return g_nativeAvailable.load(std::memory_order_acquire) ? 0 : 1;
}

/// 供 `--sync-selftest` 直接调用，等价于 Rust 侧看到的 `WaitOnAddress`。
BOOL WINAPI pt_sync_wait(volatile void* address, void* compareAddress, size_t addressSize,
                         DWORD dwMilliseconds) {
    return shimWaitOnAddress(address, compareAddress, addressSize, dwMilliseconds);
}

/// 等价于 `WakeByAddressAll`。
void WINAPI pt_sync_wake_all(void* address) { shimWakeByAddressAll(address); }

}  // extern "C"
