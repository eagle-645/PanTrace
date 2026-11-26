cmake_minimum_required(VERSION 3.20)
# 项目版本与 rust/Cargo.toml 保持一致（当前 0.1.0）。
project(PanTrace VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ────────────────────────────────────────────────
# 输出目录 = 软件根（便携式，exe/config/data/log 同层）
# 规范 1：不许 bin/ dist/ build/ 这类中间层级
# ────────────────────────────────────────────────
set(PT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PT_ROOT}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${PT_ROOT}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PT_ROOT}")

# ────────────────────────────────────────────────
# Skia 定位（按优先级：CMake 变量 → 环境变量 → third_party → vcpkg）
# ────────────────────────────────────────────────
set(SKIA_ROOT "" CACHE PATH "Skia 根目录（含 include/ 与 out/Release/skia.lib）")

if(NOT SKIA_ROOT)
  if(DEFINED ENV{SKIA_ROOT})
    set(SKIA_ROOT "$ENV{SKIA_ROOT}")
  elseif(EXISTS "${PT_ROOT}/third_party/skia/include/core/SkCanvas.h")
    set(SKIA_ROOT "${PT_ROOT}/third_party/skia")
  endif()
endif()

if(NOT SKIA_ROOT)
  message(FATAL_ERROR
    "找不到 Skia。\n"
    "请任选其一：\n"
    "  1) 设置环境变量 SKIA_ROOT 指向 skia 仓库根目录（需先按 scripts/build-skia.ps1 编译）\n"
    "  2) 把 skia 放到 ${PT_ROOT}/third_party/skia\n"
    "  3) cmake -DSKIA_ROOT=D:/path/to/skia ..")
endif()

message(STATUS "Skia root: ${SKIA_ROOT}")

# 找 skia.lib
file(GLOB SKIA_LIB_CANDIDATES
  "${SKIA_ROOT}/out/Release/skia.lib"
  "${SKIA_ROOT}/out/Release/x64/skia.lib"
  "${SKIA_ROOT}/out/Static/skia.lib"
)
list(LENGTH SKIA_LIB_CANDIDATES _n)
if(_n EQUAL 0)
  message(FATAL_ERROR "在 ${SKIA_ROOT}/out/ 下找不到 skia.lib，请先编译 Skia（scripts/build-skia.ps1）")
endif()
list(GET SKIA_LIB_CANDIDATES 0 SKIA_LIB)
message(STATUS "Skia lib: ${SKIA_LIB}")

# ────────────────────────────────────────────────
# Rust 静态库
# ────────────────────────────────────────────────
set(RUST_LIB "${PT_ROOT}/rust/target/release/pantrace_core.lib")
if(NOT EXISTS "${RUST_LIB}")
  message(WARNING "未找到 ${RUST_LIB}，请先执行：cd rust && cargo build --release")
endif()

# ────────────────────────────────────────────────
# 源文件
# ────────────────────────────────────────────────
set(PT_SOURCES
  cpp/main.cpp
  cpp/app.cpp
  cpp/ui.cpp
  cpp/screen_overview.cpp
  cpp/screen_review.cpp
  cpp/screen_settings.cpp
  cpp/screen_scan.cpp
  # 屏 05 列表页（监控名单 / 判定规则 / 归档 / 索引库）
  cpp/screen_list.cpp
  # 屏 06 统计报表
  cpp/screen_report.cpp
  # Skia 关掉 libpng 后，DirectWrite 的 PNG 位图字形度量仍会引用
  # SkPngDecoder::Decode / SkPngEncoder::Encode，这里补空实现，避免 LNK2019
  cpp/skia_codec_stub.cpp
  # 崩溃诊断（log\diag.log）
  cpp/diag.cpp
  # 图标码位自检（--iconcheck）
  cpp/icon_check.cpp
  cpp/icon_range.cpp
  cpp/version.rc
)

add_executable(PanTrace WIN32 ${PT_SOURCES})

target_include_directories(PanTrace PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/cpp"
  "${SKIA_ROOT}"
)

target_compile_options(PanTrace PRIVATE
  /utf-8          # 源码含中文，必须
  /EHsc           # ★ Rust 的 catch_unwind 依赖 SEH；不开会静默失效
  /W3
  /permissive-
  $<$<CONFIG:Release>:/O2>
  $<$<CONFIG:Release>:/Gy>
)

target_compile_definitions(PanTrace PRIVATE
  UNICODE _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _CRT_SECURE_NO_WARNINGS
)

# 静态 CRT（与 Skia 的 /MT 一致，否则链接冲突）
set_property(TARGET PanTrace PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

target_link_libraries(PanTrace PRIVATE
  "${SKIA_LIB}"
  "${RUST_LIB}"
  dwrite d2d1 d3d11 dxgi dwmapi uxtheme
  user32 gdi32 shell32 ole32 oleaut32 uuid
  ws2_32 userenv bcrypt ntdll advapi32
  shlwapi comdlg32 wintrust crypt32
  # psapi：reclaim::empty_working_set() 用到 EmptyWorkingSet（扫描结束/手动回收时清工作集）
  psapi
  # Synchronization：Rust std 的线程 park/unpark 用到 WaitOnAddress /
  # WakeByAddressSingle / WakeByAddressAll（Win8+ 的 ApiSetSync）。
  #
  # 这三个符号在部分 Windows SDK / 链接配置下**不会**被 kernel32.lib 转发出来，
  # 表现为：
  #   LNK2019: unresolved external symbol __imp_WakeByAddressSingle
  #   LNK2019: unresolved external symbol __imp_WaitOnAddress
  # 本机（SDK 10.0.26100）能过、GitHub Actions 的 windows-2022（SDK 10.0.22621）
  # 就报上面三条 —— 2026-11-26 首次 CI 的第二个坑。
  # 显式链接 Synchronization.lib 后两边都能解析（该 lib 自 Win8.1 SDK 起一直存在）。
  Synchronization
)

if(MSVC)
  target_link_options(PanTrace PRIVATE
    $<$<CONFIG:Release>:/OPT:REF>
    $<$<CONFIG:Release>:/OPT:ICF>
  )
endif()

# ────────────────────────────────────────────────
# config.json 已经在软件根（源目录就是输出目录），无需拷贝。
# 之前那版 POST_BUILD 把文件拷给自己，属于无效操作，已删除。
# ────────────────────────────────────────────────

message(STATUS "输出目录（软件根）: ${PT_ROOT}")
