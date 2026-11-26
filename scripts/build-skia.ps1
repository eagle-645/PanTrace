# Build Skia static library for PanTrace
# IMPORTANT: this file must stay PURE ASCII.
#   Windows PowerShell 5.1 decodes .ps1 as ANSI/GBK; any UTF-8 Chinese text
#   corrupts quote pairing and produces bogus "missing terminator" parse errors.
# Usage (PowerShell 7 or 5.1 both fine):
#   .\scripts\build-skia.ps1
#   .\scripts\build-skia.ps1 -SkiaVersion chrome/m130
# NOTE: the real branch name is "chrome/m130". Plain "m130" does not exist
#       on either gitee or github. A plain number is auto-prefixed below.

param(
    [string]$SkiaVersion = "chrome/m130",
    # Empty = auto. Auto order (see below):
    #   CI (GITHUB_ACTIONS=true) -> github first, because GitHub runners cannot
    #                               resolve gitee.com (verified 2026-11-26:
    #                               "Could not resolve host: gitee.com")
    #   local                    -> gitee first (fast in mainland China)
    # Override with -SkiaRepo if you have a proxy and prefer a specific mirror.
    [string]$SkiaRepo = "",
    [switch]$SkipDeps,
    # Pass this if gn.exe cannot be downloaded here: -GnExe D:\tools\gn.exe
    [string]$GnExe = "",
    [string]$Root = (Split-Path -Parent $PSScriptRoot)
)

# Native tools write progress to stderr; under "Stop" Windows PowerShell 5.1
# turns that into a terminating NativeCommandError. Rely on $LASTEXITCODE.
$ErrorActionPreference = "Continue"
$third = Join-Path $Root "third_party"
$skia  = Join-Path $third "skia"
$tools = Join-Path $third "tools"

# Some environments ship a trimmed PATH that lacks System32, which makes even
# cmd.exe unresolvable. Repair it defensively before anything else.
$sys32 = Join-Path $env:SystemRoot "System32"
if ($env:PATH -notlike "*$sys32*") {
    $env:PATH = "$sys32;$env:PATH"
    Write-Host "==> PATH repaired (System32 was missing)"
}

# Always call the command processor by absolute path, never by bare name.
$cmdExe = $env:ComSpec
if (!$cmdExe -or !(Test-Path $cmdExe)) {
    $cmdExe = Join-Path $sys32 "cmd.exe"
}

Write-Host "==> Skia target : $SkiaVersion"
Write-Host "==> Project root: $Root"

New-Item -ItemType Directory -Force -Path $third | Out-Null
New-Item -ItemType Directory -Force -Path $tools | Out-Null

# ------------------------------------------------------------------ helpers

