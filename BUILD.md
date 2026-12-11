# 编译命令（Windows / PowerShell）

> 全部命令都在 **软件根**（下文记作 `<ROOT>`，即你克隆下来的仓库目录）下执行：
> `cd "<ROOT>"`
> 你的路径若含空格或中文，**引号不能省**。

---

## 0. 环境自检（先跑这一段）

> **常见情况**：git / cmake / python 可能都没装，python 若是 Microsoft Store 的占位符，
> 运行会返回 9009（看起来装了其实没装）。
> VS 若是「生成工具」（非 IDE），ninja 随它自带，不用单独装，
> 第 3 步就用 **Ninja 生成器**，不用 `Visual Studio 17 2022`。

### 0.1 装缺失的三个工具

```powershell
winget install --id Git.Git -e --accept-package-agreements --accept-source-agreements
winget install --id Kitware.CMake -e --accept-package-agreements --accept-source-agreements
winget install --id Python.Python.3.12 -e --accept-package-agreements --accept-source-agreements
```

**装完必须关闭并重开 PowerShell**（PATH 才会更新）。

### 0.2 复查

```powershell
cd "<ROOT>"

git --version
cmake --version
python -c "print('ok')"      # 必须打印 ok；报 9009 说明还是商店占位符
cargo --version
```

**python 如果还是 9009**：打开「设置 → 应用 → 高级应用设置 → 应用执行别名」，把 `python.exe` / `python3.exe` 关掉。

### 0.3 确认 VS 与 ninja

```powershell
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" `
  -latest -products * -property installationPath
$vs
Test-Path "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
```

第二条期望 `True`（VS 自带 ninja，够用）。

---

## 1. 编 Rust 后端（先做这个，最快验证环境）

```powershell
cd "<ROOT>\rust"
cargo build --release
```

**预期输出**：`Finished release [optimized] target(s)`
**预期产物**：`rust\target\release\pantrace_core.lib`

顺带跑单测（确认逻辑对）：
```powershell
cargo test --lib --release
# 预期：85 passed; 0 failed（截至 2026-12-11）
```

---

## 2. 编 Skia（首次 40–90 分钟，只需一次）

```powershell
cd "<ROOT>"
.\scripts\build-skia.ps1
```

> 用 pwsh 7 时**不要**加 `powershell -ExecutionPolicy Bypass -File` 前缀——那会拉起 Windows
> PowerShell 5.1，且相对路径要在 System32 下解析。

**预期产物**：`third_party\skia\out\Release\skia.lib`

脚本内部依次做：
```
git clone --depth 1 --branch chrome/m130 <镜像>   # CI 用 github 上游，本地默认 gitee
python tools/git-sync-deps      # 下载第三方依赖，几百 MB（国内常被墙，失败不中断）
下载 gn.exe（服务端 cipd）
gn gen out/Release --args="..."  # 优先用 VS 自带的 ninja，无需 pip install
ninja -C out/Release skia
```

**镜像自动选择**（2026-11-26 修）：两个镜像能用的环境正好相反——

| 环境 | 先用 | 失败后回退 |
|---|---|---|
| GitHub Actions（`GITHUB_ACTIONS=true`） | `github.com/google/skia` | `gitee.com/mirrors/skia` |
| 本地（大陆） | `gitee.com/mirrors/skia` | `github.com/google/skia` |

原因：GitHub Runner 解析不了 `gitee.com`（首次 CI 报 `Could not resolve host: gitee.com`）。
也可以手动指定：`.\scripts\build-skia.ps1 -SkiaRepo https://github.com/google/skia.git`。

**关键：分支名是 `chrome/m130`，不是 `m130`。** 两个仓库都没有 `m130` 这个分支。
传 `-SkiaVersion m130` 也可以，脚本会自动补成 `chrome/m130`。

**另一个可能的卡点：`gn.exe`。** 它来自 Google 的 CIPD 服务，国内也可能连不上。
脚本会依次找：`-GnExe` 参数 → `third_party\tools\gn\gn.exe` → PATH → 自动下载。
如果都失败，自己搞到 `gn.exe` 后这样跑：

```powershell
.\scripts\build-skia.ps1 -SkipDeps -GnExe "D:\tools\gn.exe"
```

gn 参数已按 m130 的真实变量名收窄：关掉 zlib / png / jpeg / webp / wuffs / ICU /
HarfBuzz / expat / GPU / tools，因此 `-SkipDeps` 不拉第三方依赖也能 `gn gen`。

> 参数不通过 `--args=` 传，而是写进 `third_party\skia\out\Release\args.gn`。
> 原因是 `extra_cflags=["/MT"]` 的双引号会被命令行转义搞坏，gn 会报
> `ERROR at command line :1:xxx: Invalid token`。要改参数直接编辑这个文件再跑
> `gn gen out/Release`。

**另一个已修掉的坑：`Python was not found; run without arguments...`**

gn 在 `gn/BUILDCONFIG.gn` 里用 `exec_script("//gn/find_msvc.py")` 探测 MSVC，
而它通过 PATH 找 `python3`，会命中**微软商店的占位符**，返回 9009。脚本现在：

1. `gn gen --script-executable=<真实 python.exe>`，绕开 PATH
2. 在 `args.gn` 里直接钉死 `win_vc` / `win_toolchain_version` / `win_sdk_version`，
   连 `find_msvc.py` 和 `highest_version_dir.py` 都不需要执行

实测通过：`Done. Made 75 targets from 36 files in 243ms`，`ninja -n` 共 **522** 步。

**已有 Skia 的情况**（跳过编译）：
```powershell
$env:SKIA_ROOT = "D:\path\to\skia"     # 指向含 include/ 与 out/Release/skia.lib 的目录
```

---

## 3. 编 C++ UI

> 如果装的是 **VS 生成工具**（非 IDE），用 `Ninja` 生成器最稳。
> 需要先加载 MSVC 环境，否则 `cl.exe` 不在 PATH。

