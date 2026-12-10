param(
    [string]$GameRoot = "",
    [ValidateSet("", "cn", "en")]
    [string]$Lang = "",
    [ValidateSet("", "cn", "en")]
    [string]$UiLang = "",
    [ValidateRange(-1, 2)]
    [int]$PurpleOrbPreset = -1,
    [ValidateRange(-1, 2)]
    [int]$BlueOrbPreset = -1,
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

function Set-IniVal([string]$Path, [string]$Section, [string]$Key, [string]$Value) {
    $lines = New-Object System.Collections.Generic.List[string]
    if (Test-Path -LiteralPath $Path) {
        foreach ($l in [System.IO.File]::ReadAllLines($Path, [System.Text.Encoding]::UTF8)) {
            $lines.Add($l)
        }
    }
    $secLower = $Section.Trim().ToLowerInvariant()
    $keyLower = $Key.Trim().ToLowerInvariant()
    $secStart = -1
    $secEnd   = $lines.Count
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $t = $lines[$i].Trim()
        if ($t.StartsWith("[") -and $t.EndsWith("]")) {
            $curSec = $t.Substring(1, $t.Length - 2).Trim().ToLowerInvariant()
            if ($secStart -ge 0) {
                $secEnd = $i
                break
            }
            if ($curSec -eq $secLower) {
                $secStart = $i
            }
        }
    }
    if ($secStart -lt 0) {
        if ($lines.Count -gt 0 -and $lines[$lines.Count - 1].Trim() -ne "") {
            $lines.Add("")
        }
        $lines.Add("[$Section]")
        $lines.Add("$Key=$Value")
    } else {
        $updated = $false
        for ($i = $secStart + 1; $i -lt $secEnd; $i++) {
            $t = $lines[$i].Trim()
            if ($t.Length -eq 0 -or $t.StartsWith(";") -or $t.StartsWith("#")) { continue }
            $eq = $t.IndexOf("=")
            if ($eq -gt 0) {
                $k = $t.Substring(0, $eq).Trim().ToLowerInvariant()
                if ($k -eq $keyLower) {
                    $lines[$i] = "$Key=$Value"
                    $updated = $true
                    break
                }
            }
        }
        if (-not $updated) {
            $insIdx = $secEnd
            while ($insIdx -gt ($secStart + 1) -and $lines[$insIdx - 1].Trim() -eq "") {
                $insIdx--
            }
            $lines.Insert($insIdx, "$Key=$Value")
        }
    }
    [System.IO.File]::WriteAllLines($Path, $lines, (New-Object System.Text.UTF8Encoding($false)))
}

Write-Host "============================================================" -ForegroundColor Cyan
Write-Host (Msg "  DL1 x DMC5 维吉尔【阎魔刀 & 幻影剑】一键安装程序 (v0.3.0)" "  DL1 x DMC5 Vergil [Yamato & Mirage Blades] Installer (v0.3.0)") -ForegroundColor Cyan
Write-Host (Msg "  特性: 无损多模组叠注 (.backup-pre-yamato) + DLMM 动态合并共存" "  Features: Lossless Multi-Mod Stacking + Dynamic DLMM VFS Merge") -ForegroundColor Yellow
Write-Host (Msg "  提示: 安装前建议先双击 Backup_Saves.bat 备份游戏存档" "  Tip: Run Backup_Saves.bat first to back up your saves!") -ForegroundColor Yellow
Write-Host "============================================================" -ForegroundColor Cyan
Write-Host ""

if (Get-Process -Name "DyingLightGame" -ErrorAction SilentlyContinue) {
    Write-Host (Msg "[错误] 检测到《消逝的光芒》(DyingLightGame.exe) 正在运行！" "[ERROR] DyingLightGame.exe is currently running!") -ForegroundColor Red
    Write-Host (Msg "请先完全退出游戏，再重新双击 Install_Mod.bat 进行安装。" "Please exit the game completely and run Install_Mod.bat again.") -ForegroundColor Yellow
    exit 1
}

$installerDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$patcherExe   = Join-Path $installerDir "yamato_patcher.exe"
$patchesDir   = Join-Path $installerDir "patches"
$filesDir     = Join-Path $installerDir "files"
$workDir      = Join-Path $installerDir "work"

if ((-not (Test-Path -LiteralPath $patcherExe)) -or (-not (Test-Path -LiteralPath (Join-Path $patchesDir "common_meshes_PC.rpack.ymtp")))) {
    Write-Host (Msg "[错误] 缺少核心安装组件: yamato_patcher.exe 或 patches\*.ymtp" "[ERROR] Missing yamato_patcher.exe or patches\*.ymtp") -ForegroundColor Red
    Write-Host (Msg "请确保已将压缩包【完整解压】到文件夹后再运行，不要直接在压缩包内双击！" "Please EXTRACT ALL files from the ZIP archive before running!") -ForegroundColor Yellow
    exit 1
}

function Test-ValidDyingLightDir([string]$dir) {
    if ([string]::IsNullOrWhiteSpace($dir)) { return $false }
    $exe = Join-Path $dir "DyingLightGame.exe"
    $rp  = Join-Path $dir "DW\Data\common_meshes_PC.rpack"
    return ((Test-Path -LiteralPath $exe) -and (Test-Path -LiteralPath $rp))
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

function Select-FolderDialog([string]$desc) {
    try {
        Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
        $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
        $dlg.Description = $desc
        $dlg.ShowNewFolderButton = $false
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            return $dlg.SelectedPath
        }
    } catch {}
    return ""
}