function Find-VsPath {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $p = & $vswhere -latest -products * `
             -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
             -property installationPath 2>$null
        if ($p) { return ($p | Select-Object -First 1).Trim() }
    }
    return $null
}

function Resolve-Python {
    # Store stub returns 9009, so probe with -c instead of --version.
    foreach ($cand in @('python', 'python3')) {
        $exe = Get-Command $cand -ErrorAction SilentlyContinue
        if ($exe) {
            & $exe.Source -c "print(1)" 2>$null | Out-Null
            if ($LASTEXITCODE -eq 0) { return @{ Exe = $exe.Source; Args = @() } }
        }
    }
    $py = Get-Command py -ErrorAction SilentlyContinue
    if ($py) {
        & $py.Source -3 -c "print(1)" 2>$null | Out-Null
        if ($LASTEXITCODE -eq 0) { return @{ Exe = $py.Source; Args = @('-3') } }
    }
    return $null
}

# ------------------------------------------------------------------ preflight

Write-Host ""
Write-Host "==> Dependency check"

$git = Get-Command git -ErrorAction SilentlyContinue
if (!$git) {
    Write-Host ""
    Write-Host "ERROR: git not found." -ForegroundColor Red
    Write-Host "  winget install --id Git.Git -e --accept-package-agreements --accept-source-agreements"
    Write-Host "  Then CLOSE and REOPEN the terminal."
    exit 1
}
Write-Host ("    git    : " + $git.Source)

$python = Resolve-Python
if (!$python) {
    Write-Host ""
    Write-Host "ERROR: no usable Python (the one on PATH is the Microsoft Store stub)." -ForegroundColor Red
    Write-Host "  winget install --id Python.Python.3.12 -e --accept-package-agreements --accept-source-agreements"
    Write-Host "  Then CLOSE and REOPEN the terminal."
    Write-Host "  If 'python' still returns 9009, disable the alias:"
    Write-Host "    Settings > Apps > Advanced app settings > App execution aliases > turn off python.exe"
    exit 1
}
Write-Host ("    python : " + $python.Exe + " " + ($python.Args -join ' '))

# gn wants a bare executable path in --script-executable. If we resolved the
# 'py' launcher (-3), ask it for the real python.exe path.
$scriptPy = $python.Exe
if ($python.Args -and $python.Args.Count -gt 0) {
    $real = & $python.Exe @($python.Args) -c "import sys;print(sys.executable)" 2>$null
    if ($LASTEXITCODE -eq 0 -and $real) {
        $scriptPy = ($real | Select-Object -First 1).Trim()
    }
}
Write-Host ("    py exe : " + $scriptPy)

$vsPath = Find-VsPath
if ($vsPath) {
    Write-Host ("    VS     : " + $vsPath)
} else {
    Write-Host "    WARN: MSVC not found; Skia needs cl.exe." -ForegroundColor Yellow
}

# ninja : prefer the copy shipped with Visual Studio
$ninjaCmd = $null
if ($vsPath) {
    $vsNinja = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    if (Test-Path $vsNinja) { $ninjaCmd = $vsNinja }
}
if (!$ninjaCmd) {
    $n = Get-Command ninja -ErrorAction SilentlyContinue
    if ($n) { $ninjaCmd = $n.Source }
}
if (!$ninjaCmd) {
    Write-Host "==> ninja not found, installing via pip..."
    & $python.Exe @($python.Args) -m pip install --quiet ninja
    $n = Get-Command ninja -ErrorAction SilentlyContinue
    if ($n) { $ninjaCmd = $n.Source }
}
if (!$ninjaCmd) {
    Write-Host "ERROR: ninja unavailable. Run: python -m pip install ninja" -ForegroundColor Red
    exit 1
}
Write-Host ("    ninja  : " + $ninjaCmd)

# Load MSVC environment (cl.exe / link.exe / include paths)
if ($vsPath) {
    $vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
    if (Test-Path $vcvars) {
        Write-Host "==> Loading MSVC environment (vcvars64)..."

        # Method 1: the VS-provided PowerShell launcher (no external process needed)
        $devShell = Join-Path $vsPath "Common7\Tools\Launch-VsDevShell.ps1"
        $loaded = $false
        if (Test-Path $devShell) {
            try {
                & $devShell -VsInstallPath $vsPath -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
                $loaded = $true
                Write-Host "    via Launch-VsDevShell"
            } catch {
                Write-Host "    Launch-VsDevShell failed, falling back to vcvars64..." -ForegroundColor Yellow
            }
        }

        # Method 2: dump env from vcvars64.bat
        if (!$loaded) {
            $dump = & $cmdExe /c "`"$vcvars`" >nul 2>&1 && set"
            if ($LASTEXITCODE -eq 0 -and $dump) {
                foreach ($line in $dump) {
                    $i = $line.IndexOf('=')
                    if ($i -gt 0) {
                        $k = $line.Substring(0, $i)
                        $v = $line.Substring($i + 1)
                        Set-Item -Path ("env:" + $k) -Value $v -ErrorAction SilentlyContinue
                    }
                }
                Write-Host "    via vcvars64"
            } else {
                Write-Host "    WARN: could not load MSVC environment" -ForegroundColor Yellow
            }
        }
    }
}