### 3.1 加载 MSVC 环境（每次新开终端都要做）

```powershell
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" `
      -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
      -property installationPath
& cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" && set" | ForEach-Object {
    if ($_ -match '^(.*?)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}
cl
```

`cl` 能打印版本号就说明环境好了。

### 3.2 配置 + 编译

```powershell
cd "<ROOT>"

$ninja = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_MAKE_PROGRAM=$ninja"
cmake --build build
```

**预期产物**：`<ROOT>\PanTrace.exe`

**配置阶段要看到这两行**：
```
-- Skia root: D:/.../third_party/skia
-- Skia lib: D:/.../third_party/skia/out/Release/skia.lib
```
没有 → 加 `-DSKIA_ROOT=...` 重配。

> 一键脚本 `scripts\build.ps1` 已内置上面两步（自动找 VS、加载 vcvars64、用 Ninja），
> 直接跑 `powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia` 即可。

---

## 4. 运行

```powershell
cd "<ROOT>"
.\PanTrace.exe
```

首次启动会自动建 `data\index.db` 和 `log\pantrace-<今天>.log`。

**验证便携性**（重要）：
```powershell
Test-Path "$env:LOCALAPPDATA\PanTrace"    # 期望 False
Test-Path "$env:APPDATA\PanTrace"         # 期望 False
```

---

## 5. 一键（脚本版）

```powershell
cd "<ROOT>"
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia
```
`-SkipSkia` 表示假设 skia.lib 已存在；去掉则会在缺失时先编 Skia。

---

## 5.1 打包发布物（两种，按需二选一）

```powershell
cd "<ROOT>"
.\scripts\package.ps1                 # 同时产出安装包 + 解压包
.\scripts\package.ps1 -Only portable  # 只出解压包（没装 Inno Setup 时）
.\scripts\package.ps1 -Only setup     # 只出安装包
.\scripts\package.ps1 -IncludeFonts   # 解压包里附带 fonts\（+48 MB，一般不需要）
```

| 产物 | 类型 | 说明 |
|---|---|---|
| `PanTrace-<ver>-setup.exe` | **单文件安装程序** | Inno Setup 6 编译；装到 `%LOCALAPPDATA%\Programs\PanTrace`，免 UAC；进开始菜单 + 可卸载 |
| `PanTrace-<ver>-portable.zip` | **解压即用（多文件）** | 单一顶层目录 `PanTrace\`：exe / config / README / LICENSE + 空 `data\`、`log\`；解压就能跑，不写注册表 |

**注意**：
- 版本号从 `rust/Cargo.toml` 读，改版本只需改那一处
- **便携版 zip 内只有一层 `PanTrace\`**（0.2.4 起）：解压后是 `PanTrace\PanTrace.exe`，
  不是散落的裸文件。实现用 .NET `ZipFile.CreateFromDirectory` 压 `dist-portable\`
  （里面只有 `PanTrace\` 一个子目录）。**不要用 `Compress-Archive -Path <文件夹>`**，
  它会把目录压成空壳条目（每个文件带尾部 `/`，解压出来是空目录）
- `fonts\` **默认不打进解压包**（48 MB 子集字体）——界面已默认系统字体，需要像素级对齐时才 `-IncludeFonts`
- 解压包里 `data\.keep` / `log\.keep` 是占位文件：压缩会丢弃空目录，
  没有它们的话解压出来看不到 `data\`、`log\`
- 安装包的卸载**保留 `data\index.db`**（用户资产），只清 `log\`

**版本号只有一个来源**：`rust/Cargo.toml` 的 `version`。

当前版本号出现在下列位置，改的时候要一起对齐（漏一处就会出现
「exe 是 0.1.5、安装包还是 0.1.4」这种不一致）：

| 文件 | 改什么 |
|---|---|
| `rust/Cargo.toml` | `version = "x.y.z"`（**唯一事实来源**） |
| `rust/Cargo.lock` | `pantrace_core` 那一条的 `version`（**只改它**，别动依赖的 `0.1.15`） |
| `CMakeLists.txt` | `project(PanTrace VERSION x.y.z …)` + 上方注释 |
| `cpp/version.rc` | `PT_VERSION_STR` + 注释 |
| `installer/PanTrace.iss` | `MyAppVersion`（三段）与 `MyAppFileVersion`（四段 `x.y.z.0`） |
| `scripts/package.ps1` | 兜底的 `$ver = "x.y.z"` |
| `.github/workflows/build.yml` | 三处 `$ver` + 打标签示例注释 |
| `README.md` | 标题 `v x.y.z` + 打标签示例 |
| `BUILD.md` | 发版示例 |

```powershell
# 改完 Cargo.toml 后
.\scripts\build.ps1 -SkipSkia      # 重编，exe 属性跟着变
.\scripts\package.ps1              # 产物名跟着变，并复制进 release\
```

**装 Inno Setup**（只需一次）：

```powershell
winget install --id JRSoftware.InnoSetup -e
# 装完 ISCC.exe 通常在：
#   %LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe
# package.ps1 会自动探这些路径，也可以用 -IsccPath 显式指定
```

**在 GitHub 上发布**（两种触发方式，产物是两个独立附件，可直接下载）：

```powershell
# 方式一：打标签推送（推荐，Release 标题/附件名都用这个版本号）
git tag v0.3.0
git push origin v0.3.0

# 方式二：Actions 页手动 Run workflow，勾选 make_release
```

CI 里的实现（`.github/workflows/build.yml`）：

- 触发条件：`startsWith(github.ref, 'refs/tags/v') || inputs.make_release == true`
- 用 runner 自带的 `gh` CLI，不引第三方 action
- **已存在 Release 时不再 create**，改成 `gh release upload --clobber`（可重复跑）
- 附件名与本地 `package.ps1` 完全一致：`PanTrace-<ver>-setup.exe` / `-portable.zip`
- **Actions 产物拆成两个独立 artifact**（0.2.4 起）：`PanTrace-setup` 和
  `PanTrace-portable`。以前是单个 `PanTrace-packages`，下载后要再解一次；
  现在点哪个下哪个，都是独立文件
- 顶部 `permissions: contents: write` 是必须的，否则 gh 403
> `installer/ChineseSimplified.isl` 是从 Inno 官方仓库取的简体中文语言包
> （Inno 自带包里没有中文）。如果想换成英文向导，删掉 `.iss` 里的 `[Languages]` 段即可。

---

## 6. 日常增量编译

**只改 Rust**：
```powershell
cd "<ROOT>\rust"
cargo build --release
cd ..
cmake --build build
```
> Rust 的 lib 变了必须重链 C++，否则 exe 还是旧的。

**只改 C++**（Ninja 生成器不用 `--config`）：
```powershell
cd "<ROOT>"
cmake --build build
```

> ⚠️ **改了任何 `*.h`（尤其 `app.h` 里的结构体）就不要用增量**：
> 2026-11-18 实测，给 `Summary` / `NavCounts` 加字段后 `cmake --build build` 只重编了 app.cpp 等三个 TU，
> `main.obj` / `ui.cpp.obj` / `screen_scan/review.obj` 仍是旧布局，程序启动即 `0xC0000005`
> （崩溃点每次不同，很容易误判成内存越界）。**改头文件后必须**：
> ```powershell
> Remove-Item build -Recurse -Force
> powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -SkipSkia
> ```

---

## 7. 从零重来

```powershell
cd "<ROOT>"

# 只清 C++
Remove-Item build -Recurse -Force -ErrorAction SilentlyContinue

# 连 Rust 一起清
Remove-Item rust\target -Recurse -Force -ErrorAction SilentlyContinue

# 连 Skia 一起清（慎用：要重编 40-90 分钟）
Remove-Item third_party -Recurse -Force -ErrorAction SilentlyContinue
```

---

## 8. 常见错误对照

| 报错 | 原因 | 处理 |
|---|---|---|
| `无法将"git"项识别为 cmdlet` | 没装 git | `winget install --id Git.Git -e`，重开终端 |
| `python` 返回 `9009` / 跳商店 | 商店占位符 | 装真 Python，并关掉「应用执行别名」里的 python.exe |
| `缺少 ninja` | 未安装 | 装 VS 的话自带；否则 `python -m pip install ninja` |
| `找不到 Skia` / `skia.lib not produced` | 没编 Skia 或路径不对 | 跑步骤 2，或 `-DSKIA_ROOT=` |
| `cargo build` 报 `linker 'link.exe' not found` | 没装 MSVC | 装 VS「使用 C++ 的桌面开发」 |
| `CMake Error: could not find generator` | 生成器名和 VS 版本不匹配 | 用 `-G Ninja`，别用 `Visual Studio 17 2022` |
| `SkSurfaces` 未声明 / `WrapPixels` 不存在 | Skia 版本太老 | 用 m130；vcpkg 的 skia port 太旧会挂 |
| `LNK2019: 无法解析的外部符号 pt_xxx` | Rust lib 没编或没链接 | 先跑步骤 1，确认 `pantrace_core.lib` 存在 |
| `LNK2019: __imp_WakeByAddressSingle` / `__imp_WaitOnAddress`（3 unresolved externals） | Rust `std` 的线程 park 用到 Win8+ ApiSetSync，**旧版 Windows SDK（如 10.0.22621）不会从 kernel32.lib 转发**，只在 `Synchronization.lib` 里 | 已在 `CMakeLists.txt` 显式链接 `Synchronization`；本机新 SDK（26100）本来碰巧能过，换机器就挂 |
| `LNK2038: 运行时不匹配` | CRT 不一致 | 别改 CMake 里的 `MSVC_RUNTIME_LIBRARY` |
| `fatal error C1060: 编译器堆空间不足` | 并行太猛 | `cmake --build build -- -j 4` |
| 中文显示成方框 | 字体缺字 | 把子集字体放进 `fonts\`，或用微软雅黑（默认回退） |
| 启动闪退无提示 | 数据目录不可写 | 换成非 `C:\Program Files` 的目录 |
| `LNK1181: 无法打开 kernel32.lib` | `vcvars64` 没把 SDK 的 `Lib\...\um\x64` 加进 `LIB` | 已由 `build.ps1` 自动补（探测 Windows Kits 目录） |
| `CMAKE_MT-NOTFOUND` / `RC Pass 1 failed` | SDK 的 `bin\...\x64` 不在 PATH，找不到 `rc.exe` | 同上，`build.ps1` 已自动补 PATH |
| `LNK2019: SkPngDecoder::Decode` | Skia 关了 libpng，但 DirectWrite 后端硬引用它 | 已加 `cpp/skia_codec_stub.cpp` 空实现 |
| 文字宽度/行高与设计稿不一致 | 没加载到设计稿字体 | 把 `NotoSansCJK-{Regular,Medium,Bold}.otf` 放进 `fonts\`；缺文件会自动回退系统雅黑，字宽会差 5–8% |
| 标题栏颜色不跟主题 | Win10 1809 以下不支持 DWMWA_CAPTION_COLOR | 只能用深色/浅色开关（属性 20）；Win11 才支持自定义三色 |
| 面板宽度拖不动 | 点在 x 偏差 4px 以外 | 热区是侧栏右缘 ±4px、检查器左缘 ±4px，鼠标变左右箭头时才算命中 |
| 拖完重启宽度丢了 | ui-state.json 写不进去（目录只读） | 宽度存在 `<软件根>\ui-state.json`，检查该文件是否可写 |
| 白屏后闪退 / 无提示退出 | 绘制期崩溃 | 看 `log\diag.log` 最后一行 `CRASH ... stage=`，它指出崩在哪个阶段 |
| 扫描秒完成但基线 0 条、待复核全空 | `GetFileInformationByHandleEx` 的 class 传错 | 必须是 `FileIdBothDirectoryRestartInfo=11` / `FileIdBothDirectoryInfo=10`。传 1/2 是别的结构，`FileNameLength` 读出来恒为 0，每个目录都判成空 |
| **扫描跑完就闪退**（无提示、日志断在扫描中） | diff 阶段三份全量快照同时驻留，顶穿 Job Object 400MB 硬上限 → `FAST_FAIL_FATAL_APP_EXIT` | 已修：`diff_snapshots` 两份快照直接比对，不再中转 `Vec<Entry>`；硬上限提到 1.5GB。详见 §8.2 |
| 事件日志报 `0xC0000409` + `P9=7` | Job Object `ProcessMemoryLimit` 触发内核熔断 | 这是 `abort()`，`catch_unwind` 和崩溃过滤器都拦不住。**不会写任何日志**，只能靠事件查看器确认 |
| 一轮扫出几千条假「整目录移动」 | `collapse_dir_moves` 只比数量、只按 dir_key 配对 | 已修：改成按"文件名集合签名"配对，且要求源目录≠目标目录 |
| 同一文件在 `Program Files` 和 `Program Files (x86)` 下各存一行 | 后者是前者的**目录联接**，FileId 完全相同 | 已修：baseline 主键从 `file_id` 换成 `path`，两路径各自独立成行 |
| 进度条/扫描球一直显示 0 不动 | 进度只在满批（4 万条）时才写 | 已改为每 120 ms 或每 2000 条写一次；不足 4 万条的扫描也能看到推进 |
| 待复核页永远为空 | `changes.verdict` 落库时是空串 | `rules::judge_changes` 在 diff 后给每条变更打 high/mid/low；没有它 `WHERE verdict IN ('high','mid')` 查不到任何行 |
| 待复核里全是普通文件，永远清不完 | 把 `low` 也算进待复核 | 待复核只收 `high`/`mid`；`low` 是普通变更，只在「变更概览」可见 |
| **进程卡死、界面不刷新、日志停在「扫描完成」之后再无输出** | `ctx()` 是 `std::sync::Mutex`，**不可重入**。在已持有锁的作用域里再次 `ctx().lock()` 会永久死锁 | ① `set_err()` 内部改 `try_lock`，拿不到就放弃写错误；② 任何持锁路径**绝不能再调 `set_err` / 其他 `pt_*`**；③ `run_post_scan_learning()` 一次取锁拷出全部配置，不在锁内二次加锁。详见 §8.4 |
| 改了 `scan.interval_sec` 但从不自动扫描 | 调度器未接线（历史缺陷） | 现在 `scheduler.rs` 真正按间隔触发；日志出现 `已排入一次自动扫描（timer）` 即为正常 |
| 监控到文件变化但界面不更新 | 监控回调只打日志、丢弃事件（历史缺陷） | 现在事件喂给 `Scheduler::on_monitor_event`，按 3 秒静默窗口防抖触发；日志出现 `自动扫描开始（monitor）` |
| 状态栏「下次扫描」永远显示同一个时间 | C++ 侧写死字符串 | 改为读 `statusbar_json` 的 `next_scan_sec`（后端调度器真实倒计时，`-1` = 已关闭） |

---

## 8.1 扫描相关命令行（验收用）

```powershell
# 启动即开扫，N 秒后截图并退出（不进消息循环）
.\PanTrace.exe --autoscan 10 --shot docs\scan.jpg

# 时间轴视图截图（验收侧栏「时间轴」绑定 + 列表滚动条）
.\PanTrace.exe --timeline --shot docs\timeline.jpg

# 把列表滚到 160px 再截图（验收滚动时不会盖住工具条）
.\PanTrace.exe --scroll 160 --shot docs\scrolled.jpg

# 展开前 3 组再截图（验收"组=一张卡片"的样式）
.\PanTrace.exe --expand 3 --shot docs\expanded.jpg

# 指定客户区尺寸截图（验收窗口缩放时文字/控件是否同步）
.\PanTrace.exe --size 1080x716 --expand 2 --shot docs\small.jpg

# 恢复某一组设置为默认（验收设置页「重置」；`--reset all` = 全部）
.\PanTrace.exe --db D:\Temp\ptrst\index.db --screen 3 --reset 扫描与频率 --shot D:\Temp\rst.jpg

# 用独立数据库 + 小目录验证完整链路（不动真实库）
.\PanTrace.exe --db D:\Temp\ptt\index.db --autoscan 5

# 全量导出后退出（验收导出条数 = changes 总行数；CSV / JSON）
.\PanTrace.exe --export docs\changes.csv
.\PanTrace.exe --exportjson docs\changes.json

# 列表页（0 白名单 / 1 判定规则 / 2 归档 / 3 索引库统计）与统计报表
.\PanTrace.exe --screen 5 --listkind 1 --shot docs\rules.jpg
.\PanTrace.exe --screen 6 --shot docs\report.jpg

# 搜索 / 筛选 / 下拉菜单（后端真过滤，不用手敲）
.\PanTrace.exe --search qwindows --shot docs\search.jpg
.\PanTrace.exe --verdict 1 --shot docs\verdict-high.jpg
.\PanTrace.exe --menu --shot docs\menu.jpg

# 输入框焦点/光标、盘符下拉、Toast（第三批）
.\PanTrace.exe --search qwindows --focus top --caret 3 --shot docs\caret.jpg
.\PanTrace.exe --screen 3 --volmenu --shot docs\volmenu.jpg
.\PanTrace.exe --toast "示例：操作已完成" --shot docs\toast.jpg

# 模拟点击（验收"点一下画面该变"的交互，--shot 单独截不出来）
# 坐标是逻辑坐标（1440×900 那套）；可重复传多次，按顺序连点。
# 下面这条先点第一组的折叠按钮(253,218)，再点一次展开。
.\PanTrace.exe --click 253,218 --shot docs\collapsed.jpg
.\PanTrace.exe --click 253,218 --click 253,218 --shot docs\reexpanded.jpg

# 高 DPI 渲染验收（--dpi 接受 DPI 数值或缩放比例两种写法）
.\PanTrace.exe --dpi 96  --shot docs\dpi100.jpg    # 100%
.\PanTrace.exe --dpi 1.25 --shot docs\dpi125.jpg   # 125%
.\PanTrace.exe --dpi 144 --shot docs\dpi150.jpg    # 150%
.\PanTrace.exe --dpi 2   --shot docs\dpi200.jpg    # 200%
# 截图尺寸会按比例放大：--dpi 144 出的是 2160×1350 的图。
# 界面的**逻辑**布局始终按 1440×900 那套写，高 DPI 只是把逻辑单位
# 换算成更多设备像素 —— 所以 100% 与 200% 下看到的信息量是一样的，
# 只有物理尺寸不同。这也是判断"高 DPI 适配是否做对"的方法。

# 配置导出 / 导入（全 61 项；跨版本、跨系统兼容）
.\PanTrace.exe --export-settings D:\Temp\pt\settings.json
.\PanTrace.exe --import-settings D:\Temp\pt\settings.json   # 跳过明细见 log\settings-import.log

# 导出本帧所有命中区（验收"这个按钮到底能不能点"）
# 每行格式：命中区 id / x / y / w / h / act 枚举值 / 参数
# 判据：① 有命中区且 act != 0（0 = Act::None，死按钮）
#       ② 没有被后登记的更大命中区整块盖住（逆序匹配、命中一个就 return）
.\PanTrace.exe --screen 2 --click 1,1 --dump-hits D:\Temp\pt\hits.txt

# 点完 --click 序列之后再导一次命中区（查二级页面里的控件坐标）
.\PanTrace.exe --screen 3 --click 300,260 --dump-hits-after D:\Temp\pt\hits2.txt

# 导出滚动/布局实测数字（内容总高、滚动量、滑块几何）
# 滚动条"位置不对"这类问题，看数字比量截图快
.\PanTrace.exe --scroll 600 --dump-layout D:\Temp\pt\layout.txt --shot D:\Temp\pt\s.jpg

# 交互延迟诊断三件套
# ① 每次点击的「事件处理 / 绘制」耗时分开记录
.\PanTrace.exe --click-bench D:\Temp\pt\bench.txt --click 600,215 --shot D:\Temp\pt\s.jpg
# ② 分段绘制耗时（QPC 精确计时，取 3 次最好成绩）
.\PanTrace.exe --profile-draw
# ③ 模拟鼠标划动 N 步，统计触发多少次悬停重绘（节流是否生效）
.\PanTrace.exe --sweep 600,215 600,700 40 --shot D:\Temp\pt\s.jpg
```

`--db` 指向的库里先插一条 `settings(key='scan.root')` 就能把扫描根改到小目录，
避免每次都扫整个 C 盘等几分钟。

---

## 8.2 内存预算（必读）

扫描 40 万文件时，进程峰值内存必须心里有数，否则很容易撞上上面那条 `0xC0000409`。

### 当前实测数字（2026-11-22，42–44 万条真实基线）

**先说清楚三个口径**，它们差很多，讨论时必须指名：

| 口径 | 空闲稳态 | 首次全量扫描峰值 | 在哪看 |
|---|---:|---:|---|
| **私有工作集**（Private Working Set） | **4.0 MB** | — | **任务管理器「内存」列** |
| **私有提交**（Private Bytes） | **9.9 MB** | **48.9 MB** | 任务管理器「提交大小」 |
| 工作集总计（Working Set） | 18.4 MB | — | 资源监视器「工作集」 |

空库（0 条数据）底座是 **9.1 MB 私有提交 / 3.2 MB 私有工作集** ——
这是 Skia + DirectWrite + SQLite + Rust 运行时的固定开销，与数据量无关。
42 万条真实库只比空库多 **0.8 MB**（页缓存已压到很小）。

**扫描峰值的历史变化**（同一个"全新库首次全量扫描 34.5 万条"场景）：

| 版本 | 峰值私有提交 | 扫描耗时 | 关键改动 |
|---|---:|---:|---|
| 2026-11-19 初版 | 282.8 MB | 110 s | — |
| 2026-11-19 调缓存/批次 | 254.5 MB | 100 s | cache 512K/8M，batch 20000 |
| **2026-11-22 分块落库** | **48.9 MB** | **47 s** | `stream_diff_chunked` + `CHANGE_CHUNK=5000` |

> 分块落库是**降峰值的主力**（254 → 48.9 MB，降 81%），而且顺带**变快了**
> （100 → 47 秒）—— 因为不再需要为 34 万个 `Change` 反复扩容 `Vec`
> 并在最后一次性写库，改成每 5000 条就地落库、就地清空缓存。

### 峰值来源

> **现状**：diff 已改为流式（见下「进一步优化」），下面这张表描述的是**旧实现**，
> 保留它是为了让后来者理解「扫描完闪退」这个历史 bug 的成因，
> 不要按这张表的数字去推测当前峰值。

`baseline` 快照在 diff 阶段要被读进内存两次（上一轮 `old` + 本轮 `now`）。
每份约 119 MB（40 万条 × 约 300 B/条，含 `String` 堆分配）：

| 阶段 | 占用（旧实现） | 说明 |
|---|---|---|
| 扫描写库 | 25–70 MB | 每批 4 万条，写完全部释放 |
| 载入 old + now | **约 240 MB** | 两份全量快照，diff 期间并存 |
| diff 产出变更 | 少量 | 正常一轮只有几十到几千条 |
| SQLite 页缓存 | 32 MB | 扫描期 `cache_size` 放大到 32 MB |

**旧实现峰值约 240–280 MB；流式实现下 diff 阶段只占 O(变更数)。**

### 已做的四项内存优化（2026-11-19）

为了把空闲私有提交压到 10 MB 以内，做了四处调整。**下面的取舍数据是实测的**，
改之前请先看清楚代价：

| 优化 | 原值 | 现值 | 效果 |
|---|---|---|---|
| `db::CACHE_STEADY_KB` 稳态页缓存 | 8 MB | **512 KB** | 空闲私有提交 19.0 → 9.9 MB（省 9 MB） |
| `db::CACHE_SCAN_KB` 扫描期页缓存 | 32 MB | **8 MB** | 扫描峰值 −20 MB |
| `db::SCAN_BATCH` / `scan.batch_size` | 40000 | **20000** | 峰值再 −3 MB，耗时 +? |
| 扫描结束 `EmptyWorkingSet` | 无 | **有** | 工作集立刻回落，私有提交不变 |
| Skia 资源缓存 / 字体缓存 | 4 MB / 2 MB | 2 MB / 1 MB | 界面无可见影响 |
| logger channel 容量 | 2000 条 | 256 条 | 约 −350 KB |

**实测对比（同一场景：首次全量扫描 34.5 万条）**：

| 方案 | 峰值私有提交 | 扫描耗时 |
|---|---:|---:|
| 优化前（cache 8/32 MB, batch 40000） | 282.8 MB | 110 s |
| 只降 cache（cache 512K/8M, batch 40000） | 257.5 MB | **93 s** |
| **最终方案（cache 512K/8M, batch 20000）** | **254.5 MB** | **100 s** |

> **一个反直觉的结论**：`batch 8000` 只比 `20000` 多省 2 MB，却让扫描从 100 s
> 拖到 151 s（事务次数变 5 倍）。**所以最终选了 20000 而不是更小**。
> 想再降峰值，优先调 `cache_size` 而不是 `batch`。

### 两条铁律

1. **不要为了省内存把 Job Object 上限调低。**
   `ProcessMemoryLimit` 是内核级熔断，撞上就是 `FAST_FAIL` 直接终止，
   连 `log\diag.log` 都不会多一行 —— 用户只看到"程序没了"，无法诊断。
   当前设 1.5 GB，是"防止失控"的红线而不是运行目标。

2. **不要在中途再复制一份快照。**
   曾经 `diff(&old, &entries_from_snapshot(&now), ts)` 会把 `now`
   再转成一份 `Vec<Entry>`，等于**三份**全量快照 ≈ 357 MB，
   直接把 400 MB 上限顶穿 —— 这就是"扫描跑完就闪退"的真正原因。

### 进一步优化（已实现）

**流式 diff 已经落地**（不再是"当前未做"）：
`repo::snapshot_old_to_temp()` 把旧快照物化到 TEMP 表（磁盘），
`repo::stream_diff_baseline()` 用两条 `SELECT ... ORDER BY path` 游标逐行归并，
`scan.rs` 已切换到这条路径。任何时刻内存里只有当前一行 + 本轮变更，
内存从 O(文件数) 降到 O(变更数)。

因此上面「载入 old + now 约 240 MB」只适用于**旧实现**；现在 diff 阶段的内存
与文件数无关，40 万 / 100 万级文件都是同一套流程。等价性有单测
`streaming_matches_in_memory_diff` 锁住。

---

## 8.3 数据模型要点

### baseline 主键是 `path`，不是 `file_id`

`C:\Program Files (x86)` 是 `C:\Program Files` 的目录联接，
**两者指向同一份物理文件，FileId 完全相同**。实测：

```
C:\Program Files\Internet Explorer\zh-CN\iexplore.exe.mui       file_id=0x0001000000008ca8
C:\Program Files (x86)\Internet Explorer\zh-CN\iexplore.exe.mui file_id=0x0001000000008ca8
```

所以：

- `file_id` 只作参考信息（详情页显示、快速定位），**不能当唯一键**
- `path` 是主键，两个路径各自独立成行
- diff 双指针按 `path` 归并（`load_snapshot` 里 `ORDER BY path`）
- `changes.dir_key` 是"父目录路径的稳定哈希"，不是真实 parent_id

### schema 版本

`SCHEMA_VERSION = 8`（历史：v4 改 baseline 主键为 path；v5/v6/v7 调分组折叠默认值；v8 加快照层：`snapshots` 表 + `changes.prev_hash` + `baseline.snapshot_hash`，老库启动时自动 ALTER 补列。点开才显示文件行）。
从 v3 升级时会自动 `DROP` baseline/changes/scan_log
重建（纯缓存表，代价只是重扫一次）。`settings` / `rules` / `watch_list`
是用户配置，**任何时候都不动**。

### changes.entry_type 靠回查 baseline，不能看路径结尾

扫描出来的目录路径**不带尾部反斜杠**，旧实现用 `path.ends_with('\\')` 判断，
结果目录全被记成 `entry_type=0`（文件）。现在 `insert_changes_batch` 按 `path`
回查 `baseline.entry_type`（删除的路径在墓碑里仍能查到），并有一条单测
`changes_entry_type_comes_from_baseline` 锁住行为。

判断目录不要用 size==0（空文件也是 0），也不要用路径结尾。

---

## 8.4 线程与锁（必读，本次踩过真实死锁）

### `ctx()` 是不可重入的 `std::sync::Mutex`

`ffi.rs` 里所有状态都挂在 `static CTX: OnceLock<Mutex<Ctx>>` 上。**同一个线程
第二次 `ctx().lock()` 会永久死锁**（不会 panic、不会超时、不留日志）。

这曾经造成一个极难定位的故障：扫描结束后进入 `run_post_scan_learning()`，
那里先 `ctx().lock()` 取配置、**在锁作用域内**又调了一次 `ctx().lock()` 取代黑名单，
于是扫描线程卡死 → `scan_busy` 永远为 `true` → 此后所有自动扫描被静默跳过。
外部表现是「扫描完成」之后再也没动静，`diag.log` 也停在 `create:r-nav` 附近。

**写这条路径的三条纪律：**

1. **一次取锁，把所有需要的数据拷出来**，然后在锁外干活：
   ```rust
   let (a, b, c) = { let c = ctx().lock()?; (c.a.clone(), c.b, ...) };  // 锁在这里释放
   // 之后只用 a/b/c，不再碰 ctx
   ```
2. **`set_err()` 用 `try_lock`**：它可能在持锁路径里被调用（例如查询失败后写错误信息），
   用 `lock()` 就会自锁。现在拿不到锁就静默放弃写错误——错误信息丢了总比进程卡死好。
3. **持锁期间不要调任何 `pt_*` 函数**，也不要在锁内做耗时 IO（VACUUM、全盘 stat）。

### 后台线程职责划分

| 线程 | 名字 | 能碰什么 | 不能碰什么 |
|---|---|---|---|
| 主线程 | — | 全部 `pt_*` 接口 | — |
| 扫描 | `pt-scan` | 自己开的 SQLite 连接 | 不共享主上下文连接 |
| 监控 | `pt-monitor` | 只调 `Scheduler::on_monitor_event`（纯原子 + 短锁） | **绝不能做 SQL / 文件 IO**，否则事件积压溢出 |
| 调度 | `pt-sched` | 只读 `scan_busy` 原子量 + 调 `start_scan_inner` | 不碰 SQL；不用 `ctx().lock()` 轮询 |
| 日志 | `pt-log` | channel 消费 | — |

调度线程刻意不通过 `ctx()` 读 `scan_busy`，而是在启动时 clone 一份 `Arc<AtomicBool>`
（见 `start_scheduler`）——扫描期 UI 每 150 ms 调 `pt_get_summary` 已经够抢锁了，
再加一个 500 ms 的轮询会明显加剧争用。

### 新增的两个后台模块

- `scheduler.rs`：定时扫描 + 监控事件防抖。纯内存状态，无 SQL。
  参数：`EVENT_QUIET_MS=3000` / `EVENT_MAX_DELAY_MS=20000` / `EVENT_MIN_GAP_MS=5000`。
- `retention.rs` + `learning.rs`：扫描**结束后**由扫描线程串行执行，
  顺序是「保留清理 → 规则学习 → 自动归档 → 黑名单学习」。

### 8.4.1 启动即 `0xc0000374`（堆损坏）—— 这个坑第三次踩

2026-11-22 改完 `app.h`（给 `AppState` 加 `whitePeek`、给 `ChangeRow` 加 `whiteHit`）
之后**只做了增量构建**，结果启动立即崩：

```
异常代码: 0xc0000374 (HEAP_CORRUPTION)
出错模块: ntdll.dll
diag.log: 停在 "create:begin"
```

所有屏幕都崩、连 `--shot` 截图模式也崩 —— 因为 `AppState` 的字节布局在
`main.obj` / `ui.cpp.obj` / `screen_*.obj` 里不一致，`App` 构造时写越界了。

**修复**：`Remove-Item build -Recurse -Force` 全量重编，立刻恢复。

> **只要动了 `app.h` 里的任何结构体字段，就必须全量重编。**
> 这是第三次踩（前两次见 §3.3、§8 表格）。Ninja 的依赖扫描对
> "头文件里的结构体布局变化"不可靠，别用 `cmake --build build` 心存侥幸。

### 8.4.2 扫描"扫不完"的三个成因（2026-11-22 修复）
用户报告"无限重启"，实测每轮都停在 15.8 万条（全盘 44 万）。定位到三个独立问题：

| # | 问题 | 修法 |
|---|---|---|
| 1 | `round_timeout_sec=45` 太短，且**只在首轮（`old_count==0`）豁免** | 新增 `scan_log.complete` 列记录"是否走完整个目录树"；上一轮不完整时本轮继续豁免超时 |
| 2 | 扫描结束 1 秒后又开一轮 | 加 `SCAN_COOLDOWN_MS=60s` 冷却期；并在扫描结束时**丢弃监控累积的 pending**（它在扫描进行中就被置位了，冷却挡不住已排队的请求） |
| 3 | `cpu_limit_pct` 按墙钟占空比限速，把总耗时放大 6.7 倍 | 改用 `GetProcessTimes` 的**真实 CPU 时间**计量，磁盘 IO 等待不再被误判成"忙" |

三者叠加的症状极具误导性：进度反复从 0 开始、日志里"扫描完成"与
"自动扫描开始"交替且无间隔，看起来像程序自己在重启。

### 8.4.3 判定值（verdict）的合法集合 —— 改这里容易漏

`pt_set_verdict` 有一份**允许值白名单**，与 `learning::is_reviewed`、
归档查询的 `WHERE verdict IN (...)` 是**三处需要同步的列表**：

| 用途 | 位置 | 集合 |
|---|---|---|
| 可写入 | `ffi::pt_set_verdict` | `whitelist` / `suspicious` / `ignored` / `confirmed` / `noise` / `low` / `mid` / `high` |
| 复核终态 | `learning::is_reviewed` | `whitelist` / `noise` / `ignored` / `confirmed` |
| 归档可见 | `repo::archive_page` 等 3 处 SQL | 同上 |

**2026-11-23 踩过一次**：`confirmed` 漏在白名单里，导致「全部确认」批量操作
对每一张卡都返回 `-5 非法判定值`，20 张卡全部失败、一条都没改成功。
现在有单测 `confirmed_is_a_valid_review_outcome` 锁住终态集合。

> 新增任何 verdict 值，必须同时改这三处，否则要么写不进去、要么进了库却
> 不出现在任何列表里。

### 8.4.4 首轮建基线不产生待复核告警（2026-11-23）

**问题**：首轮扫描时 baseline 为空，每个文件都是 `Added`，全部过一遍
`judge_changes`。命中"系统目录 + 可执行扩展名"就变成 high/mid，直接灌进待复核。

实测真实库：首次建基线那天产生 **24,350 条 mid + 607 条 high**，
而之后几天真实运行只产生 164 条。用户第一次打开程序就看到 25,121 条待复核、
每轮只能看 4 张 —— 相当于劝退。

**修法**：首轮（`old_count == 0`）把所有变更的 verdict 统一改写成 `baseline`。
它们仍进变更流（可查"基线里都有什么"），但不进待复核
（`load_review_cards` 只查 high/mid）。

**验证**：全新库扫 34.7 万条 → `baseline` 346,798 条、`low` 322 条、
**待复核 0 条**。

### 8.4.5 性能：索引与"合并查询"的教训（2026-11-24）

#### 加了三条索引，收益有实测数据

| 查询 | 加索引前 | 加索引后 | 提升 |
|---|---:|---:|---|
| 待复核计数 `verdict IN ('high','mid')` | 115.9 ms | **0.90 ms** | 129× |
| 概览趋势 `kind=? AND ts>=?` | 119.5 ms | **19.5 ms** | 6.1× |
| 报表分组 `GROUP BY kind` | 172.2 ms | **31.1 ms** | 5.5× |
| 哈希统计 `hash IS NOT NULL` | 112.5 ms | **2.4 ms** | 47× |

索引定义见 `db.rs` 的 `SCHEMA_SQL`：`ix_changes_verdict_ts`、`ix_changes_kind_ts`、
`ix_baseline_hash`（部分索引）。代价：库体积 +20 MB（47 万行时）。

> 注意：**索引随建表语句生效，但不是免费的** —— 47 万行的库里首次建索引
> 要 ~15 秒（在 `Db::open` 里同步执行）。已经瘦身过的库（几千条）瞬间完成。

#### 反例：合并查询反而更慢

2026-11-24 试过把 `trend14`（14 条查询）和 `series9`（9 条查询）各合并成
一条 `GROUP BY date(...)`，**实测慢了 9 倍**：

| 实现 | 47 万行耗时 |
|---|---:|
| 14 条 `WHERE ts>=? AND ts<?` | **8.8 ms** |
| 1 条 `GROUP BY date(ts/1000,...)` | 78.9 ms |

原因：`ix_changes_ts` 让每条查询都是**索引范围扫描**（只读那一小段），
而 `GROUP BY` 带函数表达式无法利用索引，必须全表扫 + 逐行算函数。

> **教训：判断快慢的依据是"能否用上索引"，不是 SQL 条数。**
> 改这类查询前先跑 `EXPLAIN QUERY PLAN`，别凭直觉合并。

### 8.4.6 数据库瘦身：默认扫描范围从全盘改为常用目录（2026-11-24）

**动机**：全盘扫 `C:\` 在真实机器上 49.8 万条 → 库 308 MB、首轮 100 秒、
概览页刷新卡顿。开发调试时每改一行代码都要等这么久。

**改法**：`scan.root` 支持**多路径**（换行分隔），默认改成 5 个常用目录：

```
%USERPROFILE%\Desktop
%USERPROFILE%\Documents
%USERPROFILE%\Downloads
%USERPROFILE%\Pictures
%USERPROFILE%\AppData\Local\Temp
```

`%USERPROFILE%` 由 `settings::expand_placeholders` 在 `with_defaults` 时替换成
真实路径（写死用户名在别人机器上会失效）。

**实测效果**（同一台机器）：

| 指标 | 全盘 | 常用目录 |
|---|---:|---:|
| baseline 条目 | 498,524 | **378** |
| 数据库大小 | 308.1 MB | **0.28 MB** |
| 首轮扫描 | ~100 秒 | **~2 秒** |
| 监控目录数 | 1 | 5 |

**连带的三个必要改动**（缺一不可，否则会出问题）：

1. **多目录监控**：`monitor::run_monitor` 改成每个目录一个
   `ReadDirectoryChangesW` + 一个读线程。之前它把整个多行字符串当单路径
   传给 `CreateFileW`，直接挂不上（日志 `无法监控目录`）。
2. **切根自动重建基线**：`pt_set_setting("scan.root")` 现在会清空
   `baseline`/`changes`/`scan_log` 并 `VACUUM`。不清的话，旧基线里的
   45 万条会被下一轮 diff 全判成"已删除"，瞬间刷出 45 万条假变更。
3. **基线为空时启动即扫**：以前启动后要等定时器（默认 10 分钟）或手动点。
   现在 `pt_init` 检测 `baseline_count()==0` 就延后 1.2 秒自动扫一次
   （让 UI 先画出来）。

**要恢复全盘扫描**：设置页把扫描根改成 `C:\` 即可，其余逻辑自动跟随。

---

## 9. 只想验证 Rust（最快路径）

不装 Skia、不编 C++，5 分钟确认后端没问题：

```powershell
cd "<ROOT>\rust"
cargo build --release
cargo test --lib --release
```

两件事都过 = 后端和工程配置是对的，剩下的问题全在 Skia / C++ 那一侧。

### 验证调度器是否真的在工作

```powershell
# 1) 用一个独立小库，把扫描根指向小目录、间隔设成 5 秒
#    （插 settings 表：scan.root / scan.interval_sec）
.\PanTrace.exe --db D:\Temp\pt\index.db

# 2) 看日志里是否周期性出现（间隔 ≈ scan.interval_sec）
#    [sched] 已排入一次自动扫描（timer）
#    [scan ] 自动扫描开始（timer）
#    [scan ] 扫描完成：…

# 3) 在扫描根里造一个文件，看是否由监控驱动（不等定时器）
#    [sched] 已排入一次自动扫描（monitor）
```

只要日志里出现过 `自动扫描开始（timer）` 和 `（monitor）` 两种来源，
定时扫描与监控驱动就都是通的。两者都不出现 = 调度器没起来，查 `pt_init` 日志。