# 1. Locate Dying Light directory
if ([string]::IsNullOrWhiteSpace($GameRoot)) {
    $detected = Find-DyingLightRoot
    $dlgTitle = Msg "请选择《消逝的光芒》(含 DyingLightGame.exe) 的游戏根目录" "Select your Dying Light root folder (containing DyingLightGame.exe)"
    if ($detected) {
        Write-Host (Msg "[1/4] 自动检测到《消逝的光芒》安装目录:" "[1/4] Auto-detected Dying Light installation directory:") -ForegroundColor Green
        Write-Host "      $detected" -ForegroundColor White
        if ($NonInteractive) {
            $GameRoot = $detected
        } else {
            $ans = Read-Host (Msg "直接按 [Enter] 确认安装到此目录，或输入 N 手动选择其他目录" "Press [Enter] to confirm this folder, or type N to choose another folder")
            if ($ans -match '^[Nn]') {
                $picked = Select-FolderDialog $dlgTitle
                if ($picked) { $GameRoot = $picked }
                else { $GameRoot = (Read-Host (Msg "请粘贴《消逝的光芒》安装目录完整路径" "Paste the full path to your Dying Light directory")).Trim('"').Trim() }
            } else {
                $GameRoot = $detected
            }
        }
    } else {
        if ($NonInteractive) {
            Write-Host (Msg "[错误] 未能自动定位游戏目录，请通过 -GameRoot 指定路径。" "[ERROR] Could not auto-detect game directory. Specify -GameRoot.") -ForegroundColor Red
            exit 1
        }
        $picked = Select-FolderDialog $dlgTitle
        if ($picked) { $GameRoot = $picked }
        else { $GameRoot = (Read-Host (Msg "请粘贴《消逝的光芒》安装目录完整路径" "Paste the full path to your Dying Light folder")).Trim('"').Trim() }
    }
}

$GameRoot = $GameRoot.Trim('"').Trim()
if (-not (Test-ValidDyingLightDir $GameRoot)) {
    Write-Host (Msg "[错误] 无效的游戏目录: $GameRoot" "[ERROR] Invalid Dying Light directory: $GameRoot") -ForegroundColor Red
    exit 1
}
$GameRoot = (Resolve-Path -LiteralPath $GameRoot).Path

# 2. Choose localization language
if ([string]::IsNullOrWhiteSpace($Lang)) {
    if ($NonInteractive) {
        if ($isEn) { $Lang = "en" } else { $Lang = "cn" }
    } else {
        Write-Host ""
        if ($isEn) {
            Write-Host "Select in-game weapon & blueprint text language:" -ForegroundColor Cyan
            Write-Host "  [1] English (Default, press Enter)"
            Write-Host "  [2] Simplified Chinese (zh-CN)"
            $lAns = Read-Host "Select [1/2]"
            if ($lAns -eq "2") { $Lang = "cn" } else { $Lang = "en" }
        } else {
            Write-Host "请选择模组武器与蓝图的显示语言:" -ForegroundColor Cyan
            Write-Host "  [1] 简体中文 (默认，直接按 Enter)"
            Write-Host "  [2] English"
            $lAns = Read-Host "请输入序号 [1/2]"
            if ($lAns -eq "2") { $Lang = "en" } else { $Lang = "cn" }
        }
    }
}
Write-Host ""

# 2b. Choose Purple Orb requirement preset for DT Gauge expansion (3->10 runes)
$presetNamesCn = @{
    0 = "稳健档 (满10格共 18 颗)"
    1 = "耐玩档 (满10格共 26 颗 · 默认)"
    2 = "硬核档 (满10格共 45 颗)"
}
$presetNamesEn = @{
    0 = "Steady (18 Purple Orbs total)"
    1 = "Standard (26 Purple Orbs total, default)"
    2 = "Hardcore (45 Purple Orbs total)"
}

if ($PurpleOrbPreset -lt 0) {
    if ($NonInteractive) {
        $PurpleOrbPreset = 1
    } else {
        if ($isEn) {
            Write-Host "Select Purple Orb requirement preset for DT Gauge expansion (3->10 runes):" -ForegroundColor Cyan
            Write-Host "  [0] Steady   ( 18 Purple Orbs total : 1 / 1 / 2 / 2 / 3 / 4 /  5)"
            Write-Host "  [1] Standard ( 26 Purple Orbs total : 1 / 2 / 2 / 3 / 4 / 6 /  8)  [Default, press Enter]"
            Write-Host "  [2] Hardcore ( 45 Purple Orbs total : 2 / 3 / 4 / 5 / 7 / 10 / 14)"
            Write-Host "  (Note: Can be changed later via Configure_Mod.bat; never shrinks unlocked DT runes.)" -ForegroundColor Gray
            while ($true) {
                $pAns = (Read-Host "Select preset [0/1/2, default 1]").Trim()
                if ([string]::IsNullOrWhiteSpace($pAns)) { $PurpleOrbPreset = 1; break }
                if ($pAns -match '^[012]$') { $PurpleOrbPreset = [int]$pAns; break }
                Write-Host "  Please enter 0, 1, or 2 (or press Enter for default 1)." -ForegroundColor Yellow
            }
        } else {
            Write-Host "请选择魔人槽 (DT 3→10 格) 紫魔魂石扩容需求档位:" -ForegroundColor Cyan
            Write-Host "  [0] 稳健档  (满10格共 18 颗 : 1 / 1 / 2 / 2 / 3 / 4 /  5)"
            Write-Host "  [1] 耐玩档  (满10格共 26 颗 : 1 / 2 / 2 / 3 / 4 / 6 /  8)  [默认，直接按 Enter]"
            Write-Host "  [2] 硬核档  (满10格共 45 颗 : 2 / 3 / 4 / 5 / 7 / 10 / 14)"
            Write-Host "  (说明: 安装后也可运行 Configure_Mod.bat 修改，调整绝不回退已扩容格数。)" -ForegroundColor Gray
            while ($true) {
                $pAns = (Read-Host "请输入档位序号 [0/1/2，直接回车默认 1]").Trim()
                if ([string]::IsNullOrWhiteSpace($pAns)) { $PurpleOrbPreset = 1; break }
                if ($pAns -match '^[012]$') { $PurpleOrbPreset = [int]$pAns; break }
                Write-Host "  请输入 0、1 或 2（直接按 Enter 选择默认档位 1）。" -ForegroundColor Yellow
            }
        }
        Write-Host ""
    }
}

