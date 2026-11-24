#include "diag.h"

#include <cstdio>

namespace pt {
namespace diag {

static std::wstring g_path;
static char g_stage[128] = "boot";
static LONG g_filterInstalled = 0;

static void append(const char* line) {
    if (g_path.empty() || !line) return;
    HANDLE h = CreateFileW(g_path.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, line, (DWORD)lstrlenA(line), &written, nullptr);
    WriteFile(h, "\r\n", 2, &written, nullptr);
    CloseHandle(h);
}

void init(const std::wstring& root) {
    std::wstring dir = root + L"\\log";
    CreateDirectoryW(dir.c_str(), nullptr);
    g_path = dir + L"\\diag.log";
    append("---- session start ----");
}

void stage(const char* name) {
    if (!name) return;
    lstrcpynA(g_stage, name, (int)sizeof(g_stage));
    append(name);
}

const char* lastStage() { return g_stage; }

static LONG WINAPI filter(EXCEPTION_POINTERS* ep) {
    char buf[512];
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;

    // 模块归属（判断崩在 PanTrace.exe 还是 skia / dwrite 里）
    HMODULE mod = nullptr;
    wchar_t modPath[MAX_PATH] = L"?";
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)addr, &mod) && mod) {
        GetModuleFileNameW(mod, modPath, MAX_PATH);
    }

    wsprintfA(buf, "CRASH code=0x%08X addr=%p stage=%s", code, addr, g_stage);
    append(buf);

    char narrow[MAX_PATH * 3] = {0};
    WideCharToMultiByte(CP_UTF8, 0, modPath, -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
    append(narrow);

    return EXCEPTION_EXECUTE_HANDLER;  // 交给默认处理器（仍会弹 WER）
}

void installFilter() {
    if (InterlockedExchange(&g_filterInstalled, 1) == 0) {
        SetUnhandledExceptionFilter(filter);
    }
}

}  // namespace diag
}  // namespace pt
