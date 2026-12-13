# 盘迹 PanTrace · v0.4.0

> Windows 文件变更监控工具 · 单进程 · C++ Skia 软件光栅 + Rust 后端 · 零网络请求
> **完全开源（MIT）**，欢迎贡献。

---

## 写在前面

> 这个项目完全为 deepseek 生成，个人纯小白。因为 win 系统几乎所有程序都会把缓存等等写入 C 盘，我的愿景是这个程序可以实现原生启动，运行内存极低，并且实现监控 C 盘的文件写入，能留痕。程序卸载删除不干净，盘迹可以查到残留在哪，助力用户控制 C 盘的容量，因为个人是完全小白，说实话目前的状态我是不满意度，我也在微调，如果有大佬帮忙维护开发那就太棒了。

如果你也被 C 盘膨胀、卸载残留这些问题困扰，这个工具就是为你做的。
代码由 AI 生成，目前还有很多不完善的地方，我也在一点点微调。欢迎任何形式的贡献 —— 提 Issue、提 PR，或者直接接管维护，我都非常欢迎。

---

![变更概览](docs/01-overview.jpg)

---

## 它做什么

盘迹在软件根目录旁建一个 SQLite 索引，记录"哪些文件在什么时候发生过什么变化"。
它不上传任何数据，不弹广告，不依赖 .NET / Electron / WebView2，
双击即用，卸载 = 删目录。