# 2c. Choose Blue Orb requirement preset for max-HP expansion (Lv.0->10)
$bluePresetNamesCn = @{
    0 = "稳健档 (满10级共 120 颗)"
    1 = "耐玩档 (满10级共 200 颗 · 默认)"
    2 = "硬核档 (满10级共 320 颗)"
}
$bluePresetNamesEn = @{
    0 = "Steady (120 Blue Orbs total)"
    1 = "Standard (200 Blue Orbs total, default)"
    2 = "Hardcore (320 Blue Orbs total)"
}

if ($BlueOrbPreset -lt 0) {
    if ($NonInteractive) {
        $BlueOrbPreset = 1
    } else {
        if ($isEn) {
            Write-Host "Select Blue Orb requirement preset for max-HP expansion (Lv.0->10):" -ForegroundColor Cyan
            Write-Host "  [0] Steady   (120 Blue Orbs total : 1 / 2 / 3 / 5 / 8 / 11 / 15 / 20 / 25 / 30)"
            Write-Host "  [1] Standard (200 Blue Orbs total : 1 / 2 / 4 / 8 / 12 / 18 / 25 / 32 / 42 / 56)  [Default, press Enter]"
            Write-Host "  [2] Hardcore (320 Blue Orbs total : 1 / 3 / 6 / 10 / 16 / 24 / 35 / 50 / 75 / 100)"
            Write-Host "  (Note: Can be changed later via Configure_Mod.bat; never shrinks unlocked max-HP levels.)" -ForegroundColor Gray
            while ($true) {
                $bAns = (Read-Host "Select preset [0/1/2, default 1]").Trim()
                if ([string]::IsNullOrWhiteSpace($bAns)) { $BlueOrbPreset = 1; break }
                if ($bAns -match '^[012]$') { $BlueOrbPreset = [int]$bAns; break }
                Write-Host "  Please enter 0, 1, or 2 (or press Enter for default 1)." -ForegroundColor Yellow
            }
        } else {
            Write-Host "请选择最大生命扩容 (Lv.0→10) 蓝魔魂石需求档位:" -ForegroundColor Cyan
            Write-Host "  [0] 稳健档  (满10级共 120 颗 : 1 / 2 / 3 / 5 / 8 / 11 / 15 / 20 / 25 / 30)"
            Write-Host "  [1] 耐玩档  (满10级共 200 颗 : 1 / 2 / 4 / 8 / 12 / 18 / 25 / 32 / 42 / 56)  [默认，直接按 Enter]"
            Write-Host "  [2] 硬核档  (满10级共 320 颗 : 1 / 3 / 6 / 10 / 16 / 24 / 35 / 50 / 75 / 100)"
            Write-Host "  (说明: 安装后也可运行 Configure_Mod.bat 修改，调整绝不回退已扩容等级。)" -ForegroundColor Gray
            while ($true) {
                $bAns = (Read-Host "请输入档位序号 [0/1/2，直接回车默认 1]").Trim()
                if ([string]::IsNullOrWhiteSpace($bAns)) { $BlueOrbPreset = 1; break }
                if ($bAns -match '^[012]$') { $BlueOrbPreset = [int]$bAns; break }
                Write-Host "  请输入 0、1 或 2（直接按 Enter 选择默认档位 1）。" -ForegroundColor Yellow
            }
        }
        Write-Host ""
    }
}

# 3. Incremental container injection (with local workDir staging so HIPS/Antivirus never blocks unsigned .exe writes to SteamLibrary!)
Write-Host (Msg "[2/4] 正在增量注入阎魔刀高模、金丝柄材质、居合动画与空间裂隙特效..." "[2/4] Incrementally injecting Yamato meshes, materials, Iai anims & spatial FX...") -ForegroundColor Cyan
Write-Host (Msg "      (自动建立 *.backup-pre-yamato 增量快照，100% 保留高频刀等已装模组！weapons_PC 约 3.2GB 需十余秒)" "      (Creates *.backup-pre-yamato snapshots so HF Blades & other mods stay 100% intact!)") -ForegroundColor Gray

function Invoke-PatcherSafe([string[]]$argList) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $o = & $patcherExe @argList 2>&1
        $c = $LASTEXITCODE
        return @{ Code = $c; Text = (($o | ForEach-Object { "$_" }) -join " ").Trim() }
    } finally {
        $ErrorActionPreference = $prev
    }
}

