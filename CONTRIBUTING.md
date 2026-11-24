# 贡献指南 · 盘迹 PanTrace

谢谢你有兴趣参与这个项目。本项目由作者借助 DeepSeek 从零生成，作者自述是编程新手，
代码还有很多不完善的地方。**非常欢迎你以任何形式参与维护与改进。**

## 你可以做什么

- **提 Issue**：报告 bug、提出想法、讨论设计方向，都欢迎
- **提 Pull Request**：修 bug、补测试、做打磨项
- **接管维护**：如果你愿意深度参与，非常欢迎

可以从 `开发进度与完成度总结.md` 的「未完成 / 待办」清单里挑选感兴趣的事项，也可以在 Issue 区提想法。

## 开发环境

- Windows 10/11 x64
- Visual Studio 2022（含「使用 C++ 的桌面开发」）
- Rust 1.75+（`x86_64-pc-windows-msvc`）
- CMake 3.20+、Python 3.8+、Ninja

## 构建

```powershell
# 首次编译 Skia（40–90 分钟，只需一次）
.\scripts\build-skia.ps1

# 已有 skia.lib 时，一键编译出 exe
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia
```

> **重要**：改了 `cpp/*.h`（尤其 `app.h` 的结构体）后**必须删掉 `build/` 全量重编**。
> Ninja 增量构建会漏掉依赖它的旧 `.obj`，导致结构体布局不一致、启动即 `0xC0000005`。

## 提交前自检

```powershell
cd rust
cargo test --lib --release    # 当前 72 passed / 0 failed
cargo clippy --release --lib  # 必须零警告
cd ..
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia
```

## 代码约定

- Rust 侧 FFI 导出（`rust/src/ffi.rs`）与 C++ 声明（`cpp/ffi.h`）**必须同步**，改完核对两侧 `pt_` 名单
- 落盘路径走 `app_paths.rs`，不写 C 盘用户目录（扫描根等用户显式配置除外）
- 新功能要有对应单测；改动要更新 `README.md` / `BUILD.md` / 交接文档

## 关于项目背景

架构、构建、FFI、schema、历史踩坑记录都在：

- `README.md` — 产品特性与快速开始
- `BUILD.md` — 编译、错误对照、线程与锁、踩坑记录
- `云端开发交接手册.md` — 完整架构与开发指南
- `开发进度与完成度总结.md` — 完成度与待办索引
- 各模块源码顶部注释 — 设计意图与历史坑（`rust/src/*.rs`、`cpp/*.cpp`）

本项目以 MIT 协议开源，详见 [LICENSE](LICENSE)。