**当前默认扫描范围是 5 个常用目录**（桌面 / 文档 / 下载 / 图片 / Temp）——
这是绝大多数真实变更发生的地方。实测约 378 条、首轮 2 秒、库仅 0.28 MB。
需要整盘监控时，在设置页把「扫描根」改成 `C:\` 即可。

![设置](docs/03-settings.jpg)

---

## 特性

- **原生启动、极低占用**：空闲私有提交约 **9.9 MB**（任务管理器「内存」列约 4.0 MB），
  扫描峰值约 **48.9 MB**；扫描结束自动 `EmptyWorkingSet` 把物理页还给系统
- **监控驱动更新**：`ReadDirectoryChangesW` 递归监听，文件一变就自动排一次扫描
  （3 秒静默窗口 + 5 秒最小间隔防抖）；缓冲区溢出会立即安排重扫，不静默漏变化
- **定时自动扫描**：按 `scan.interval_sec` 周期触发；基线为空时启动即扫
- **流式差异**：按 `path` 双指针归并，内存与文件数解耦；分块落库让 34 万条变更的峰值从 254 MB 降到 48.9 MB
- **风险判定**：规则表 + 黑名单（`*` 通配）+ 高危扩展名 + 可选 Authenticode 验签；
  首轮建基线不产生告警（避免把整个 C 盘当"新增"）
- **规则测试器**（0.3.0）：判定规则页「测试」按钮，填一个路径立刻看到它会命中哪些规则、
  最终判成什么等级。写规则不用再靠猜
- **内容差异预览**（0.3.0）：检查器里逐行对比修改前后内容，绿色增行 / 红色删行、带行号；
  五类状态各有明确文案（无历史版本 / 二进制 / 文件过大 / 内容未变 / 已删除）
- **文本快照**（0.3.0）：只对代码/配置/文档等文本文件保留历史内容，SHA-256 内容寻址天然去重，
  单文件 8 MB / 总量默认 50 MB 上限，超限按最旧自动清理
- **多格式导出**（0.3.0）：CSV / JSON / **HTML 报告**（带样式，可直接发人看）/ **Markdown**
- **待复核工作流**：卡片可选中、批量确认 / 批量忽略、按风险或时间排序、配额与滚动
- **判定学习**：同一模式被人工复核 3 次后沉淀为规则；已复核条目自动归档（不删记录）
- **数据保留**：`data.retention_days` 清理历史与墓碑，`data.max_db_mb` 限制索引库体积
- **哈希策略**：关闭 / 仅变化文件 / 全量；大文件首尾采样；`hash.keep_days` 到期重算
- **多盘 / 多路径**：扫描根支持多行配置；盘符下拉显示剩余空间，快满时标红
- **界面字体可换**：默认跟随系统（微软雅黑 UI），设置里可从 DirectWrite 枚举的
  系统字体中选择；选了不含中文的字体也**逐字回退**，不会出现方框
- **多语言**：设置 → 基础设置 → 「语言」，可选跟随系统 / 简体 / 繁体 / English，
  切换**即时生效**（无需重启）。词条覆盖 ① C++ 界面文案 ② Rust 下发的设置项标题/说明
  ③ 后端判定原因；繁体另有逐字简→繁兜底，英文未命中时原样显示中文而不是空白。
  英文界面默认用 **Segoe UI**（拉丁字形更准），中文逐字回退雅黑
- **统计报表**：KPI（含环比）、7 / 14 / 30 天可切的堆叠趋势、判定分布环形图、
  热点目录 / 文件类型（可点跳转筛选）、索引与存储
- **常驻托盘**：点 ✕ 收到系统托盘，后台监控不停；右键可扫描/取消/退出，
  Ctrl+Q 直接退出
- **拖放定位**：把文件拖进窗口，直接定位到它的变更记录
- **键盘可达**：Tab / Shift+Tab 遍历控件，Enter 激活；焦点环双色描边
- **5 套皮肤**：明亮 / 暗黑 / 深蓝 / 暖沙 / 跟随系统（设置 → 基础设置 → 主题）
- **开机自启**：设置里一键开关，写 `HKCU\...\CurrentVersion\Run`（免 UAC，卸载可清）
- **扫描排除列表**（0.3.0）：`scan.exclude` 排除 node_modules、编译中间产物等噪音目录
- **搜索历史**（0.3.0）：搜索框按回车记录，最近 10 条持久化在 `ui-state.json`
- **跟随系统高对比度**：系统开启时自动加强分隔线与次要文字对比度
- **交互动效**：hover 渐变 120 ms、点击 ripple 350 ms、KPI 数字滚动 430 ms、Toast 220 ms、
  侧栏指示条滑动 200 ms（ease-out cubic）。实现是固定大小动画池 + 脏区表，
  **不引入任何全屏缓冲**：实测连渲 40 帧，私有提交增量 0；设置里可整体关闭
- **portable 部署**：解压得到一个 `PanTrace\` 文件夹，内含 `exe` / `config.json` / `data\` / `log\`，零网络请求

![待复核](docs/02-review.jpg)

报表页展示 KPI 环比、可切换的堆叠趋势（7 / 14 / 30 天）、判定分布环形图、
热点目录与索引占用，全部来自本地真实查询：

![统计报表](docs/04-report.jpg)

---

## 下载与安装

Actions 每次构建会产出**两种发布物**，内容一致，按使用习惯二选一：

| 产物 | 类型 | 适合谁 | 行为 |
|---|---|---|---|
| `PanTrace-<版本>-setup.exe` | **单文件安装程序** | 想正常"安装"的用户 | 双击运行 → 选目录 → 开始菜单/桌面快捷方式；卸载走系统「应用和功能」 |
| `PanTrace-<版本>-portable.zip` | **解压即用（多文件）** | 想放 U 盘、不想动系统的用户 | 解压出一个 `PanTrace\` 文件夹 → 进去双击 `PanTrace.exe`；不写注册表 |

两者解压/安装后的目录结构一样（**便携版 zip 内只有一层 `PanTrace\` 目录**，不会把文件散一地）：

```
PanTrace\
├── PanTrace.exe
├── config.json
├── README.md
├── LICENSE
├── data\      ← 索引库（首次启动自动创建）
└── log\       ← 运行日志
```

> 安装版默认装到 `%LOCALAPPDATA%\Programs\PanTrace`（免 UAC，普通用户可装）。
> **卸载会保留 `data\index.db`** —— 索引库属于用户资产，不随卸载删除。
> 便携版不附带 `fonts\`（48 MB 子集字体）；界面默认用系统字体，需要像素级
> 对齐设计稿时自己跑 `python scripts\fetch_assets.py --fonts`。

自己出包（本地）：

```powershell
.\scripts\build.ps1            # 先编出 PanTrace.exe
.\scripts\package.ps1          # 同时产出 setup.exe 与 portable.zip（并复制进 release\）
# 只要解压版（没装 Inno Setup 时）：
.\scripts\package.ps1 -Only portable
```

版本号只有一个来源：`rust/Cargo.toml` 的 `version`，改它就行，产物名和安装包属性都会跟着变。

---

## 快速开始

1. 下载上面任一产物：安装版双击安装，便携版解压
2. 双击 `PanTrace.exe` —— 首次启动会自动建立基线，几秒内完成
3. 左侧是导航；顶栏「立即扫描」可手动触发；设置页可改扫描根、哈希、保留策略
4. **监控哪些目录由你决定**：设置 → 扫描与频率 → 扫描根，一行一个目录。
   点「浏览…」追加一个目录、`Ctrl+Enter` 手动换行、文本框可直接编辑；
   左侧边栏顶部那块显示的就是当前真实范围，点它会直接跳到这一项。
5. 想把范围扩大到整个 C 盘：扫描根里填 `C:\`（或用「盘符…」追加）

> 想恢复默认的小范围？把扫描根清空即可，程序会自动用 catalog 里的 5 个常用目录。

---

## 架构

```
┌──────────────────── 单个进程 ────────────────────┐
│  C++ 主线程                                      │
│   ├─ Win32 窗口 / 消息循环                       │
│   ├─ Skia（静态链接，CPU 光栅）绘制全部 UI       │
│   ├─ DirectWrite 字体                            │
│   └─ 命中测试 → FFI → 重绘                       │
│              │ extern "C"（48 个导出，三处零差异）│
│  Rust 静态库 ▼                                   │
│   ├─ 扫描 / 调度 / 监控 / 流式 diff              │
│   ├─ 哈希 / 规则判定 / 判定学习 / 自动归档       │
│   ├─ SQLite（rusqlite bundled, WAL + 索引）      │
│   └─ 数据保留 / 内存回收 / 崩溃诊断              │
└──────────────────────────────────────────────────┘
```

**为什么 C++ + Rust**：Skia / DirectWrite / Win32 都是 C++ 血缘，零绑定成本；
后端要处理不可信路径与哈希，Rust 的内存安全是硬优势。两者同进程，无 IPC、无序列化开销。

---

## 构建

### 前置

| 组件 | 版本 | 说明 |
|---|---|---|
| Visual Studio 2022 | 含「使用 C++ 的桌面开发」 | cl.exe / link.exe / Windows SDK |
| Windows SDK | 10.0.19041+ | DirectWrite、Shell COM |
| Rust | 1.75+（`x86_64-pc-windows-msvc`） | 后端 staticlib |
| Python | 3.8+ | 仅编 Skia 时脚本需要 |
| CMake | 3.20+ | |
| Ninja | 任意 | VS 自带即可 |

### 步骤

```powershell
# 1) 首次编译 Skia（40–90 分钟，只需一次）
.\scripts\build-skia.ps1