$patchItems = @(
    @{ Patch="common_meshes_PC.rpack.ymtp";   Rel="DW\Data\common_meshes_PC.rpack";    Optional=$false; DescCn="世界模型";                 DescEn="World mesh" },
    @{ Patch="weapons_PC.rpack.ymtp";         Rel="DW\Data\weapons_PC.rpack";          Optional=$false; DescCn="第一人称高模与刀光贴图";   DescEn="1P HQ mesh & FX textures" },
    @{ Patch="optimized_dx11.mp.ymtp";        Rel="DW\Data\optimized_dx11.mp";         Optional=$false; DescCn="金丝柄卷与玉钢自发光材质"; DescEn="Yamato PBR/emissive materials" },
    @{ Patch="menu_shop_items_PC.rpack.ymtp"; Rel="DW\Data\menu_shop_items_PC.rpack";  Optional=$false; DescCn="256x256 武器商店图标";     DescEn="256x256 inventory icon" },
    @{ Patch="common_anims_PC.rpack.ymtp";    Rel="DW\Data\common_anims_PC.rpack";     Optional=$false; DescCn="双槽居合拔刀斩与弧光动画"; DescEn="Dual-slot Iai & slash FX anims" },
    @{ Patch="slums_PC.rpack.ymtp";           Rel="DW\Data\slums_PC.rpack";            Optional=$false; DescCn="贫民窟次元斩球与裂隙特效"; DescEn="Slums Judgement Cut FX" },
    @{ Patch="old_town_PC.rpack.ymtp";        Rel="DW\Data\old_town_PC.rpack";         Optional=$false; DescCn="老城区次元斩球与裂隙特效"; DescEn="Old Town Judgement Cut FX" },
    @{ Patch="wasteland_PC.rpack.ymtp";       Rel="DW_DLC17\Data\wasteland_PC.rpack";  Optional=$true;  DescCn="信徒乡村次元斩球特效";     DescEn="The Following Countryside FX" }
)

New-Item -ItemType Directory -Force -Path $workDir | Out-Null
$idx = 0
$total = $patchItems.Count

foreach ($item in $patchItems) {
    $idx++
    $pFile     = Join-Path $patchesDir $item.Patch
    $tFile     = Join-Path $GameRoot $item.Rel
    $preBkFile = $tFile + ".backup-pre-yamato"
    $vanBkFile = $tFile + ".backup-vanilla"
    $desc      = if ($isEn) { $item.DescEn } else { $item.DescCn }
    Write-Host ("  [{0}/{1}] {2} ({3}) ..." -f $idx, $total, $item.Rel, $desc) -NoNewline

    if (-not (Test-Path -LiteralPath $tFile)) {
        if ($item.Optional) {
            Write-Host (Msg " [跳过: 未安装《信徒》DLC]" " [SKIP: The Following DLC not installed]") -ForegroundColor DarkYellow
            continue
        } else {
            Write-Host (Msg " [失败: 缺少文件]" " [FAILED: Missing archive]") -ForegroundColor Red
            exit 2
        }
    }

    $chk = Invoke-PatcherSafe @("check", $pFile, $tFile)
    if ($chk.Code -eq 0) {
        Write-Host (" " + $chk.Text) -ForegroundColor Green
        continue
    }

    $baseSrc = ""
    if ($chk.Code -eq 1) {
        # Active file has NO Yamato markers (vanilla OR HF Blades installed): snapshot to .backup-pre-yamato via signed PowerShell!
        if (-not (Test-Path -LiteralPath $preBkFile)) {
            [System.IO.File]::Copy($tFile, $preBkFile, $false)
        }
        $baseSrc = $preBkFile
    } elseif ($chk.Code -eq 2) {
        if (Test-Path -LiteralPath $preBkFile) {
            $baseSrc = $preBkFile
        } elseif (Test-Path -LiteralPath $vanBkFile) {
            [System.IO.File]::Copy($vanBkFile, $preBkFile, $false)
            $baseSrc = $preBkFile
        }
    }

    if ([string]::IsNullOrWhiteSpace($baseSrc)) {
        if ($item.Optional) {
            Write-Host (Msg " [跳过: 可选地图包校验异常]" " [SKIP: Optional DLC check failed]") -ForegroundColor DarkYellow
            continue
        }
        Write-Host (Msg " [校验失败: $($chk.Text)]" " [Check failed: $($chk.Text)]") -ForegroundColor Red
        exit 20
    }

    # Build into $workDir (inside extracted installer folder so HIPS/Huorong never blocks unsigned .exe write to SteamLibrary!)
    $stageOut = Join-Path $workDir ((Split-Path $tFile -Leaf) + ".patched")
    $res = Invoke-PatcherSafe @("build", $pFile, $baseSrc, $stageOut)
    if ($res.Code -eq 0 -and (Test-Path -LiteralPath $stageOut)) {
        [System.IO.File]::Copy($stageOut, $tFile, $true)
        [System.IO.File]::WriteAllBytes($stageOut, @())
        Write-Host (" " + $res.Text) -ForegroundColor Green
    } elseif ($item.Optional) {
        Write-Host (Msg " [跳过: 可选包构建异常]" " [SKIP: Optional build failed]") -ForegroundColor DarkYellow
    } else {
        Write-Host ((Msg " [失败: 退出码 " " [FAILED: exit code ") + $res.Code + "] " + $res.Text) -ForegroundColor Red
        exit $res.Code
    }
}

# 4. Deploy msacm32.dll, dmc5_yamato.csb, mirage_blade_gpu.bin, and 28 Vergil WAVs
Write-Host ""
Write-Host (Msg "[3/4] 正在部署 msacm32.dll 链式插件、幻影剑 3D 网格与维吉尔多声道音效库..." "[3/4] Deploying msacm32.dll chained plugin, Mirage Blade 3D mesh & Vergil SFX...") -ForegroundColor Cyan

