; ────────────────────────────────────────────────────────────────
; 盘迹 PanTrace · 安装包脚本（Inno Setup 6）
;
; 产出：PanTrace-<版本>-setup.exe —— **单文件安装程序**
;   1. 用户双击即可安装（可选目录、开始菜单、桌面快捷方式）
;   2. 卸载走系统「应用和功能」，会删掉快捷方式与安装目录
;
; 与「解压即用」包的区别：
;   · 本脚本产出的是**单文件 .exe 安装器**（内含压缩后的全部文件）
;   · 解压即用包由 CI 里的 Compress-Archive 单独生成（多文件 zip，不是单文件）
;
; 设计取舍：
;   · 默认装到 %LOCALAPPDATA%\Programs\PanTrace —— 免 UAC 提权，普通用户能装
;   · data\ / log\ 不预置内容，只建空目录；软件自己会往里写
;   · 卸载不删用户数据（data\index.db 是用户资产），只在提示里说明
; ────────────────────────────────────────────────────────────────

#define MyAppName "盘迹 PanTrace"
#define MyAppNameEn "PanTrace"

; 版本号**不再写死**。
;
; 默认值 0.1.0 只是"直接双击 .iss 编译"时的兜底；正常路径由 scripts/package.ps1
; 从 rust/Cargo.toml 读出后传进来：
;     ISCC.exe /DMyAppVersion=0.1.16 installer\PanTrace.iss
;
; 之前这里硬编码 0.1.0，导致"改了 Cargo.toml 版本 → package.ps1 找 0.1.1-setup.exe
; 但 ISCC 产出的是 0.1.0-setup.exe → 报 missing"。
#ifndef MyAppVersion
  #define MyAppVersion "0.1.16"
#endif
; Windows 文件属性里的"文件版本"必须是 a.b.c.d 四段数字，由 package.ps1
; 从 0.1.16 补成 0.1.16.0 后传进来（不传则用下面默认值兜底）
#ifndef MyAppFileVersion
  #define MyAppFileVersion "0.1.16.0"
#endif
#define MyAppPublisher "PanTrace"
#define MyAppExeName "PanTrace.exe"
#define MyAppId "{{8F3C2A41-6D5E-4B97-9C1A-2E7D4B8F5A30}}"

[Setup]
AppId={#MyAppId}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
; 让右键属性里也有版本号（默认只写 ProductVersion，FileVersion 会是空的）
VersionInfoVersion={#MyAppFileVersion}
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}
VersionInfoCompany={#MyAppPublisher}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\Programs\{#MyAppNameEn}
DefaultGroupName={#MyAppName}
; 允许普通用户安装，不弹 UAC
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
; 源文件相对于仓库根（.iss 在 installer\ 下）
SourceDir=..
OutputDir=installer\dist-installer
OutputBaseFilename=PanTrace-{#MyAppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; 64 位程序装在 64 位目录下
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; 关掉"最小化到后台仍然占着文件"导致的卸载失败
CloseApplications=yes
RestartApplications=no
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}
; 不要求管理员也能写入开始菜单
AllowNoIcons=yes
DisableProgramGroupPage=yes

; 语言：不依赖外部 .isl 文件（Inno 自带包里没有简体中文，需要单独下载）。
; 这里直接用英文默认模板 + 下方 [Messages] 覆盖成中文 —— 零外部依赖，CI 上也能编。
; 若以后把 ChineseSimplified.isl 放进 installer\ 目录，可以改成上面那种 [Languages] 写法。
[Languages]
Name: "chinesesimp"; MessagesFile: "installer\ChineseSimplified.isl"

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加任务："; Flags: checkedonce

[Files]
Source: "PanTrace.exe";  DestDir: "{app}"; Flags: ignoreversion
Source: "config.json";   DestDir: "{app}"; Flags: onlyifdoesntexist uninsneveruninstall
Source: "README.md";     DestDir: "{app}"; Flags: ignoreversion
Source: "LICENSE";       DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist

; 数据与日志只建空目录，不预置内容（用户数据不覆盖）
[Dirs]
Name: "{app}\data"; Permissions: users-modify
Name: "{app}\log";  Permissions: users-modify

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\卸载 {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "立即启动 {#MyAppName}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; 只清日志与临时产物；data\ 里的索引库是用户资产，保留
Type: filesandordirs; Name: "{app}\log"
Type: files; Name: "{app}\unins*.dat"

[Messages]
; 覆盖默认的"已安装"文案，明确说明用户数据保留
WelcomeLabel2=即将安装 [name/ver] 到你的电脑。%n%n这是一款本地文件变更追踪工具，所有数据只保存在本机，不上传任何内容。
FinishedLabel=安装完成。%n%n索引数据库位于程序目录的 data\ 文件夹，卸载时会保留。
