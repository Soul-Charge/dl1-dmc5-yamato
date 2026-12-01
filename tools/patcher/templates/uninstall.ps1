param(
    [string]$GameRoot = "",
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

function Msg([string]$cn, [string]$en) {
    if ($isEn) { return $en } else { return $cn }
}

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host (Msg "  DL1 x DMC5 维吉尔【阎魔刀 & 幻影剑】无损卸载还原程序" "  DL1 x DMC5 Vergil [Yamato & Mirage Blades] Uninstaller") -ForegroundColor Cyan
Write-Host "============================================================" -ForegroundColor Cyan
Write-Host ""

if (Get-Process -Name "DyingLightGame" -ErrorAction SilentlyContinue) {
    Write-Host (Msg "[错误] 检测到《消逝的光芒》(DyingLightGame.exe) 正在运行！" "[ERROR] DyingLightGame.exe is currently running!") -ForegroundColor Red
    Write-Host (Msg "请先完全退出游戏，再重新双击 Uninstall_Mod.bat 进行卸载。" "Please close the game completely and run Uninstall_Mod.bat again.") -ForegroundColor Yellow
    exit 1
}

$installerDir = Split-Path -Parent $MyInvocation.MyCommand.Path

function Test-ValidDyingLightDir([string]$dir) {
    if ([string]::IsNullOrWhiteSpace($dir)) { return $false }
    return (Test-Path -LiteralPath (Join-Path $dir "DyingLightGame.exe"))
}

function Find-DyingLightRoot {
    $candidates = New-Object System.Collections.Generic.List[string]
    $steamPaths = @()
    foreach ($reg in @("HKCU:\Software\Valve\Steam", "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam", "HKLM:\SOFTWARE\Valve\Steam")) {
        if (Test-Path $reg) {
            try {
                $p1 = (Get-ItemProperty -Path $reg -ErrorAction SilentlyContinue).SteamPath
                $p2 = (Get-ItemProperty -Path $reg -ErrorAction SilentlyContinue).InstallPath
                if ($p1) { $steamPaths += ($p1 -replace '/', '\') }
                if ($p2) { $steamPaths += ($p2 -replace '/', '\') }
            } catch {}
        }
    }
    foreach ($sp in ($steamPaths | Select-Object -Unique)) {
        $candidates.Add((Join-Path $sp "steamapps\common\Dying Light"))
        $vdf = Join-Path $sp "steamapps\libraryfolders.vdf"
        if (Test-Path -LiteralPath $vdf) {
            try {
                foreach ($line in (Get-Content -LiteralPath $vdf -ErrorAction SilentlyContinue)) {
                    if ($line -match '"path"\s+"([^"]+)"') {
                        $lib = $Matches[1] -replace '\\\\', '\'
                        $candidates.Add((Join-Path $lib "steamapps\common\Dying Light"))
                    }
                }
            } catch {}
        }
    }
    foreach ($d in (Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
        $r = $d.Root
        $candidates.Add((Join-Path $r "SteamLibrary\steamapps\common\Dying Light"))
        $candidates.Add((Join-Path $r "Program Files (x86)\Steam\steamapps\common\Dying Light"))
        $candidates.Add((Join-Path $r "Steam\steamapps\common\Dying Light"))
        $candidates.Add((Join-Path $r "Games\Dying Light"))
    }
    foreach ($c in ($candidates | Select-Object -Unique)) {
        if (Test-ValidDyingLightDir $c) {
            return (Resolve-Path -LiteralPath $c).Path
        }
    }
    return ""
}

if ([string]::IsNullOrWhiteSpace($GameRoot)) {
    $detected = Find-DyingLightRoot
    if ($detected) {
        Write-Host (Msg "检测到《消逝的光芒》安装目录: $detected" "Detected Dying Light directory: $detected") -ForegroundColor Green
        if ($NonInteractive) {
            $GameRoot = $detected
        } else {
            $ans = Read-Host (Msg "直接按 [Enter] 确认卸载阎魔刀模组（保留高频刀等其他模组），或输入其他路径" "Press [Enter] to uninstall Yamato (preserving HF Blades & other mods), or paste another path")
            if ([string]::IsNullOrWhiteSpace($ans)) { $GameRoot = $detected }
            else { $GameRoot = $ans.Trim('"').Trim() }
        }
    } else {
        if ($NonInteractive) {
            Write-Host (Msg "[错误] 未指定 -GameRoot。" "[ERROR] -GameRoot not specified.") -ForegroundColor Red
            exit 1
        }
        $GameRoot = (Read-Host (Msg "请粘贴《消逝的光芒》安装目录完整路径" "Paste the full path to your Dying Light directory")).Trim('"').Trim()
    }
}

if (-not (Test-ValidDyingLightDir $GameRoot)) {
    Write-Host (Msg "[错误] 无效的游戏目录: $GameRoot" "[ERROR] Invalid game directory: $GameRoot") -ForegroundColor Red
    exit 1
}
$GameRoot = (Resolve-Path -LiteralPath $GameRoot).Path

$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$quarantineDir = Join-Path $installerDir "uninstalled_archive\$stamp"
New-Item -ItemType Directory -Force -Path $quarantineDir | Out-Null

# 1. Restore game containers directly via signed PowerShell Move-Item from *.backup-pre-yamato (HIPS/Huorong friendly & preserves HF Blades!)
Write-Host (Msg "[1/3] 正在从 *.backup-pre-yamato 还原安装前快照 (保留高频刀等已装模组)..." "[1/3] Restoring pre-Yamato container snapshots (*.backup-pre-yamato)...") -ForegroundColor Cyan
$rels = @(
    "DW\Data\common_meshes_PC.rpack",
    "DW\Data\weapons_PC.rpack",
    "DW\Data\optimized_dx11.mp",
    "DW\Data\menu_shop_items_PC.rpack",
    "DW\Data\common_anims_PC.rpack",
    "DW\Data\slums_PC.rpack",
    "DW\Data\old_town_PC.rpack",
    "DW_DLC17\Data\wasteland_PC.rpack"
)
foreach ($rel in $rels) {
    $tFile  = Join-Path $GameRoot $rel
    $preBk  = $tFile + ".backup-pre-yamato"
    if (Test-Path -LiteralPath $preBk) {
        Write-Host ("  {0} ..." -f $rel) -NoNewline
        $bkLen = (Get-Item -LiteralPath $preBk).Length
        Move-Item -LiteralPath $preBk -Destination $tFile -Force
        Write-Host (Msg " [OK] 已无损还原 ($bkLen B)" " [OK] Restored ($bkLen B)") -ForegroundColor Green
    }
}

# 2. Restore Data3.pak or clean DLMM mods.ini
Write-Host (Msg "[2/3] 正在移除脚本包挂载条目..." "[2/3] Restoring script loader configuration...") -ForegroundColor Cyan
$data3Bk  = Join-Path $GameRoot "DW\Data3.pak.backup-pre-yamato"
$data3Dst = Join-Path $GameRoot "DW\Data3.pak"
if (Test-Path -LiteralPath $data3Bk) {
    if (Test-Path -LiteralPath $data3Dst) {
        Move-Item -LiteralPath $data3Dst -Destination (Join-Path $quarantineDir "Data3.pak.yamato") -Force
    }
    Move-Item -LiteralPath $data3Bk -Destination $data3Dst -Force
    Write-Host (Msg "  [OK] 已还原安装前的 DW\Data3.pak" "  [OK] Restored previous DW\Data3.pak") -ForegroundColor Green
}

$dlmmIni = Join-Path $GameRoot "mods\mods.ini"
if (Test-Path -LiteralPath $dlmmIni) {
    $rawLines = [System.IO.File]::ReadAllLines($dlmmIni, [System.Text.Encoding]::UTF8)
    $outLines = New-Object System.Collections.Generic.List[string]
    foreach ($l in $rawLines) {
        if ($l -notmatch 'DMC5_Yamato\.pak' -and $l -notmatch 'DMC5_Yamato_text_') {
            $outLines.Add($l)
        }
    }
    [System.IO.File]::WriteAllLines($dlmmIni, $outLines, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host (Msg "  [OK] 已从 mods\mods.ini 移除 DMC5_Yamato 挂载项（其他模组保持原样）" "  [OK] Removed DMC5_Yamato lines from mods\mods.ini (other mods untouched)") -ForegroundColor Green
}

# 3. Archive msacm32.dll, dmc5_yamato.csb, and mods\DMC5_Yamato (preserving dmc5_yamato.ini backup)
Write-Host (Msg "[3/3] 正在归档原生插件与音频资产..." "[3/3] Archiving native plugin & custom audio assets...") -ForegroundColor Cyan
$dllDst = Join-Path $GameRoot "msacm32.dll"
$dllBk  = Join-Path $GameRoot "msacm32.dll.backup-pre-yamato"
if (Test-Path -LiteralPath $dllDst) {
    Move-Item -LiteralPath $dllDst -Destination (Join-Path $quarantineDir "msacm32.dll") -Force
}
if (Test-Path -LiteralPath $dllBk) {
    Move-Item -LiteralPath $dllBk -Destination $dllDst -Force
}

$csbDst = Join-Path $GameRoot "DW\Data\dmc5_yamato.csb"
if (Test-Path -LiteralPath $csbDst) {
    Move-Item -LiteralPath $csbDst -Destination (Join-Path $quarantineDir "dmc5_yamato.csb") -Force
}

$rootIni = Join-Path $GameRoot "dmc5_yamato.ini"
if (Test-Path -LiteralPath $rootIni) {
    Copy-Item -LiteralPath $rootIni -Destination (Join-Path $quarantineDir "dmc5_yamato.ini.saved") -Force
}

$modSubDir = Join-Path $GameRoot "mods\DMC5_Yamato"
if (Test-Path -LiteralPath $modSubDir) {
    Move-Item -LiteralPath $modSubDir -Destination (Join-Path $quarantineDir "DMC5_Yamato") -Force
}

Write-Host ""
Write-Host "============================================================" -ForegroundColor Green
Write-Host (Msg "  卸载完成！阎魔刀模组已干净移除，高频刀与其他已装模组完好保留。" "  Uninstall Complete! Yamato removed cleanly; HF Blades & other mods preserved.") -ForegroundColor Green
Write-Host (Msg "  (卸载归档与配置备份保存在: $quarantineDir)" "  (Archive & saved config stored at: $quarantineDir)") -ForegroundColor Gray
Write-Host "============================================================" -ForegroundColor Green
exit 0