$modsDir    = Join-Path $GameRoot "mods"
$modSubDir  = Join-Path $modsDir "DMC5_Yamato"
$modSfxDir  = Join-Path $modSubDir "sfx"
New-Item -ItemType Directory -Force -Path $modSfxDir | Out-Null

Copy-Item -LiteralPath (Join-Path $filesDir "mirage_blade_gpu.bin") -Destination (Join-Path $modSubDir "mirage_blade_gpu.bin") -Force
Copy-Item -LiteralPath (Join-Path $filesDir "yamato_vfx_gpu.bin") -Destination (Join-Path $modSubDir "yamato_vfx_gpu.bin") -Force
Copy-Item -Path (Join-Path $filesDir "sfx\*.wav") -Destination $modSfxDir -Force
$wavCount = @(Get-ChildItem -LiteralPath $modSfxDir -Filter "*.wav").Count
Write-Host (Msg "  [OK] 已部署幻影剑 GPU 网格与 $wavCount 条原版维吉尔音效 -> mods\DMC5_Yamato\" "  [OK] Deployed Mirage Blade GPU mesh & $wavCount Vergil WAVs -> mods\DMC5_Yamato\") -ForegroundColor Green

$csbDst = Join-Path $GameRoot "DW\Data\dmc5_yamato.csb"
Copy-Item -LiteralPath (Join-Path $filesDir "dmc5_yamato.csb") -Destination $csbDst -Force
Write-Host (Msg "  [OK] 已部署引擎音频银行 -> DW\Data\dmc5_yamato.csb" "  [OK] Deployed audio bank -> DW\Data\dmc5_yamato.csb") -ForegroundColor Green

function Get-Sha256Hex([string]$filePath) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $fs = [System.IO.File]::OpenRead($filePath)
    try {
        return [System.BitConverter]::ToString($sha.ComputeHash($fs)).Replace("-", "")
    } finally {
        $fs.Dispose()
        $sha.Dispose()
    }
}

$dllSrc = Join-Path $filesDir "msacm32.dll"
$dllDst = Join-Path $GameRoot "msacm32.dll"
if (Test-Path -LiteralPath $dllDst) {
    if ((Get-Sha256Hex $dllSrc) -ne (Get-Sha256Hex $dllDst)) {
        $dllBk = Join-Path $GameRoot "msacm32.dll.backup-pre-yamato"
        if (-not (Test-Path -LiteralPath $dllBk)) {
            Copy-Item -LiteralPath $dllDst -Destination $dllBk -Force
        }
    }
}
Copy-Item -LiteralPath $dllSrc -Destination $dllDst -Force
Write-Host (Msg "  [OK] 已部署原生插件 -> msacm32.dll (与 avifil32.dll / winmm.dll / msvfw32.dll 零冲突链式共存)" "  [OK] Installed native plugin -> msacm32.dll (coexists with avifil32/winmm/msvfw32)") -ForegroundColor Green

$iniPath = Join-Path $GameRoot "dmc5_yamato.ini"
Set-IniVal -Path $iniPath -Section "Progression" -Key "PurpleOrbPreset" -Value "$PurpleOrbPreset"
$presetDesc = if ($isEn) { $presetNamesEn[$PurpleOrbPreset] } else { $presetNamesCn[$PurpleOrbPreset] }
Write-Host (Msg "  [OK] 已写入紫魔魂石扩容档位 -> dmc5_yamato.ini [Progression] PurpleOrbPreset=$PurpleOrbPreset ($presetDesc)" "  [OK] Saved Purple Orb preset -> dmc5_yamato.ini [Progression] PurpleOrbPreset=$PurpleOrbPreset ($presetDesc)") -ForegroundColor Green
Set-IniVal -Path $iniPath -Section "Progression" -Key "BlueOrbPreset" -Value "$BlueOrbPreset"
$bluePresetDesc = if ($isEn) { $bluePresetNamesEn[$BlueOrbPreset] } else { $bluePresetNamesCn[$BlueOrbPreset] }
Write-Host (Msg "  [OK] 已写入蓝魔魂石扩容档位 -> dmc5_yamato.ini [Progression] BlueOrbPreset=$BlueOrbPreset ($bluePresetDesc)" "  [OK] Saved Blue Orb preset -> dmc5_yamato.ini [Progression] BlueOrbPreset=$BlueOrbPreset ($bluePresetDesc)") -ForegroundColor Green