if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    Write-Host "    WARN: cl.exe still not on PATH." -ForegroundColor Yellow
    Write-Host "          If the build fails, rerun inside 'x64 Native Tools Command Prompt'." -ForegroundColor Yellow
}

Write-Host ""

# ------------------------------------------------------------------ existing?

$lib = Join-Path $skia "out/Release/skia.lib"
if (Test-Path $lib) {
    Write-Host "==> skia.lib already present, nothing to do."
    Write-Host ("    " + $lib)
    exit 0
}

# ------------------------------------------------------------------ clone

if (!(Test-Path (Join-Path $skia ".git"))) {
    # Build the candidate repo list.
    #
    # Why a list: the two mirrors work in opposite environments --
    #   gitee.com/mirrors/skia  fast in mainland China, DNS fails on GitHub runners
    #   github.com/google/skia  reachable from GitHub Actions, slow in mainland
    # So try the environment-appropriate one first, then fall back to the other
    # instead of dying on a DNS error (that is exactly what broke CI before).
    $isCI = ($env:GITHUB_ACTIONS -eq "true")
    if ($SkiaRepo) {
        $repos = @($SkiaRepo)
    } elseif ($isCI) {
        $repos = @("https://github.com/google/skia.git",
                   "https://gitee.com/mirrors/skia.git")
    } else {
        $repos = @("https://gitee.com/mirrors/skia.git",
                   "https://github.com/google/skia.git")
    }

    Write-Host ("==> Cloning Skia (shallow)")
    if ($isCI) {
        Write-Host ("    environment : CI (GITHUB_ACTIONS=true)")
    } else {
        Write-Host ("    environment : local")
    }
    Write-Host ("    branch      : " + $SkiaVersion)

    # Accept both "m130" and "chrome/m130"; the upstream branch is chrome/m130.
    $branches = @()
    if ($SkiaVersion -like "*/*") {
        $branches += $SkiaVersion
    } else {
        $branches += ("chrome/" + $SkiaVersion)
        $branches += $SkiaVersion
    }

    $cloned = $false
    $usedRepo = ""
    foreach ($repo in $repos) {
        if ($cloned) { break }
        Write-Host ("    repo        : " + $repo)
        foreach ($br in $branches) {
            Write-Host ("    trying branch: " + $br)
            $env:GIT_TERMINAL_PROMPT = "0"   # never block waiting for credentials
            git clone --depth 1 --branch $br $repo $skia
            if ($LASTEXITCODE -eq 0) {
                $cloned = $true
                $usedRepo = $repo
                break
            }
            # Remove any half-created directory before the next attempt.
            if (Test-Path $skia) {
                Remove-Item $skia -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
        if (!$cloned) {
            Write-Host ("    WARN: " + $repo + " clone failed, trying next mirror") -ForegroundColor Yellow
        }
    }

    if (!$cloned) {
        Write-Host ""
        Write-Host "ERROR: git clone failed on every mirror." -ForegroundColor Red
        Write-Host "  Repos tried:"
        foreach ($repo in $repos) { Write-Host ("    - " + $repo) }
        Write-Host ""
        Write-Host "  Check in this order:"
        Write-Host "  1) Branch name: the real branch is 'chrome/m130'."
        Write-Host "     Verify with: git ls-remote --heads <repo>"
        Write-Host "  2) DNS: 'Could not resolve host' means this machine cannot reach that"
        Write-Host "     domain. GitHub runners cannot resolve gitee.com -- CI must use the"
        Write-Host "     github upstream (the workflow passes it explicitly)."
        Write-Host "  3) Proxy (mainland local machines):"
        Write-Host "       `$env:HTTPS_PROXY = 'http://127.0.0.1:7890'"
        Write-Host "       `$env:HTTP_PROXY  = 'http://127.0.0.1:7890'"
        Write-Host "  4) Clone manually, then rerun this script:"
        Write-Host ("       git clone --depth 1 --branch chrome/m130 <repo> `"" + $skia + "`"")
        Write-Host ""
        exit 1
    }
    Write-Host ("    OK          : " + $usedRepo)
} else {
    Write-Host "==> Skia repo already exists, reusing."
}

Push-Location $skia
try {
    if (!$SkipDeps) {
        Write-Host "==> Syncing third-party deps (downloads a few hundred MB from googlesource)..."
        Write-Host "    Note: this step also needs access to chromium.googlesource.com."
        & $python.Exe @($python.Args) tools/git-sync-deps
        if ($LASTEXITCODE -ne 0) {
            Write-Host ""
            Write-Host "WARN: git-sync-deps failed." -ForegroundColor Yellow
            Write-Host "  This means some third-party sources were unreachable."
            Write-Host "  The build may still succeed because our gn args disable"
            Write-Host "  png / jpeg / webp / icu / harfbuzz / expat / svg / pdf / gpu."
            Write-Host "  Continuing to gn gen; if it complains about missing files,"
            Write-Host "  set a proxy and rerun, or pass -SkipDeps to skip this step."
            Write-Host ""
        }
    } else {
        Write-Host "==> SkipDeps: not syncing third-party sources."
    }

    # -------------------------------------------------------------- gn
    # gn.exe is a separate CIPD download. Resolve it from, in order:
    #   -GnExe argument / already downloaded / PATH / CIPD download.
    $gnExe = $null
    if ($GnExe -and (Test-Path $GnExe)) { $gnExe = (Resolve-Path $GnExe).Path }
    if (!$gnExe) {
        $localGn = Join-Path $tools "gn/gn.exe"
        if (Test-Path $localGn) { $gnExe = $localGn }
    }
    if (!$gnExe) {
        $g = Get-Command gn -ErrorAction SilentlyContinue
        if ($g) { $gnExe = $g.Source }
    }
    if (!$gnExe) {
        Write-Host "==> Downloading prebuilt gn..."
        $zip = Join-Path $tools "gn.zip"
        $dest = Join-Path $tools "gn"
        try {
            Invoke-WebRequest -UseBasicParsing -TimeoutSec 60 `
                -Uri "https://chrome-infra-packages.appspot.com/dl/gn/gn/windows-amd64/+/latest" `
                -OutFile $zip
            Expand-Archive -Path $zip -DestinationPath $dest -Force
            Remove-Item $zip -Force
            $candidate = Join-Path $dest "gn.exe"
            if (Test-Path $candidate) { $gnExe = $candidate }
        } catch {
            Write-Host "    WARN: gn download failed: $($_.Exception.Message)" -ForegroundColor Yellow
        }
    }
    if (!$gnExe -or !(Test-Path $gnExe)) {
        Write-Host ""
        Write-Host "ERROR: gn.exe unavailable. The CIPD server is often blocked in mainland China." -ForegroundColor Red
        Write-Host "  Option 1 - use a proxy, then rerun:"
        Write-Host "      `$env:HTTPS_PROXY = 'http://127.0.0.1:7890'"
        Write-Host "      `$env:HTTP_PROXY  = 'http://127.0.0.1:7890'"
        Write-Host "  Option 2 - obtain gn.exe yourself and pass its path:"
        Write-Host "      .\scripts\build-skia.ps1 -SkipDeps -GnExe 'D:\tools\gn.exe'"
        Write-Host "  (put it at third_party\tools\gn\gn.exe and it will be found automatically)"
        Write-Host ""
        exit 1
    }
    Write-Host ("    gn     : " + $gnExe)

    # -------------------------------------------------------------- gn gen
    # Disable every third-party codec so -SkipDeps can actually work:
    # no zlib, no png/jpeg/webp, no wuffs, no ICU, no HarfBuzz, no expat,
    # no SVG/PDF/Skottie, no GPU/Dawn/SPIRV, no tools.
    # Argument names below are the real ones in chrome/m130's gn/skia.gni.
    Write-Host "==> Running gn gen..."
    # NOTE: do NOT pass --args=... on the command line. Native-argument
    # quoting mangles extra_cflags=["/MT"] and gn dies with "Invalid token".
    # Writing args.gn and letting gn read it is the supported path.
    $gnArgLines = @(
        'is_official_build=true'
        'is_component_build=false'
        'skia_enable_gpu=false'
        'skia_enable_tools=false'
        'skia_enable_pdf=false'
        'skia_enable_svg=false'
        'skia_enable_skottie=false'
        'skia_enable_spirv_validation=false'
        'skia_enable_fontmgr_win=true'
        'skia_use_expat=false'
        'skia_use_harfbuzz=false'
        'skia_use_icu=false'
        'skia_use_icu4x=false'
        'skia_use_client_icu=false'
        'skia_use_libgrapheme=false'
        'skia_use_libpng_decode=false'
        'skia_use_libpng_encode=false'
        'skia_use_libjpeg_turbo_decode=false'
        'skia_use_libjpeg_turbo_encode=false'
        'skia_use_libwebp_decode=false'
        'skia_use_libwebp_encode=false'
        'skia_use_libavif=false'
        'skia_use_libjxl_decode=false'
        'skia_use_libheif=false'
        'skia_use_dng_sdk=false'
        'skia_use_wuffs=false'
        'skia_use_zlib=false'
        'skia_use_gl=false'
        'skia_use_angle=false'
        'skia_use_dawn=false'
        'skia_use_perfetto=false'
        'skia_use_piex=false'
        'skia_use_lua=false'
        'extra_cflags=["/MT"]'
    )

    # Pin the Windows toolchain explicitly. Otherwise gn runs
    # //gn/find_msvc.py through "python3", and the Microsoft Store stub on
    # PATH wins the lookup -> "Python was not found; run without arguments
    # to install from the Microsoft Store".
    if ($vsPath) {
        $vcDir = Join-Path $vsPath "VC"
        if (Test-Path $vcDir) {
            $gnArgLines += ('win_vc="' + ($vcDir -replace '\\', '/') + '"')
            $msvcRoot = Join-Path $vcDir "Tools\MSVC"
            if (Test-Path $msvcRoot) {
                $mv = Get-ChildItem $msvcRoot -Directory -ErrorAction SilentlyContinue |
                       Sort-Object Name -Descending | Select-Object -First 1
                if ($mv) { $gnArgLines += ('win_toolchain_version="' + $mv.Name + '"') }
            }
        }
    }
    $sdkRoots = @("C:\Program Files (x86)\Windows Kits\10\Include")
    if ($vsPath) { $sdkRoots += (Join-Path $vsPath "Windows Kits\10\Include") }
    foreach ($sr in $sdkRoots) {
        if ($sr -and (Test-Path $sr)) {
            $sv = Get-ChildItem $sr -Directory -ErrorAction SilentlyContinue |
                   Where-Object { $_.Name -match '^10\.' } |
                   Sort-Object Name -Descending | Select-Object -First 1
            if ($sv) {
                $gnArgLines += ('win_sdk_version="' + $sv.Name + '"')
                break
            }
        }
    }

    $outDir = "out/Release"
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    $argsFile = Join-Path $outDir "args.gn"
    Set-Content -Path $argsFile -Value ($gnArgLines -join "`r`n") -Encoding ASCII
    Write-Host ("    args   : " + $argsFile)

    # --script-executable: force gn's exec_script() to use the real Python,
    # never the Store stub.
    & $gnExe gen ("--script-executable=" + $scriptPy) $outDir
    if ($LASTEXITCODE -ne 0) { throw "gn gen failed" }

    # -------------------------------------------------------------- ninja
    Write-Host "==> Building skia (40-90 min on first run)..."
    & $ninjaCmd -C out/Release skia
    if ($LASTEXITCODE -ne 0) { throw "ninja build failed" }

    if (!(Test-Path "out/Release/skia.lib")) { throw "skia.lib was not produced" }
    $mb = [math]::Round((Get-Item "out/Release/skia.lib").Length / 1MB, 1)
    Write-Host ""
    Write-Host "==> DONE. skia.lib = $mb MB"
    Write-Host ("    " + (Resolve-Path "out/Release/skia.lib"))
}
finally {
    Pop-Location
}
