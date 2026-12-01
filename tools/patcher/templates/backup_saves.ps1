param(
    [string]$OutputRoot = "",
    [ValidateSet("", "cn", "en")]
    [string]$UiLang = "",
    [switch]$NonInteractive
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

if ([string]::IsNullOrWhiteSpace($UiLang)) {
    $cult = [System.Globalization.CultureInfo]::CurrentUICulture.Name
    if ($cult -match '^zh') { $UiLang = "cn" } else { $UiLang = "en" }
}
$isEn = ($UiLang -eq "en")
function Msg([string]$cn, [string]$en) { if ($isEn) { return $en } else { return $cn } }

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host (Msg "  《消逝的光芒 1》(Dying Light) 玩家存档与模组配置一键备份工具" "  Dying Light 1 - One-Click Save & Mod Config Backup Tool") -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan
Write-Host ""

if ([string]::IsNullOrWhiteSpace($OutputRoot)) { $OutputRoot = (Get-Location).Path }
$OutputRoot = $OutputRoot.Trim('"').TrimEnd('\', '/')
New-Item -ItemType Directory -Force -Path $OutputRoot | Out-Null
$OutputRoot = (Resolve-Path -LiteralPath $OutputRoot).Path

$steamDirs = New-Object System.Collections.Generic.List[string]
foreach ($reg in @("HKCU:\Software\Valve\Steam", "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam", "HKLM:\SOFTWARE\Valve\Steam")) {
    if (Test-Path $reg) {
        try {
            $p1 = (Get-ItemProperty -Path $reg -ErrorAction SilentlyContinue).SteamPath
            $p2 = (Get-ItemProperty -Path $reg -ErrorAction SilentlyContinue).InstallPath
            if ($p1) { $steamDirs.Add(($p1 -replace '/', '\')) }
            if ($p2) { $steamDirs.Add(($p2 -replace '/', '\')) }
        } catch {}
    }
}
foreach ($d in (Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
    $steamDirs.Add((Join-Path $d.Root "Steam"))
    $steamDirs.Add((Join-Path $d.Root "Program Files (x86)\Steam"))
}

$foundSources = New-Object System.Collections.Generic.List[object]
$seenPaths = @{}

function Add-SaveSource([string]$label, [string]$srcDir) {
    if ([string]::IsNullOrWhiteSpace($srcDir) -or (-not (Test-Path -LiteralPath $srcDir))) { return }
    $resolved = (Resolve-Path -LiteralPath $srcDir).Path
    $key = $resolved.ToLowerInvariant()
    if ($seenPaths.ContainsKey($key)) { return }
    $savFiles = @(Get-ChildItem -LiteralPath $resolved -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in @(".sav", ".pro") })
    if ($savFiles.Count -gt 0) {
        $seenPaths[$key] = $true
        $foundSources.Add([PSCustomObject]@{ Label=$label; SourcePath=$resolved; Files=$savFiles })
    }
}

foreach ($sd in ($steamDirs | Select-Object -Unique)) {
    $ud = Join-Path $sd "userdata"
    if (Test-Path -LiteralPath $ud) {
        foreach ($acc in (Get-ChildItem -LiteralPath $ud -Directory -ErrorAction SilentlyContinue)) {
            Add-SaveSource ("Steam_" + $acc.Name) (Join-Path $acc.FullName "239140\remote")
        }
    }
}

$myDocs = [Environment]::GetFolderPath("MyDocuments")
if ($myDocs) { Add-SaveSource "Documents_DyingLight" (Join-Path $myDocs "DyingLight\out") }

if ($foundSources.Count -eq 0) {
    Write-Host (Msg "[未找到存档] 本机未检测到《消逝的光芒 1》(AppID 239140) 存档文件 (*.sav)。" "[NO SAVES FOUND] No AppID 239140 *.sav files found on this PC.") -ForegroundColor Yellow
    exit 1
}

$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$backupRoot = Join-Path $OutputRoot "DL1_SaveBackup_$stamp"
New-Item -ItemType Directory -Force -Path $backupRoot | Out-Null

$totalCopied = 0
$totalBytes  = 0L
foreach ($src in $foundSources) {
    $subDst = Join-Path $backupRoot $src.Label
    New-Item -ItemType Directory -Force -Path $subDst | Out-Null
    Copy-Item -Path (Join-Path $src.SourcePath "*") -Destination $subDst -Recurse -Force
    foreach ($f in $src.Files) { $totalCopied++; $totalBytes += $f.Length }
    Write-Host ((Msg "[已备份存档源] " "[Backed Up] ") + $src.Label + " -> " + $src.SourcePath) -ForegroundColor Green
}

foreach ($sd in ($steamDirs | Select-Object -Unique)) {
    $cands = @((Join-Path $sd "steamapps\common\Dying Light"))
    $vdf = Join-Path $sd "steamapps\libraryfolders.vdf"
    if (Test-Path -LiteralPath $vdf) {
        foreach ($line in (Get-Content -LiteralPath $vdf -ErrorAction SilentlyContinue)) {
            if ($line -match '"path"\s+"([^"]+)"') {
                $cands += (Join-Path ($Matches[1] -replace '\\\\', '\') "steamapps\common\Dying Light")
            }
        }
    }
    foreach ($gDir in ($cands | Select-Object -Unique)) {
        foreach ($cfgRel in @("dmc5_yamato.ini", "mods\MGRR_HF_Blades\mgrr_blades.ini")) {
            $cfgP = Join-Path $gDir $cfgRel
            if (Test-Path -LiteralPath $cfgP) {
                $cfgBk = Join-Path $backupRoot "ModConfigs"
                New-Item -ItemType Directory -Force -Path $cfgBk | Out-Null
                Copy-Item -LiteralPath $cfgP -Destination (Join-Path $cfgBk (Split-Path $cfgP -Leaf)) -Force
            }
        }
    }
}

Write-Host ""
Write-Host (Msg "备份完成！共保存 $totalCopied 个存档文件至: $backupRoot" "Backup Complete! Saved $totalCopied file(s) to: $backupRoot") -ForegroundColor Green
exit 0
