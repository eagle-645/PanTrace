










param(
    [string]$Root = "D:\新建文件夹\临时文件存放点\AI\PanTrace",
    [switch]$Apply
)

$ErrorActionPreference = "Stop"

$targets = @(
    @("cpp\screen_report.cpp",   112),
    @("cpp\screen_report.cpp",   580),
    @("cpp\screen_report.cpp",   320),
    @("cpp\screen_overview.cpp",  511),
    @("cpp\screen_overview.cpp",  530),
    @("cpp\screen_overview.cpp",  552),
    @("cpp\screen_overview.cpp",  701),
    @("cpp\screen_overview.cpp",  989),
    @("cpp\screen_overview.cpp", 1267),
    @("cpp\screen_overview.cpp", 1489),
    @("cpp\screen_overview.cpp", 1662),
    @("cpp\screen_review.cpp",    122),
    @("cpp\screen_review.cpp",    461),
    @("cpp\screen_review.cpp",    479),
    @("cpp\screen_review.cpp",    533),
    @("cpp\screen_scan.cpp",       59),
    @("cpp\screen_scan.cpp",      177),
    @("cpp\screen_list.cpp",      213),
    @("cpp\screen_settings.cpp",   93)
)

$changed = 0
$skipped = 0

foreach ($t in $targets) {
    $rel = $t[0]
    $lineno = [int]$t[1]
    $path = Join-Path $Root $rel
    $lines = [System.IO.File]::ReadAllLines($path, [System.Text.Encoding]::UTF8)

    $idx = $lineno - 1
    if ($idx -ge $lines.Count) {
        Write-Warning "${rel}:${lineno} out of range"
        $skipped++
        continue
    }

    $line = $lines[$idx]
    if ($line -match 'i18n::translate') {
        Write-Host "  skip (done): ${rel}:${lineno}"
        $skipped++
        continue
    }


    $new = [regex]::Replace($line,
        'snprintf\((\w+), sizeof \1, "((?:[^"\\]|\\.)*)"',
        { param($m) 'snprintf(' + $m.Groups[1].Value + ', sizeof ' + $m.Groups[1].Value +
                    ', i18n::translate("' + $m.Groups[2].Value + '").c_str()' })

    if ($new -eq $line) {
        Write-Warning "${rel}:${lineno} no snprintf match: $($line.Trim())"
        $skipped++
        continue
    }

    $lines[$idx] = $new
    if ($Apply) {
        [System.IO.File]::WriteAllLines($path, $lines, (New-Object System.Text.UTF8Encoding $false))
    }
    Write-Host "  OK ${rel}:${lineno}"
    Write-Host "      old: $($line.Trim())"
    Write-Host "      new: $($new.Trim())"
    $changed++
}

Write-Host ""
Write-Host "changed=$changed skipped=$skipped apply=$Apply"