# 2) Rust 后端 + CMake 一键链接出 exe（已有 skia.lib 时）
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia
```

> **重要**：改了 `cpp/*.h`（尤其 `app.h` 的结构体）后**必须删掉 `build/` 全量重编**。
> Ninja 增量构建会漏掉依赖它的旧 `.obj`，导致结构体布局不一致、启动即 `0xC0000005`。

### 界面字体

**默认跟随系统**（Windows 中文界面为「微软雅黑 UI」），不需要任何额外字体文件。
想换字体：设置 → 主题与界面 → **界面字体**，下拉列表来自系统已安装字体（DirectWrite 枚举），
点一下立刻生效、自动保存。

- 选了不含中文的字体（如 `Microsoft Yi Baiti`、`Consolas`）也没关系：
  中文会**逐字回退**到微软雅黑，不会变成方框。
- 顶部固定的「（系统默认）」行可以随时切回跟随系统，右侧会显示实际生效的字体名。
- 旧版本会优先加载 `fonts/` 里的思源黑体；现在内置字体只作为**系统字体全都取不到**
  时的最后兜底，`fonts/` 不放东西完全正常。
- 想像素级对齐设计稿仍可 `python scripts\fetch_assets.py --fonts` 拉 Noto Sans CJK，
  然后在设置里选 `Noto Sans CJK SC`。
- **不要手动把全字库塞进 `fonts/`**（各 16 MB）——仓库不收，且没必要。

---

## GitHub Actions

推送到 `main` 或手动触发 `workflow_dispatch` 即自动编译。两个 job 并行跑：

| Job | 内容 | 耗时 |
|---|---|---|
| **Rust 后端** | `cargo clippy -- -D warnings` + 全部单测 + 构建静态库 | 3~5 分钟 |
| **Windows 完整构建** | Skia → Rust 静态库 → C++ → `PanTrace.exe` → 安装包 + 解压包 | 首次 40~90 分钟，缓存命中后约 5 分钟 |

Skia 从 **GitHub 上游**拉取（`github.com/google/skia`，分支 `chrome/m130`）——
GitHub Runner 解析不了 `gitee.com`，所以 CI 必须走上游；本地大陆环境反过来，
脚本会自动按环境选镜像，也可以 `-SkiaRepo` 手动指定。

**下载方式有两条**：

1. **Releases 页**（推荐，两个文件都能单独点开下载）
   → 打标签推送即自动发布：

   ```powershell
   git tag v0.4.0            # 版本号与 rust/Cargo.toml 保持一致
   git push origin v0.4.0
   ```

   也可在 Actions 里手动触发并勾选 `make_release`。

   | 附件 | 类型 | 用法 |
   |---|---|---|
   | `PanTrace-<版本>-setup.exe` | 单文件安装程序 | 双击安装 → 开始菜单 + 桌面快捷方式；卸载走「应用和功能」 |
   | `PanTrace-<版本>-portable.zip` | 解压即用（多文件） | 解压出一个 `PanTrace\` 文件夹，进去双击 `PanTrace.exe`；不写注册表 |

2. **Actions → 对应 run → 页面底部 Artifacts**，这里有**两个独立下载项**：

   - `PanTrace-setup` → 下载直接得到 `.exe`（不再套一层 zip）
   - `PanTrace-portable` → 下载直接得到便携版 `.zip`

   > 旧版是单个 `PanTrace-packages`（里面装着两个文件，下载后要再解一次）。
   > 0.2.4 起拆成两个独立 artifact，点哪个下哪个。

CI 装 Inno Setup 6 有三档降级：**已装好** → **winget 装** → **直接下载官方安装包静默装**。
三档都失败也不致命 —— 那次只出解压包，步骤里会有 Warning，Release 少一个附件但 CI 不会红。

想跳过 Skia 编译（已有缓存时调试用）：手动触发时勾选 `skip_skia`。

---

## 落盘规范（代码中已强制）

| # | 规则 |
|---|---|
| 1 | `exe` / `config.json` / `data/` / `log/` 必须在软件根同一层，不允许 `bin/` `dist/` |
| 2 | 数据库默认 `<软件根>\data\index.db`，禁止写 C 盘，除非手动指定 |
| 3 | 所有运行时缓存（含 SQLite 临时文件）落软件根 |
| 4 | 日志落 `<软件根>\log`，按天滚动，总量默认 20 MB |

路径优先级：`--db 命令行` > `config.json` > 数据库 `settings` 表 > 软件根默认值。
切换扫描根时会自动清空旧基线并压缩库，避免把范围外的文件误判为「已删除」。

---

## 配置

`config.json` 允许 `//` 注释与尾逗号，解析失败不阻断启动：

```jsonc
{
  "database": "",      // 空 = <软件根>\data\index.db
  "logDirectory": "",  // 空 = <软件根>\log
  "logEnabled": true,
  "logMaxSize": 20,
  "logSizeUnit": "MB"
}
```

61 项完整配置在设置页管理（`int` / `path` / `string` 字段可点击内联编辑）。

---

## 目录结构

```
PanTrace/
├── README.md / LICENSE / CONTRIBUTING.md / BUILD.md
├── 云端开发交接手册.md / 开发进度与完成度总结.md
├── CMakeLists.txt / config.json / rust-toolchain.toml
├── cpp/                    C++ UI（29 文件）
│   ├── app* / main.cpp / ui* / theme.h
│   ├── screen_*.cpp        6 个页面（概览/待复核/设置/扫描/列表/报表）
│   ├── i18n*               多语言：渲染层整串查表翻译
│   ├── anim*               交互动效：固定大小动画池 + 脏区表
│   └── thread_sync_shim.cpp  自建 WaitOnAddress 符号（解耦 SDK）
├── rust/                   Rust 后端（staticlib）
│   ├── Cargo.toml / Cargo.lock
│   ├── .cargo/config.toml
│   └── src/                ffi / scan / scheduler / monitor / repo /
│                           rules / learning / retention / hasher / ...（23 文件）
├── installer/              单文件安装包（Inno Setup）
│   ├── PanTrace.iss
│   └── ChineseSimplified.isl
├── scripts/                build.ps1 / build-skia.ps1 / package.ps1
│                           fetch_assets.py / monitor_soak.py
│                           gen_i18n.py / i18n_dict*.py / wrap_i18n.ps1
├── tools/                  iconmatch.py / imgdiff.py
├── .github/workflows/      build.yml
├── docs/                   配色规范.md（唯一配色依据）
│                           截图（README 配图 4 张）
├── data/ log/              运行时生成，不进仓库
└── ui-state.json           本地 UI 状态，不进仓库
```

**产物**：`scripts\package.ps1` 一次产出两个 —— `setup.exe`（单文件安装程序）
与 `portable.zip`（解压即用，多文件），并复制进 `release\`。

**文档索引**：

| 文档 | 内容 |
|---|---|
| [docs/配色规范.md](docs/配色规范.md) | **配色唯一依据**：主/辅色调、51 个令牌 × 四套皮肤色值、状态语义映射 |
| [CONTRIBUTING.md](CONTRIBUTING.md) | 代码约定、提交前自检、配色规则 |
| [BUILD.md](BUILD.md) | 构建、打包、发版流程 |
| [云端开发交接手册.md](云端开发交接手册.md) | 架构决策与踩坑记录 |
| [开发进度与完成度总结.md](开发进度与完成度总结.md) | 功能完成度盘点 |

---

## 已知限制

- 仅 Windows 10/11 与 Server with Desktop Experience（Server Core 跑不起来）
- 单实例：`Global\PanTrace.SingleInstance` 是全局命名空间，多会话下后启动者会退出
- 扫描为单线程（`scan.max_concurrent` 锁定为 1）：SQLite 单写者，并发无收益
- 哈希算法固定 SHA-256；`sync.*` 为占位项，锁定关闭，不发起任何网络请求
- `ui.font_scale` 放大后部分固定宽度控件仍会文字截断（设置页已适配，其它页未逐一处理）
- 默认扫描范围较窄是为了响应速度；整盘监控请手动把扫描根设为 `C:\`
- 窗口最小 1180×700：低于这个尺寸三栏（侧栏 + 主区 + 检查器）就排不下了，程序会阻止继续缩小
- 高 DPI：支持 Per-Monitor V2，100% / 125% / 150% / 175% / 200% 都能正常排布，
  跨显示器拖窗口会自动重新缩放。超过 200% 时逻辑宽度会小于窗口最小宽度，
  界面会被压到「内容取舍」模式（顶栏搜索框让位、页面名缩成省略号），
  不是 bug 但信息量会变少

---

## 贡献

本项目完全开源。**如果你是能看懂 C++/Rust 的大佬，非常欢迎你参与维护**：

- 提 Issue：报 bug、提想法、讨论设计都行
- 提 PR：修 bug、补测试、做打磨项（见 `开发进度与完成度总结.md` 的待办清单）
- 代码约定：`cargo test --lib --release` 与 `cargo clippy` 必须干净；改 `cpp/*.h` 后**全量重编**

新增文案 / 动效时注意两件事（细节见 [CONTRIBUTING.md](CONTRIBUTING.md)）：

| 你要做的 | 去哪改 |
|---|---|
| 加一条界面文案的译文 | `scripts/i18n_dict.py`（C++ 侧）或 `i18n_dict_backend.py`（Rust 下发的） |
| 调动效时长 / 缓动 | `cpp/anim.h` 顶部的 `kHoverMs` 等常量，改一处即全局生效 |

开发者视角的架构、FFI 边界（48 个导出，`cpp/ffi.h` ↔ `rust/src/ffi.rs` 必须同改）、
SQLite schema 与历史踩坑记录都在 [云端开发交接手册.md](云端开发交接手册.md)，
构建细节见 [BUILD.md](BUILD.md)。

---

## 许可证

[MIT](LICENSE) —— 可自由使用、修改、分发，商用亦可，保留版权声明即可。
