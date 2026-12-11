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
- 出安装包另需 **Inno Setup 6**（可选，缺了只出解压包）：
  ```powershell
  winget install --id JRSoftware.InnoSetup -e
  ```

## 构建

```powershell
# 首次编译 Skia（40–90 分钟，只需一次）
.\scripts\build-skia.ps1

# 已有 skia.lib 时，一键编译出 exe
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia
```

> **重要**：改了 `cpp/*.h`（尤其 `app.h` 的结构体）后**必须删掉 `build/` 全量重编**。
> Ninja 增量构建会漏掉依赖它的旧 `.obj`，导致结构体布局不一致、启动即 `0xC0000005`。
> 这个坑在最近一轮里又踩了一次 —— 加两个 `float` 字段就会触发。

## 提交前自检

```powershell
cd rust
cargo test --lib --release    # 当前 85 passed / 0 failed
cargo clippy --release -- -D warnings   # 必须零警告
cd ..
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia   # BUILD OK
.\PanTrace.exe --sync-selftest     # RESULT: OK
```

改了 UI 的话，再跑一遍多屏冒烟（三语言 × 六屏都应 `exit=0`）：

```powershell
foreach ($l in 'zh-CN','zh-TW','en') {
  foreach ($s in '','2','3','4','5','6') {
    $a = @("--shot","t.jpg","--size","1442x932","--lang",$l)
    if ($s -ne '') { $a += @("--screen",$s) }
    $p = Start-Process .\PanTrace.exe -ArgumentList $a -PassThru
    $null = $p.WaitForExit(60000)
    "  $l screen=$s exit=$($p.ExitCode)"
    Stop-Process -Name PanTrace -Force -ErrorAction SilentlyContinue
  }
}
```

## 代码约定

- Rust 侧 FFI 导出（`rust/src/ffi.rs`）与 C++ 声明（`cpp/ffi.h`）**必须同步**，改完核对三处相等：
  `ffi.h` 声明数 = `ffi.rs` 中 `pub extern "C" fn pt_` 数量 = `#[no_mangle]` 属性数量
  （0.3.0 曾因插入新函数时吃掉前一个函数的 `#[no_mangle]` 导致链接期找不到符号）
- 落盘路径走 `app_paths.rs`，不写 C 盘用户目录（扫描根等用户显式配置除外）
- 新功能要有对应单测；改动要更新 `README.md` / `BUILD.md` / 交接文档
- `scripts/package.ps1`、`scripts/wrap_i18n.ps1` **必须保持纯 ASCII**：
  Windows PowerShell 5.1 按 GBK 读 .ps1，中文注释会被截断甚至导致解析失败

### 配色：唯一依据是 `docs/配色规范.md`

**禁止在绘制代码里写裸色值**（`0xFF7CC576`、`SkColorSetARGB(...)` 都不行）。
所有颜色必须走 `Theme` 令牌，通过 `r.t()` 取：

```cpp
// ✗ 错：换皮肤时这个颜色不会变
r.fill(x, y, w, h, 0xFF7CC576, 6);

// ✓ 对
const Theme& t = r.t();
r.fill(x, y, w, h, t.Lime, 6);
```

新增颜色的完整流程：

1. 先在 `docs/配色规范.md` 里定义语义与令牌名
2. `cpp/theme.h` 的 `struct Theme` 加字段
3. `makeLight()` 和 `makeDark()` **各给一个值**（缺任一套 = 暗色下不可读）
4. 深蓝 `makeNavy()` / 暖沙 `makeSand()` 按需覆盖
5. 重跑 `build/extract_theme.py` 刷新文档，确认四套皮肤色值都写进去了

主色调（绿/蓝/青/红/黄/粉/白/黑）可用于大面积与主操作；
辅色调（紫/橙/棕/灰/淡蓝/淡红）只能小面积点缀。详见文档 §1。

状态语义有唯一映射（§12）：成功用 `Lime`、高危用 `Coral`、提醒用 `Amber`、
轻微用 `Blue`。**不要交叉使用** —— `Amber` 被误读为高危是实际发生过的误解。

## 多语言：加一条译文怎么改

翻译是**在渲染层拦截**的，不是逐个改调用点：

```
Renderer::text / textWidth / textEllipsis / textBlock
        └─→ i18n::translate(简体原文) ─→ 查表 ─→ 当前语言
```

所以新增文案时**不用动调用点**，只要往词典里加一条：

| 文案来自哪 | 改哪个文件 |
|---|---|
| C++ 里的字面量（如 `r.text("导出")`） | `scripts/i18n_dict.py` |
| Rust catalog 下发的（设置页标题/说明、判定原因） | `scripts/i18n_dict_backend.py` |

改完重新生成词条表：

```powershell
python scripts\gen_i18n.py          # 会报缺译项；把输出 JSON 的 body 写进 cpp/i18n_table.cpp
python scripts\find_untranslated.py # 列出界面上还会显示中文的位置
```

`cpp/i18n_table.cpp` 是**自动生成**的，不要手改。

繁体优先查词条，没收录的走逐字简→繁映射兜底；英文没收录时原样显示中文（不会变空白）。

## 动效：调时长/缓动改哪里

所有参数集中在 `cpp/anim.h` 顶部，改一处即全局生效：

```cpp
constexpr int kHoverMs = 120;      // hover 变色
constexpr int kRippleMs = 350;     // 点击 ripple
constexpr float kRippleR = 62.0f;  // ripple 半径
constexpr int kRowMs = 250;        // 行展开
constexpr int kRollMs = 430;       // KPI 数字滚动
constexpr int kToastMs = 220;      // Toast 进出
constexpr int kNavMs = 200;        // 侧栏指示条滑动
```

**两个必须遵守的约束**（这是能守住 1 MB 内存预算的原因）：

1. **不要引入 `saveLayer` / 离屏缓冲** —— 一块全屏缓冲就是 5.13 MB，预算直接翻五倍
2. **帧路径里不要分配** —— 动画池是 64 槽静态数组，满了复用最老的，不要在 `draw()` 里 `new`/`push_back`

渲染出来的中间态可以用 `--animdemo <目录> --frames N --easing quint` 逐帧导出，
再 `python scripts\make_anim_gif.py` 合成 GIF 看效果。

## 关于项目背景

架构、构建、FFI、schema、历史踩坑记录都在：

- `README.md` — 产品特性与快速开始
- `BUILD.md` — 编译、错误对照、线程与锁、踩坑记录
- `云端开发交接手册.md` — 完整架构与开发指南
- `开发进度与完成度总结.md` — 完成度与待办索引
- 各模块源码顶部注释 — 设计意图与历史坑（`rust/src/*.rs`、`cpp/*.cpp`）

本项目以 MIT 协议开源，详见 [LICENSE](LICENSE)。