# 5. Dynamic Multi-Mod DLMM VFS Merger (Zero Python Required!)
Write-Host ""
Write-Host (Msg "[4/4] 正在配置脚本与本地化包加载器 (自动检测并融合已有模组)..." "[4/4] Configuring script & localization pak loader (with live multi-mod VFS merge)...") -ForegroundColor Cyan

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Read-VfsEntryBytes([string[]]$pakPaths, [string]$targetRel) {
    $normTarget = $targetRel.Replace('\', '/').TrimStart('/').ToLowerInvariant()
    [byte[]]$result = $null
    foreach ($pak in $pakPaths) {
        if (-not (Test-Path -LiteralPath $pak)) { continue }
        $za = [System.IO.Compression.ZipFile]::OpenRead($pak)
        try {
            foreach ($e in $za.Entries) {
                if ($e.FullName.Replace('\', '/').TrimStart('/').ToLowerInvariant() -eq $normTarget) {
                    $ms = New-Object System.IO.MemoryStream
                    $s = $e.Open()
                    try { $s.CopyTo($ms) } finally { $s.Dispose() }
                    $result = $ms.ToArray()
                    $ms.Dispose()
                    break
                }
            }
        } finally {
            $za.Dispose()
        }
    }
    return $result
}

function Merge-TextsBin([byte[]]$baseBytes, [hashtable]$deltaMap) {
    $latin1 = [System.Text.Encoding]::GetEncoding("ISO-8859-1")
    $u16    = [System.Text.Encoding]::Unicode
    $ver = [System.BitConverter]::ToUInt32($baseBytes, 0)
    $cnt = [System.BitConverter]::ToUInt32($baseBytes, 4)
    if ($ver -ne 1) { throw "Unexpected texts.bin version $ver" }

    $keys = New-Object System.Collections.Generic.List[string]($cnt + 16)
    $vals = @{}
    $off = 8
    for ($i = 0; $i -lt $cnt; $i++) {
        $klen = [System.BitConverter]::ToUInt16($baseBytes, $off); $off += 2
        $k = $latin1.GetString($baseBytes, $off, $klen); $off += $klen
        $vlen = [System.BitConverter]::ToUInt16($baseBytes, $off); $off += 2
        $v = $u16.GetString($baseBytes, $off, $vlen * 2); $off += ($vlen * 2)
        if (-not $vals.ContainsKey($k)) { $keys.Add($k) }
        $vals[$k] = $v
    }
    foreach ($dk in $deltaMap.Keys) {
        if (-not $vals.ContainsKey($dk)) { $keys.Add([string]$dk) }
        $vals[[string]$dk] = [string]$deltaMap[$dk]
    }

    $ms = New-Object System.IO.MemoryStream($baseBytes.Length + 4096)
    $bw = New-Object System.IO.BinaryWriter($ms)
    $bw.Write([uint32]1)
    $bw.Write([uint32]$keys.Count)
    foreach ($k in $keys) {
        $kb = $latin1.GetBytes($k)
        $vb = $u16.GetBytes([string]$vals[$k])
        $bw.Write([uint16]$kb.Length)
        $bw.Write($kb)
        $bw.Write([uint16]($vb.Length / 2))
        $bw.Write($vb)
    }
    $bw.Flush()
    $outBytes = $ms.ToArray()
    $bw.Dispose()
    $ms.Dispose()
    return $outBytes
}

function Write-DeterministicPak([string]$outPakPath, [hashtable]$entryMap) {
    if (Test-Path -LiteralPath $outPakPath) {
        [System.IO.File]::WriteAllBytes($outPakPath, @())
    }
    $fs = New-Object System.IO.FileStream($outPakPath, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write)
    try {
        $za = New-Object System.IO.Compression.ZipArchive($fs, [System.IO.Compression.ZipArchiveMode]::Create, $false)
        try {
            foreach ($rel in ($entryMap.Keys | Sort-Object)) {
                $ze = $za.CreateEntry($rel.Replace('\', '/'), [System.IO.Compression.CompressionLevel]::Optimal)
                $es = $ze.Open()
                try {
                    [byte[]]$buf = $entryMap[$rel]
                    $es.Write($buf, 0, $buf.Length)
                } finally {
                    $es.Dispose()
                }
            }
        } finally {
            $za.Dispose()
        }
    } finally {
        $fs.Dispose()
    }
}

$dlmmIni = Join-Path $modsDir "mods.ini"
$mountMode = "Data3"

if (Test-Path -LiteralPath $dlmmIni) {
    $mountMode = "DLMM"
    $textPakName = "DMC5_Yamato_text_$Lang.pak"
    $dstMainPak  = Join-Path $modSubDir "DMC5_Yamato.pak"
    $dstTextPak  = Join-Path $modSubDir $textPakName

    $iniBk = Join-Path $modSubDir "mods.ini.backup-pre-yamato"
    if (-not (Test-Path -LiteralPath $iniBk)) {
        Copy-Item -LiteralPath $dlmmIni -Destination $iniBk -Force
    }

    $priorPaks = New-Object System.Collections.Generic.List[string]
    foreach ($rawLn in [System.IO.File]::ReadAllLines($dlmmIni, [System.Text.Encoding]::UTF8)) {
        $ln = $rawLn.Trim()
        if ($ln -eq "" -or $ln.StartsWith("#") -or $ln.StartsWith(";")) { continue }
        if ($ln.Contains("=") -and ($ln -notmatch 'DMC5_Yamato')) {
            $rhs = ($ln -split '=', 2)[1].Trim().Trim('"').Replace('/', '\')
            $cand = Join-Path $GameRoot $rhs
            if (Test-Path -LiteralPath $cand) { $priorPaks.Add($cand) }
        }
    }

    $data0Pak = Join-Path $GameRoot "DW\Data0.pak"
    $langPak  = Join-Path $GameRoot ($(if ($Lang -eq "en") { "DW\DataEn.pak" } else { "DW\DataCn.pak" }))
    $snippetPath = Join-Path $filesDir "yamato_items_snippet.scr"
    $sndGrpPath  = Join-Path $filesDir "dmc5_snd_groups.scr"
    $jsonTxtPath = Join-Path $filesDir "newtexts_$Lang.json"

    $mergedDynamically = $false
    if ((Test-Path -LiteralPath $data0Pak) -and (Test-Path -LiteralPath $langPak) -and (Test-Path -LiteralPath $snippetPath)) {
        try {
            $latin1 = [System.Text.Encoding]::GetEncoding("ISO-8859-1")
            $vfsChain = @($data0Pak) + $priorPaks.ToArray()
            $snippetTxt = [System.IO.File]::ReadAllText($snippetPath, [System.Text.Encoding]::UTF8)

            $pakEntries = @{}
            $pakEntries["data/scripts/audio/dmc5_snd_groups.scr"] = [System.IO.File]::ReadAllBytes($sndGrpPath)

            # 1) default_player_setup.scr (blueprints retired: strip any legacy Yamato craftplan grants)
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/default_player_setup.scr"))
            $t = [regex]::Replace($t, '(?m)^[ \t]*Item\("Craftplan_DMC5_Yamato(?:_Resonance)?",\s*\d+\);\r?\n?', '')
            $pakEntries["data/default_player_setup.scr"] = $latin1.GetBytes($t)

            # 2) restclient.scr
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/restclient.scr"))
            $t = [regex]::Replace($t, '\bEnablePLS\s*\(\s*1\s*\)', 'EnablePLS(0)')
            $pakEntries["data/restclient.scr"] = $latin1.GetBytes($t)

            # 3) playerblendparams.scr
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/characters/animations/animscripts/playerblendparams.scr"))
            if ($t -notmatch '"DMCYamato"') {
                $t = $t.Replace('"Stick2Close"', '"Stick2Close", "DMCYamato"')
            }
            $pakEntries["data/characters/animations/animscripts/playerblendparams.scr"] = $latin1.GetBytes($t)

            # 4) audiodata.scr
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/scripts/audio/audiodata.scr"))
            if ($t -notmatch 'LoadAudioBanks\("dmc5_yamato"\)') {
                $eol = if ($t.Contains("`r`n")) { "`r`n" } else { "`n" }
                $t = $t.Replace('LoadAudioBanks("all_in_maps_persistant")', 'LoadAudioBanks("all_in_maps_persistant")' + $eol + '    LoadAudioBanks("dmc5_yamato")')
            }
            $pakEntries["data/scripts/audio/audiodata.scr"] = $latin1.GetBytes($t)

            # 5) snd_groups.scr
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/scripts/audio/snd_groups.scr"))
            if ($t -notmatch 'dmc5_snd_groups\.scr') {
                $eol = if ($t.Contains("`r`n")) { "`r`n" } else { "`n" }
                $t = $t.TrimEnd("`r", "`n") + $eol + '!include("dmc5_snd_groups.scr")' + $eol
            }
            $pakEntries["data/scripts/audio/snd_groups.scr"] = $latin1.GetBytes($t)

            # 6) inventory_special.scr
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/scripts/inventory/inventory_special.scr"))
            if ($t -notmatch 'Item\("DMC5_Yamato"') {
                $eol = if ($t.Contains("`r`n")) { "`r`n" } else { "`n" }
                $normSnip = $snippetTxt.Replace("`r`n", "`n").Replace("`n", $eol).Trim("`r", "`n")
                $anchor = 'DamageAndForceSpreadCurve(Color_White, "wpn_melee_damage_spread_white");'
                $aIdx = $t.IndexOf($anchor)
                if ($aIdx -lt 0) { throw "Missing anchor in inventory_special.scr" }
                $lnStart = $t.LastIndexOf("`n", $aIdx)
                $insPos = if ($lnStart -lt 0) { 0 } else { $lnStart + 1 }
                $t = $t.Substring(0, $insPos) + $normSnip + $eol + $eol + $t.Substring($insPos)
            }
            $pakEntries["data/scripts/inventory/inventory_special.scr"] = $latin1.GetBytes($t)

            # 7) validitemids.scr
            $t = $latin1.GetString((Read-VfsEntryBytes $vfsChain "data/scripts/inventory/validitemids.scr"))
            if ($t -notmatch '"DMC5_Yamato"') {
                $eol = if ($t.Contains("`r`n")) { "`r`n" } else { "`n" }
                $lb = $t.LastIndexOf("}")
                $ins = "`tItem(3210, `"DMC5_Yamato`");$eol`tItem(3215, `"Craftplan_DMC5_Yamato`");$eol`tItem(3216, `"Craftplan_DMC5_Yamato_Resonance`");$eol"
                $t = $t.Substring(0, $lb) + $ins + $t.Substring($lb)
            }
            $pakEntries["data/scripts/inventory/validitemids.scr"] = $latin1.GetBytes($t)

            # Note: tricky_weapons.scr intentionally omitted (no idle aura ForcePostHitFx spam; preserves MGRR/vanilla intact)

            # Stage generated PAKs in $workDir first, then copy to $modSubDir via signed PowerShell
            $stageMainPak = Join-Path $workDir "DMC5_Yamato.pak"
            $stageTextPak = Join-Path $workDir $textPakName
            Write-DeterministicPak $stageMainPak $pakEntries

            $langChain = New-Object System.Collections.Generic.List[string]
            $langChain.Add($langPak)
            foreach ($pp in $priorPaks) {
                $lowName = (Split-Path $pp -Leaf).ToLowerInvariant()
                if ((-not $lowName.Contains("_text_")) -or $lowName.Contains("_text_$Lang")) {
                    $langChain.Add($pp)
                }
            }
            $rawTxtBin = Read-VfsEntryBytes $langChain.ToArray() "data/maps/common_texts_all.bin"
            $jsonObj = ConvertFrom-Json ([System.IO.File]::ReadAllText($jsonTxtPath, [System.Text.Encoding]::UTF8))
            $deltaHash = @{}
            foreach ($prop in $jsonObj.PSObject.Properties) {
                $deltaHash[$prop.Name] = [string]$prop.Value
            }
            $mergedTxtBin = Merge-TextsBin $rawTxtBin $deltaHash
            Write-DeterministicPak $stageTextPak @{ "data/maps/common_texts_all.bin" = $mergedTxtBin }

            [System.IO.File]::Copy($stageMainPak, $dstMainPak, $true)
            [System.IO.File]::Copy($stageTextPak, $dstTextPak, $true)
            [System.IO.File]::WriteAllBytes($stageMainPak, @())
            [System.IO.File]::WriteAllBytes($stageTextPak, @())
            $mergedDynamically = $true
        } catch {
            Write-Host ("  [WARN] Dynamic VFS merge fallback: " + $_.Exception.Message) -ForegroundColor DarkYellow
        }
    }

    if (-not $mergedDynamically) {
        Copy-Item -LiteralPath (Join-Path $filesDir "DMC5_Yamato.pak") -Destination $dstMainPak -Force
        Copy-Item -LiteralPath (Join-Path $filesDir $textPakName)     -Destination $dstTextPak -Force
    }

    $lineMain = "Data3.pak = mods\DMC5_Yamato\DMC5_Yamato.pak"
    $lineText = "Data3.pak = mods\DMC5_Yamato\$textPakName"

    $rawLines = [System.IO.File]::ReadAllLines($dlmmIni, [System.Text.Encoding]::UTF8)
    $outLines = New-Object System.Collections.Generic.List[string]
    $hasHeader = $false
    foreach ($l in $rawLines) {
        if ($l.Trim() -eq "[PakMounts]") { $hasHeader = $true }
        if ($l -notmatch 'DMC5_Yamato\.pak' -and $l -notmatch 'DMC5_Yamato_text_') {
            $outLines.Add($l)
        }
    }
    while ($outLines.Count -gt 0 -and $outLines[$outLines.Count - 1].Trim() -eq "") {
        $outLines.RemoveAt($outLines.Count - 1)
    }
    if (-not $hasHeader) { $outLines.Add("[PakMounts]") }
    $outLines.Add($lineMain)
    $outLines.Add($lineText)
    $outLines.Add("")
    [System.IO.File]::WriteAllLines($dlmmIni, $outLines, (New-Object System.Text.UTF8Encoding($false)))

    Write-Host (Msg "  [OK] 已动态融合已有 DLMM 模组 (共 $($priorPaks.Count) 个前置包) 并挂载至 mods\mods.ini！" "  [OK] Dynamically merged $($priorPaks.Count) prior DLMM pak(s) and mounted in mods\mods.ini!") -ForegroundColor Green
    Write-Host "       -> $lineMain" -ForegroundColor Gray
    Write-Host "       -> $lineText" -ForegroundColor Gray
} else {
    $mountMode = "Data3"
    $data3Dst = Join-Path $GameRoot "DW\Data3.pak"
    $data3Bk  = Join-Path $GameRoot "DW\Data3.pak.backup-pre-yamato"
    $mergedSrc = Join-Path $filesDir "Data3_$Lang.pak"
    if ((-not (Test-Path -LiteralPath $data3Bk)) -and (Test-Path -LiteralPath $data3Dst)) {
        Copy-Item -LiteralPath $data3Dst -Destination $data3Bk -Force
    }
    Copy-Item -LiteralPath $mergedSrc -Destination $data3Dst -Force
    Write-Host (Msg "  [OK] 未检测到 DLMM，已采用纯净直装模式 -> DW\Data3.pak (已备份原文件)" "  [OK] Installed standalone package -> DW\Data3.pak (original backed up)") -ForegroundColor Green
}

$manifestPath = Join-Path $modSubDir "install_manifest.json"
$manifestJson = "{`n  `"version`": `"0.3.0`",`n  `"mode`": `"$mountMode`",`n  `"lang`": `"$Lang`",`n  `"purple_orb_preset`": $PurpleOrbPreset,`n  `"blue_orb_preset`": $BlueOrbPreset,`n  `"installed_at`": `"$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')`"`n}`n"
[System.IO.File]::WriteAllText($manifestPath, $manifestJson, (New-Object System.Text.UTF8Encoding($false)))

Write-Host ""
Write-Host "============================================================" -ForegroundColor Green
Write-Host (Msg "  安装成功！现在可以启动《消逝的光芒》化身维吉尔了！" "  Installation Complete! Launch Dying Light and unleash Vergil's power!") -ForegroundColor Green
Write-Host "============================================================" -ForegroundColor Green
if ($isEn) {
    Write-Host "  [Tower Rooftop Shrine & Progression]" -ForegroundColor Cyan
    Write-Host "  Find Vergil's white plastic chair on the Slums Tower Rooftop and press [F] to take the sheathed Yamato."
    Write-Host "  Purple Orb DT preset: $presetDesc (re-run Configure_Mod.bat anytime to adjust)."
    Write-Host "  Blue Orb max-HP preset: $bluePresetDesc (re-run Configure_Mod.bat anytime to adjust)."
    Write-Host "  Legacy crafting blueprints have been retired into hidden save-compatibility stubs (zero save crashes)."
} else {
    Write-Host "  【获取方式、成长档位与旧档兼容说明】" -ForegroundColor Cyan
    Write-Host "  前往贫民窟【塔楼楼顶】即可找到维吉尔的白色塑料椅与左侧斜靠的收鞘阎魔刀，靠近按 [F] 即可入手。"
    Write-Host "  当前紫魔魂石扩容档位: $presetDesc（后续可随时运行 Configure_Mod.bat 修改）。"
    Write-Host "  当前蓝魔魂石扩容档位: $bluePresetDesc（后续可随时运行 Configure_Mod.bat 修改）。"
    Write-Host "  已停用并清理旧版锻造/共鸣蓝图，改为隐藏旧档兼容桩（旧存档读档零崩溃，进图自动清理残留蓝图）。"
}
exit 0
