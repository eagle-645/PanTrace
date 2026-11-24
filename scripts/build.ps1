# One-click build: Skia (optional) -> Rust backend -> C++ UI
# IMPORTANT: this file must stay PURE ASCII.
#   Windows PowerShell 5.1 decodes .ps1 as ANSI/GBK; UTF-8 Chinese text
#   corrupts quote pairing and yields bogus parse errors.
# Usage:
#   .\scripts\build.ps1 -SkipSkia
#   .\scripts\build.ps1

param(
    [switch]$SkipSkia,
    [string]$Configuration = "Release",
    [string]$Root = (Split-Path -Parent $PSScriptRoot)
)

# Native tools (cargo / cmake / ninja) write progress to stderr. Under
# "Stop", Windows PowerShell 5.1 turns that into a terminating NativeCommandError
# and aborts a perfectly healthy build. Use Continue and check $LASTEXITCODE.
$ErrorActionPreference = "Continue"
Push-Location $Root
try {
    # ------------------------------------------------------------ 0. tools
    # Repair trimmed PATH (some environments lack System32)
    $sys32 = Join-Path $env:SystemRoot "System32"
    if ($env:PATH -notlike "*$sys32*") { $env:PATH = "$sys32;$env:PATH" }
    $cmdExe = $env:ComSpec
    if (!$cmdExe -or !(Test-Path $cmdExe)) { $cmdExe = Join-Path $sys32 "cmd.exe" }

    if (!(Get-Command cmake -ErrorAction SilentlyContinue)) {
        Write-Host ""
        Write-Host "ERROR: cmake not found." -ForegroundColor Red
        Write-Host "  winget install --id Kitware.CMake -e --accept-package-agreements --accept-source-agreements"
        Write-Host "  Then CLOSE and REOPEN the terminal."
        exit 1
    }

    $vsPath = $null
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $p = & $vswhere -latest -products * `
             -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
             -property installationPath 2>$null
        if ($p) { $vsPath = ($p | Select-Object -First 1).Trim() }
    }

    if ($vsPath) {
        $vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
        if (Test-Path $vcvars) {
            Write-Host "==> Loading MSVC environment..."
            $devShell = Join-Path $vsPath "Common7\Tools\Launch-VsDevShell.ps1"
            $loaded = $false
            if (Test-Path $devShell) {
                try {
                    & $devShell -VsInstallPath $vsPath -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
                    $loaded = $true
                } catch { }
            }
            if (!$loaded) {
                $dump = & $cmdExe /c "`"$vcvars`" >nul 2>&1 && set"
                if ($LASTEXITCODE -eq 0 -and $dump) {
                    foreach ($line in $dump) {
                        $i = $line.IndexOf('=')
                        if ($i -gt 0) {
                            Set-Item -Path ("env:" + $line.Substring(0, $i)) `
                                     -Value $line.Substring($i + 1) -ErrorAction SilentlyContinue
                        }
                    }
                }
            }
            Write-Host "    done"
        }
    } else {
        Write-Host "WARN: MSVC not found, C++ build will fail." -ForegroundColor Yellow
    }

    # ------------------------------------------------------------ 0b. LIB / INCLUDE
    # vcvars64.bat from "Build Tools 2026" leaves LIB without the Windows SDK
    # um\x64 and ucrt\x64 directories on some machines, which makes link.exe
    # fail with LNK1181 "cannot open input file 'kernel32.lib'".
    # Patch the environment explicitly instead of trusting vcvars.
    if ($vsPath) {
        $libAdd = @()
        $incAdd = @()

        $msvcRoot = Join-Path $vsPath "VC\Tools\MSVC"
        if (Test-Path $msvcRoot) {
            $mv = Get-ChildItem $msvcRoot -Directory -ErrorAction SilentlyContinue |
                  Sort-Object Name -Descending | Select-Object -First 1
            if ($mv) {
                $libAdd += (Join-Path $mv.FullName "lib\x64")
                $incAdd += (Join-Path $mv.FullName "include")
            }
        }

        $sdkRoots = @("C:\Program Files (x86)\Windows Kits\10")
        $sdkRoots += (Join-Path $vsPath "Windows Kits\10")
        $sdkBin = $null
        foreach ($sdkRoot in $sdkRoots) {
            $libRoot = Join-Path $sdkRoot "Lib"
            if (!(Test-Path $libRoot)) { continue }
            $sv = Get-ChildItem $libRoot -Directory -ErrorAction SilentlyContinue |
                  Where-Object { $_.Name -match '^1[0-9]\.' } |
                  Sort-Object Name -Descending | Select-Object -First 1
            if ($sv) {
                $libAdd += (Join-Path $sv.FullName "ucrt\x64")
                $libAdd += (Join-Path $sv.FullName "um\x64")
                $incBase = Join-Path $sdkRoot ("Include\" + $sv.Name)
                $incAdd += (Join-Path $incBase "ucrt")
                $incAdd += (Join-Path $incBase "um")
                $incAdd += (Join-Path $incBase "shared")
                $incAdd += (Join-Path $incBase "winrt")
                $sdkBin = Join-Path $sdkRoot ("bin\" + $sv.Name + "\x64")
            }
            break
        }

        $curLib = @()
        if ($env:LIB) { $curLib = $env:LIB -split ';' }
        $addLib = @()
        foreach ($p in $libAdd) {
            if ((Test-Path $p) -and ($curLib -notcontains $p)) { $addLib += $p }
        }
        if ($addLib.Count -gt 0) {
            $env:LIB = (($addLib + $curLib) -join ';')
            Write-Host ("    LIB    += " + $addLib.Count + " paths")
        }

        $curInc = @()
        if ($env:INCLUDE) { $curInc = $env:INCLUDE -split ';' }
        $addInc = @()
        foreach ($p in $incAdd) {
            if ((Test-Path $p) -and ($curInc -notcontains $p)) { $addInc += $p }
        }
        if ($addInc.Count -gt 0) {
            $env:INCLUDE = (($addInc + $curInc) -join ';')
            Write-Host ("    INCLUDE+= " + $addInc.Count + " paths")
        }

        # rc.exe / mt.exe live in the SDK bin directory. Without it on PATH,
        # CMake configure fails with "CMAKE_MT-NOTFOUND" / RC Pass 1 failed.
        if ($sdkBin -and (Test-Path $sdkBin)) {
            $pathParts = $env:PATH -split ';'
            if ($pathParts -notcontains $sdkBin) {
                $env:PATH = "$sdkBin;$env:PATH"
                Write-Host ("    PATH   += " + $sdkBin)
            }
        }
        $rc = Get-Command rc.exe -ErrorAction SilentlyContinue
        if ($rc) {
            Write-Host ("    rc     : " + $rc.Source)
        } else {
            Write-Host "WARN: rc.exe not found; CMake configure will fail (CMAKE_MT-NOTFOUND)." -ForegroundColor Yellow
        }

        if ($env:LIB -notmatch '\\um\\x64') {
            Write-Host "WARN: LIB still has no SDK um\x64 path; link may fail on kernel32.lib" -ForegroundColor Yellow
            Write-Host "      Install the Windows 10/11 SDK from the VS Installer." -ForegroundColor Yellow
        }
    }

    $ninjaCmd = $null
    if ($vsPath) {
        $vsNinja = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
        if (Test-Path $vsNinja) { $ninjaCmd = $vsNinja }
    }
    if (!$ninjaCmd) {
        $n = Get-Command ninja -ErrorAction SilentlyContinue
        if ($n) { $ninjaCmd = $n.Source }
    }

    # ------------------------------------------------------------ 1. Skia
    if (!$SkipSkia) {
        if ($env:SKIA_ROOT) {
            Write-Host ("==> Using SKIA_ROOT=" + $env:SKIA_ROOT)
        } else {
            $lib = Join-Path $Root "third_party/skia/out/Release/skia.lib"
            if (!(Test-Path $lib)) {
                Write-Host "==> skia.lib missing, building Skia first..."
                & (Join-Path $Root "scripts/build-skia.ps1")
            } else {
                Write-Host "==> skia.lib found, skipping."
            }
        }
    } else {
        Write-Host "==> SkipSkia: assuming skia.lib already exists."
    }

    # ------------------------------------------------------------ 2. Rust
    Write-Host "==> Building Rust backend..."
    Push-Location (Join-Path $Root "rust")
    try {
        cargo build --release
        if ($LASTEXITCODE -ne 0) { throw "cargo build failed" }
    } finally { Pop-Location }

    $rlib = Join-Path $Root "rust/target/release/pantrace_core.lib"
    if (!(Test-Path $rlib)) { throw "pantrace_core.lib not produced" }

    # ------------------------------------------------------------ 3. C++
    Write-Host "==> Configuring CMake (Ninja)..."
    $buildDir = Join-Path $Root "build"
    $cfgArgs = @('-B', $buildDir, '-G', 'Ninja', ("-DCMAKE_BUILD_TYPE=" + $Configuration))
    if ($ninjaCmd) { $cfgArgs += ("-DCMAKE_MAKE_PROGRAM=" + $ninjaCmd) }
    & cmake @cfgArgs
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }

    Write-Host "==> Building C++..."
    & cmake --build $buildDir
    if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }

    # ------------------------------------------------------------ 4. check
    $exe = Join-Path $Root "PanTrace.exe"
    if (!(Test-Path $exe)) { throw "PanTrace.exe not produced" }
    $mb = [math]::Round((Get-Item $exe).Length / 1MB, 1)

    Write-Host ""
    Write-Host "==================================================="
    Write-Host " BUILD OK"
    Write-Host ("   exe  : " + $exe + "  (" + $mb + " MB)")
    Write-Host ("   data : " + (Join-Path $Root "data"))
    Write-Host ("   log  : " + (Join-Path $Root "log"))
    Write-Host "==================================================="
}
finally {
    Pop-Location
}
