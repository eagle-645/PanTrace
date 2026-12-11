# Package script: produce two release artifacts
#
#   1. PanTrace-<ver>-setup.exe      -- single-file installer (Inno Setup)
#   2. PanTrace-<ver>-portable.zip   -- unzip-and-run (multi-file, NOT a single exe)
#
# Target users:
#   * setup.exe    for people who want Start Menu shortcuts + an uninstall entry
#   * portable.zip for people who unzip to a USB stick, no registry writes
#
# Usage:
#   .\scripts\package.ps1                 # build both
#   .\scripts\package.ps1 -Only portable   # skip installer (no Inno Setup installed)
#   .\scripts\package.ps1 -Only setup
#
# Prerequisites:
#   * PanTrace.exe exists in repo root (run scripts\build.ps1 first)
#   * For the installer: Inno Setup 6 (ISCC.exe). Common install paths are probed,
#     or pass -IsccPath explicitly.
#
# NOTE: this file is intentionally pure ASCII. Windows PowerShell 5.1 reads .ps1
# as the OEM code page (GBK on zh-CN), so non-ASCII text here would be mangled and
# even break parsing. Keep it ASCII.

param(
    [ValidateSet("both", "setup", "portable")]
    [string]$Only = "both",
    [string]$IsccPath = "",
    [switch]$IncludeFonts
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    # Version comes from Cargo.toml so there is a single source of truth
    $ver = "0.3.0"
    $cargo = Join-Path $root "rust\Cargo.toml"
    if (Test-Path $cargo) {
        $m = Select-String -Path $cargo -Pattern '^\s*version\s*=\s*"([^"]+)"' | Select-Object -First 1
        if ($m) { $ver = $m.Matches[0].Groups[1].Value }
    }
    Write-Host "==> version: $ver"

    if (!(Test-Path "PanTrace.exe")) {
        throw "PanTrace.exe not found. Run scripts\build.ps1 first."
    }

    # Stage tree for the portable build.
    #
    # The zip contains ONE top-level folder named PanTrace\ that holds
    # exe / config / README side by side, plus empty data\ and log\. The program
    # treats "directory containing the exe" as the app root, so one extra level
    # is safe as long as config.json and data\ stay next to the exe.
    # This keeps unzip tidy: no loose files scattered into the target folder.
    $stage = Join-Path $root "dist-portable"
    if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
    $appDir = Join-Path $stage "PanTrace"
    New-Item -ItemType Directory -Force -Path $appDir | Out-Null

    Copy-Item "PanTrace.exe" $appDir
    Copy-Item "config.json" $appDir
    Copy-Item "README.md" $appDir
    if (Test-Path "LICENSE") { Copy-Item "LICENSE" $appDir }
    # fonts\ is NOT bundled by default. The UI now defaults to the system font
    # (Microsoft YaHei UI), and those subset fonts are ~48 MB -- including them
    # would turn a 2.7 MB portable package into a 43 MB one for no benefit.
    # Pass -IncludeFonts only if you specifically want the design font shipped.
    if ($IncludeFonts -and (Test-Path "fonts")) {
        Copy-Item "fonts" (Join-Path $appDir "fonts") -Recurse
        $fb = [math]::Round((Get-ChildItem (Join-Path $appDir "fonts") -Recurse -File |
                             Measure-Object Length -Sum).Sum / 1MB, 1)
        Write-Host "    bundled fonts: $fb MB"
    }
    # Compress-Archive silently drops empty directories, so put a tiny keep-file
    # in each one. Without it the portable zip would ship with no data\ or log\,
    # and the program would have to create them on first run (it can, but users
    # would wonder why the folder listing looks different from the installer).
    New-Item -ItemType Directory -Force -Path (Join-Path $appDir "data") | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $appDir "log") | Out-Null
    Set-Content -Path (Join-Path $appDir "data\.keep") -Value "database lives here" -Encoding ascii
    Set-Content -Path (Join-Path $appDir "log\.keep") -Value "logs rotate here" -Encoding ascii

    # Portable zip: multi-file archive, NOT a self-extracting single exe.
    # Use .NET ZipFile.CreateFromDirectory on the STAGE dir (which contains only
    # the PanTrace\ subfolder). This yields a single top-level PanTrace\ folder
    # with real files inside. Compress-Archive -Path <folder> was tried first but
    # it stored the folder itself as empty directory entries -- broken archive.
    if ($Only -eq "both" -or $Only -eq "portable") {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = Join-Path $root "PanTrace-$ver-portable.zip"
        if (Test-Path $zip) { Remove-Item $zip -Force }
        [System.IO.Compression.ZipFile]::CreateFromDirectory(
            $stage, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $false)
        $mb = [math]::Round((Get-Item $zip).Length / 1MB, 2)
        Write-Host "==> portable: PanTrace-$ver-portable.zip  ($mb MB)"
    }

    # Single-file installer via Inno Setup
    if ($Only -eq "both" -or $Only -eq "setup") {
        if (!$IsccPath) {
            $cands = @(
                "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
                "C:\Program Files\Inno Setup 6\ISCC.exe",
                (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe"),
                "C:\Program Files (x86)\Inno Setup 5\ISCC.exe"
            )
            foreach ($c in $cands) {
                if (Test-Path $c) { $IsccPath = $c; break }
            }
        }
        if (!$IsccPath -or !(Test-Path $IsccPath)) {
            Write-Warning "ISCC.exe (Inno Setup 6) not found; skipping installer."
            Write-Warning "Install with: winget install --id JRSoftware.InnoSetup -e"
        } else {
            Write-Host "==> compiling installer (ISCC: $IsccPath)"
            # Pass the version in: the .iss no longer hardcodes it, so bumping
            # rust/Cargo.toml flows through to the setup filename automatically.
            # (Hardcoding it there used to break every version bump: package.ps1
            # looked for PanTrace-<new>-setup.exe while ISCC emitted -0.1.0-. )
            $parts = $ver.Split("."); while ($parts.Count -lt 4) { $parts += "0" }
            $quad = ($parts[0..3] -join ".")
            & $IsccPath "/DMyAppVersion=$ver" "/DMyAppFileVersion=$quad" "installer\PanTrace.iss" | Out-Null
            if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed (exit=$LASTEXITCODE)" }
            $setup = Join-Path $root "installer\dist-installer\PanTrace-$ver-setup.exe"
            if (!(Test-Path $setup)) {
                $got = Get-ChildItem (Join-Path $root "installer\dist-installer") -Filter "*-setup.exe" -ErrorAction SilentlyContinue |
                       ForEach-Object { $_.Name }
                throw "compile finished but $setup is missing (found: $($got -join ', '))"
            }
            Copy-Item $setup $root -Force
            $mb = [math]::Round((Get-Item $setup).Length / 1MB, 2)
            Write-Host "==> installer: PanTrace-$ver-setup.exe  ($mb MB)"
        }
    }
    # Also drop the artifacts into release\ so there is exactly one folder to
    # grab deliverables from (CI only reads the repo root, so this is local-only).
    $relDir = Join-Path $root "release"
    if (Test-Path $root -PathType Container) {
        New-Item -ItemType Directory -Force -Path $relDir | Out-Null
        Get-ChildItem $root -Filter "PanTrace-$ver-*" -File | ForEach-Object {
            Copy-Item $_.FullName $relDir -Force
        }
    }

    Write-Host ""
    Write-Host "==========================================="
    Write-Host " Packaging done"
    Get-ChildItem $root -Filter "PanTrace-$ver-*" | ForEach-Object {
        Write-Host ("  {0}  {1} MB" -f $_.Name, [math]::Round($_.Length / 1MB, 2))
    }
    if (Test-Path $relDir) { Write-Host "  (copied to release\)" }
    Write-Host "==========================================="
} finally {
    Pop-Location
}
