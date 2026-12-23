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
    [switch]$NonInteractive,
    [ValidateRange(-1, 2)]
    [int]$RedOrbPreset = -1
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

# 共享库：common_texts_all.bin 逐键读写 / 语言包原地增量注入 / DLMM 判定
#   Test-DlmmEnabled / Invoke-YamatoTextPatch / Invoke-YamatoTextUnpatch / Remove-EntryFromPak
. (Join-Path $PSScriptRoot "lib_textsbin.ps1")

# 版本号：打包时由 make_release_bundle.py 把 __YAMATO_VERSION__ 替换成真实版本；
#           若脚本未经打包直接运行，则回退到内置默认版本（不再硬编码在横幅里）。
$ModVersion = "__YAMATO_VERSION__"
# 拆开占位符，避免打包器全局替换时连判断条件也一起改写。
if ([string]::IsNullOrWhiteSpace($ModVersion) -or $ModVersion -eq ('__YAMATO_' + 'VERSION__')) {
    $ModVersion = "0.7.0"
}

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
Write-Host (Msg "  DL1 x DMC5 维吉尔【阎魔刀 & 幻影剑】一键安装程序 (v$ModVersion)" "  DL1 x DMC5 Vergil [Yamato & Mirage Blades] Installer (v$ModVersion)") -ForegroundColor Cyan
Write-Host (Msg "  特性: 高频刀脚本合并（直装与 DLMM）" "  Features: HF Blades script merge (standalone and DLMM)") -ForegroundColor Yellow
Write-Host (Msg "  本地化: 方案 A+ 语言包原地增量注入（纯脚本包不含任何文本表）" "  Localization: Plan A+ in-place language-pak injection (the script pak carries no text table)") -ForegroundColor Yellow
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

# 2. Localization language
#    Since v0.6.4 the text entries are injected IN PLACE into every installed
#    language pack (Simplified/Traditional Chinese -> Chinese, English and all
#    other languages -> English fallback), so the old single-language prompt is
#    retired. -Lang is kept only for backward compatibility with old launchers.
if ([string]::IsNullOrWhiteSpace($Lang)) {
    if ($isEn) { $Lang = "en" } else { $Lang = "cn" }
}
Write-Host (Msg "  [提示] 已自动为全语言包原地增量注入：简繁中文自动中文，英语及其他语言自动英文。" "  [Note] Text is injected in place into every installed language pack: Simplified/Traditional Chinese get Chinese, English and all other languages get the English fallback.") -ForegroundColor DarkYellow
Write-Host (Msg "         不再需要选择单一语言，也不会再挂载含文本表的 Data3_cn.pak / Data3_en.pak / DMC5_Yamato_text_*.pak。" "         No single-language prompt any more, and no text-bearing Data3_cn.pak / Data3_en.pak / DMC5_Yamato_text_*.pak is mounted.") -ForegroundColor DarkYellow
Write-Host ""

if ($RedOrbPreset -lt 0) {
    $RedOrbPreset = 1
    if (-not $NonInteractive) {
        do {
            $answer = (Read-Host (Msg "红魂价格 [0 稳健 / 1 主线（默认） / 2 硬核原价]" "Red Orb prices [0 Steady / 1 Story (default) / 2 Hardcore (original)]")).Trim()
        } until ($answer -match '^[012]?$')
        if ($answer) { $RedOrbPreset = [int]$answer }
    }
}

# 2b. Choose Purple Orb requirement preset for DT Gauge expansion (3->10 runes)
$presetNamesCn = @{
    0 = "稳健档 (满10格共 14 颗)"
    1 = "耐玩档 (满10格共 18 颗 · 默认)"
    2 = "硬核档 (满10格共 45 颗)"
}
$presetNamesEn = @{
    0 = "Steady (14 Purple Orbs total)"
    1 = "Standard (18 Purple Orbs total, default)"
    2 = "Hardcore (45 Purple Orbs total)"
}

if ($PurpleOrbPreset -lt 0) {
    if ($NonInteractive) {
        $PurpleOrbPreset = 1
    } else {
        if ($isEn) {
            Write-Host "Select Purple Orb requirement preset for DT Gauge expansion (3->10 runes):" -ForegroundColor Cyan
            Write-Host "  [0] Steady   ( 14 Purple Orbs total : 1 / 1 / 1 / 2 / 2 / 3 /  4)"
            Write-Host "  [1] Standard ( 18 Purple Orbs total : 1 / 1 / 2 / 2 / 3 / 4 /  5)  [Default, press Enter]"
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
            Write-Host "  [0] 稳健档  (满10格共 14 颗 : 1 / 1 / 1 / 2 / 2 / 3 /  4)"
            Write-Host "  [1] 耐玩档  (满10格共 18 颗 : 1 / 1 / 2 / 2 / 3 / 4 /  5)  [默认，直接按 Enter]"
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
    return ,$result
}

function Test-YamatoOwnedPak([string]$pakPath) {
    # 判断某个 pak 是否为“本模组自有包”（含阎魔刀脚本标记）：
    # 只有自有包才允许剥离其中的文本表，避免误伤原版 DW\Data3.pak。
    try {
        $zip = [System.IO.Compression.ZipFile]::OpenRead($pakPath)
        try {
            $entry = $null
            foreach ($e in $zip.Entries) {
                $n = ($e.FullName -replace '\\', '/').ToLowerInvariant()
                if ($n -eq "data/scripts/inventory/inventory_special.scr") { $entry = $e; break }
            }
            if ($null -eq $entry) { return $false }
            $sr = New-Object System.IO.StreamReader($entry.Open(), [System.Text.Encoding]::UTF8)
            try { $txt = $sr.ReadToEnd() } finally { $sr.Dispose() }
            return ($txt.IndexOf("DMC5_Yamato", [System.StringComparison]::Ordinal) -ge 0)
        } finally {
            $zip.Dispose()
        }
    } catch {
        return $false
    }
}

function Test-PakHasTextTable([string]$pakPath) {
    # 该 pak 是否含 data/maps/common_texts_all.bin
    try {
        $zip = [System.IO.Compression.ZipFile]::OpenRead($pakPath)
        try {
            foreach ($e in $zip.Entries) {
                $n = ($e.FullName -replace '\\', '/').ToLowerInvariant()
                if ($n -eq "data/maps/common_texts_all.bin") { return $true }
            }
            return $false
        } finally {
            $zip.Dispose()
        }
    } catch {
        return $false
    }
}

function Write-DeterministicPak([string]$outPakPath, [hashtable]$entryMap, [string]$basePak) {
    if (Test-Path -LiteralPath $outPakPath) {
        [System.IO.File]::WriteAllBytes($outPakPath, @())
    }
    $fs = New-Object System.IO.FileStream($outPakPath, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write)
    try {
        $za = New-Object System.IO.Compression.ZipArchive($fs, [System.IO.Compression.ZipArchiveMode]::Create, $false)
        try {
            # Direct installs replace Data3 itself. Stream through all untouched entries.
            if ($basePak) {
                $source = [IO.Compression.ZipFile]::OpenRead($basePak)
                try {
                    foreach ($entry in $source.Entries) {
                        $path = $entry.FullName.Replace('\','/').TrimStart('/')
                        if ($entryMap.ContainsKey($path) -or $path -eq 'data/maps/common_texts_all.bin') { continue }
                        $inputStream = $entry.Open()
                        try {
                            $outputStream = $za.CreateEntry($path).Open()
                            try { $inputStream.CopyTo($outputStream) } finally { $outputStream.Dispose() }
                        } finally { $inputStream.Dispose() }
                    }
                } finally { $source.Dispose() }
            }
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

$modsDir    = Join-Path $GameRoot "mods"
$modSubDir  = Join-Path $modsDir "DMC5_Yamato"
New-Item -ItemType Directory -Force -Path $workDir | Out-Null
# 纯脚本包（绝不含 common_texts_all.bin）：方案 A+ 的唯一挂载物
$pureScriptPakSrc = Join-Path $filesDir "DMC5_Yamato.pak"
if (-not (Test-Path -LiteralPath $pureScriptPakSrc)) {
    Write-Host (Msg "[错误] 缺少纯脚本包: $pureScriptPakSrc" "[ERROR] Missing pure script pak: $pureScriptPakSrc") -ForegroundColor Red
    exit 3
}

$dlmmIni = Join-Path $modsDir "mods.ini"
$dlmmEnabled = Test-DlmmEnabled -GameRoot $GameRoot
$mountMode = "Data3"

$data3Dst = Join-Path $GameRoot "DW\Data3.pak"
$data3Bk  = Join-Path $GameRoot "DW\Data3.pak.backup-pre-yamato"
$hfAudio = 'data/scripts/audio/mgrr_snd_groups.scr'
$hfInstalled = (Test-Path -LiteralPath (Join-Path $GameRoot 'avifil32.dll')) -and
               (Test-Path -LiteralPath (Join-Path $modsDir 'MGRR_HF_Blades\hf_blades_manifest.json'))
$hfEnabled = $false
$priorPaks = New-Object System.Collections.Generic.List[string]
$basePak = $null
$dstMainPak = $data3Dst
$iniLines = @()
if ($dlmmEnabled) {
    $mountMode = "DLMM"
    $dstMainPak = Join-Path $modSubDir "DMC5_Yamato.pak"

    $iniSnapshot = [IO.File]::ReadAllText($dlmmIni)
    $iniLines = $iniSnapshot.TrimEnd([char[]]"`r`n") -split '\r?\n'
    # HF 0.2.2 appended its mount at EOF, sometimes below a different section.
    $hfMountPattern = '^\s*Data3\.pak\s*=\s*mods[\\/]MGRR_HF_Blades[\\/]MGRR_HF_Blades\.pak\s*$'
    $misplacedHF = $null
    $inMounts = $false
    foreach ($rawLn in $iniLines) {
        $ln = $rawLn.Trim()
        if ($ln.StartsWith('[')) { $inMounts = $ln -eq '[PakMounts]' }
        if (-not $inMounts) {
            if ($hfInstalled -and $ln -match $hfMountPattern) { $misplacedHF = $rawLn }
            continue
        }
        if ($ln -eq "" -or $ln.StartsWith("#") -or $ln.StartsWith(";")) { continue }
        if ($ln -match '^Data3\.pak\s*=' -and $ln -notmatch 'DMC5_Yamato' -and $ln -notmatch '_text_') {
            $rhs = ($ln -split '=', 2)[1].Trim().Trim('"').Replace('/', '\')
            $cand = Join-Path $GameRoot $rhs
            if ((Split-Path -Leaf $cand) -eq 'MGRR_HF_Blades.pak') {
                if (-not (Test-Path -LiteralPath $cand -PathType Leaf)) { throw "Missing active HF pak: $cand" }
                $hfEnabled = $true
            }
            if (Test-Path -LiteralPath $cand -PathType Leaf) { $priorPaks.Add($cand) }
        }
    }
    if ($misplacedHF -and -not $hfEnabled) {
        $cand = Join-Path $modsDir 'MGRR_HF_Blades\MGRR_HF_Blades.pak'
        if (-not (Test-Path -LiteralPath $cand -PathType Leaf)) { throw "Missing active HF pak: $cand" }
        $priorPaks.Add($cand)
        $hfEnabled = $true
    } else {
        $misplacedHF = $null
    }
}

# An earlier standalone installer could have replaced HF with the Yamato-only pak.
# Recover only from its own pre-install snapshot, never from a disabled DLMM pack.
$data3Hash = $null
$isPureYamato = $false
if (Test-Path -LiteralPath $data3Dst -PathType Leaf) {
    $data3Hash = (Get-FileHash -LiteralPath $data3Dst -Algorithm SHA256).Hash
    $isPureYamato = $data3Hash -eq (Get-FileHash -LiteralPath $pureScriptPakSrc -Algorithm SHA256).Hash
    $basePak = $data3Dst
    $directHF = (Read-VfsEntryBytes @($basePak) $hfAudio).Length -gt 0
    if (-not $directHF -and -not $hfEnabled -and $hfInstalled -and
        $isPureYamato -and (Test-Path -LiteralPath $data3Bk) -and
        (Read-VfsEntryBytes @($data3Bk) $hfAudio).Length -gt 0) {
        $basePak = $data3Bk
        $directHF = $true
    }
    if ($directHF -or (-not $dlmmEnabled -and -not $isPureYamato)) {
        $priorPaks.Insert(0, $basePak)
        $hfEnabled = $hfEnabled -or $directHF
    }
    if ($dlmmEnabled) { $basePak = $null }
}
if ($hfInstalled -and -not $hfEnabled) {
    throw (Msg "未找到已安装的高频刀脚本。请先恢复高频刀挂载，再运行阎魔刀安装器。" "HF Blades scripts missing. Restore HF Blades before installing Yamato.")
}

$stageMainPak = $pureScriptPakSrc
if ($priorPaks.Count -gt 0) {
    $data0Pak = Join-Path $GameRoot "DW\Data0.pak"
    $snippetPath = Join-Path $filesDir "yamato_items_snippet.scr"
    $sndGrpPath  = Join-Path $filesDir "dmc5_snd_groups.scr"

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

    # A later full inventory replacement can drop HF even when the merge succeeds.
    $expected = @{ DMC5_Yamato = 3210 }
    if ($hfEnabled) {
        $expected.MGR_HF_Blade = 3180
        $expected.MGR_HF_Murasama = 3190
    }
    $defs = $latin1.GetString($pakEntries["data/scripts/inventory/inventory_special.scr"])
    foreach ($name in $expected.Keys) {
        $id = $expected[$name]
        $definition = '(?m)^\s*Item\s*\(\s*"' + $name + '"\s*,'
        $mapping = '(?m)^\s*Item\s*\(\s*' + $id + '\s*,\s*"' + $name + '"\s*\)'
        $slot = '(?m)^\s*Item\s*\(\s*' + $id + '\s*,'
        if ([regex]::Matches($defs, $definition).Count -ne 1 -or
            [regex]::Matches($t, $mapping).Count -ne 1 -or
            [regex]::Matches($t, $slot).Count -ne 1) {
            throw "Missing or conflicting weapon definition: $name ($id)"
        }
    }

    if ($hfEnabled) {
        $hfBytes = Read-VfsEntryBytes $vfsChain $hfAudio
        if (-not $hfBytes.Length -or
            $latin1.GetString($pakEntries['data/scripts/audio/snd_groups.scr']) -notmatch '(?m)^\s*!include\("mgrr_snd_groups\.scr"\)' -or
            $latin1.GetString($pakEntries['data/scripts/audio/audiodata.scr']) -notmatch '(?m)^\s*LoadAudioBanks\("mgrr_hf_blades"\)') {
            throw "Missing HF Blades audio scripts. Restore HF Blades before installing Yamato."
        }
        $pakEntries[$hfAudio] = $hfBytes
        # A recovered backup is not mounted by DLMM. Include its weapon behaviour too.
        if ($dlmmEnabled -and $priorPaks.Contains($data3Bk)) {
            $tricky = 'data/scripts/inventory/tricky_weapons.scr'
            $pakEntries[$tricky] = Read-VfsEntryBytes $vfsChain $tricky
            if (-not $pakEntries[$tricky].Length) { throw "Missing HF Blades tricky_weapons.scr" }
        }
    }
    $stageMainPak = Join-Path $workDir "DMC5_Yamato.pak"
    Write-DeterministicPak $stageMainPak $pakEntries $basePak
}
$stageHash = (Get-FileHash -LiteralPath $stageMainPak -Algorithm SHA256).Hash
if (Test-PakHasTextTable $stageMainPak) { throw "Unexpected text table in script pak." }

# 3. Incremental container injection (with local workDir staging so HIPS/Antivirus never blocks unsigned .exe writes to SteamLibrary!)
Write-Host (Msg "[2/4] 正在增量注入阎魔刀高模、金丝柄材质、居合动画与空间裂隙特效..." "[2/4] Incrementally injecting Yamato meshes, materials, Iai anims & spatial FX...") -ForegroundColor Cyan
Write-Host (Msg "      (自动建立 *.backup-pre-yamato 增量快照，weapons_PC 约 3.2GB 需十余秒)" "      (Creates *.backup-pre-yamato snapshots before patching.)") -ForegroundColor Gray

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
    # Clear the stale staging file BEFORE building: a leftover 0-byte file from an
    # earlier run would otherwise be copied over the live container and silently
    # empty it (the classic "staging produced nothing but the exit code was 0").
    if (Test-Path -LiteralPath $stageOut) {
        [System.IO.File]::WriteAllBytes($stageOut, @())
    }
    $res = Invoke-PatcherSafe @("build", $pFile, $baseSrc, $stageOut)
    $stageOk = $false
    if ($res.Code -eq 0 -and (Test-Path -LiteralPath $stageOut)) {
        # A valid staging artifact must be strictly larger than 0 bytes.
        if ((Get-Item -LiteralPath $stageOut).Length -gt 0) {
            $stageOk = $true
        }
    }
    if ($stageOk) {
        [System.IO.File]::Copy($stageOut, $tFile, $true)
        [System.IO.File]::WriteAllBytes($stageOut, @())
        Write-Host (" " + $res.Text) -ForegroundColor Green
    } elseif ($item.Optional) {
        Write-Host (Msg " [跳过: 可选包构建异常]" " [SKIP: Optional build failed]") -ForegroundColor DarkYellow
    } else {
        if ($res.Code -eq 0) {
            Write-Host (Msg " [失败: 构建产物为空 (0 字节)，已中止以免覆盖目标容器]" " [FAILED: build produced an empty (0 byte) staging file - aborted to protect the target container]") -ForegroundColor Red
            exit 21
        }
        Write-Host ((Msg " [失败: 退出码 " " [FAILED: exit code ") + $res.Code + "] " + $res.Text) -ForegroundColor Red
        exit $res.Code
    }
}

# 4. Deploy msacm32.dll, dmc5_yamato.csb, mirage_blade_gpu.bin, and 28 Vergil WAVs
Write-Host ""
Write-Host (Msg "[3/4] 正在部署 msacm32.dll 链式插件、幻影剑 3D 网格与维吉尔多声道音效库..." "[3/4] Deploying msacm32.dll chained plugin, Mirage Blade 3D mesh & Vergil SFX...") -ForegroundColor Cyan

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
Set-IniVal -Path $iniPath -Section "Progression" -Key "RedOrbPreset" -Value "$RedOrbPreset"
Set-IniVal -Path $iniPath -Section "Progression" -Key "PurpleOrbPreset" -Value "$PurpleOrbPreset"
$presetDesc = if ($isEn) { $presetNamesEn[$PurpleOrbPreset] } else { $presetNamesCn[$PurpleOrbPreset] }
Write-Host (Msg "  [OK] 已写入紫魔魂石扩容档位 -> dmc5_yamato.ini [Progression] PurpleOrbPreset=$PurpleOrbPreset ($presetDesc)" "  [OK] Saved Purple Orb preset -> dmc5_yamato.ini [Progression] PurpleOrbPreset=$PurpleOrbPreset ($presetDesc)") -ForegroundColor Green
Set-IniVal -Path $iniPath -Section "Progression" -Key "BlueOrbPreset" -Value "$BlueOrbPreset"
$bluePresetDesc = if ($isEn) { $bluePresetNamesEn[$BlueOrbPreset] } else { $bluePresetNamesCn[$BlueOrbPreset] }
Write-Host (Msg "  [OK] 已写入蓝魔魂石扩容档位 -> dmc5_yamato.ini [Progression] BlueOrbPreset=$BlueOrbPreset ($bluePresetDesc)" "  [OK] Saved Blue Orb preset -> dmc5_yamato.ini [Progression] BlueOrbPreset=$BlueOrbPreset ($bluePresetDesc)") -ForegroundColor Green

# 5. Pure script pak mount + Plan A+ in-place language-pak text injection
#    (Zero Python Required! The mounted script pak NEVER carries a text table,
#     so the English client can never show hollow squares (U+25A1) any more.)
Write-Host ""
Write-Host (Msg "[4/4] 正在配置纯脚本包挂载与全语言包原地文本注入 (自动检测并融合已有模组)..." "[4/4] Configuring the pure script pak mount & in-place text injection for every language pack (with live multi-mod VFS merge)...") -ForegroundColor Cyan

# Commit only a verified, complete sibling file. A failed replace leaves the original intact.
function Publish-ScriptPak {
    $next = $dstMainPak + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    [IO.File]::Copy($stageMainPak, $next)
    if ((Get-FileHash -LiteralPath $next -Algorithm SHA256).Hash -ne $stageHash) {
        throw "Staged script pak changed. Retry installation."
    }
    if (Test-Path -LiteralPath $dstMainPak) {
        [IO.File]::Replace($next, $dstMainPak, [System.Management.Automation.Language.NullString]::Value)
    } else {
        [IO.File]::Move($next, $dstMainPak)
    }
}

# 5.1 旧版独立语言包退役：就地改名为 *.deprecated（不物理删除，避免被误挂载）
$retiredList = New-Object System.Collections.Generic.List[string]
foreach ($oldPak in @(Get-ChildItem -LiteralPath $modSubDir -Filter "DMC5_Yamato_text_*.pak" -File -ErrorAction SilentlyContinue)) {
    if (Test-Path -LiteralPath ($oldPak.FullName + ".deprecated")) { continue }
    try {
        Rename-Item -LiteralPath $oldPak.FullName -NewName ($oldPak.Name + ".deprecated") -Force
        $retiredList.Add($oldPak.Name + ".deprecated") | Out-Null
    } catch {
        Write-Host (Msg "  [警告] 旧版语言包改名失败: $($oldPak.FullName)" "  [WARN] Failed to rename legacy text pak: $($oldPak.FullName)") -ForegroundColor Yellow
    }
}
foreach ($rp in @($retiredList)) {
    Write-Host (Msg "  [OK] 旧版独立语言包已退役（改名保留）: $rp" "  [OK] Legacy standalone text pak retired (renamed, kept): $rp") -ForegroundColor Gray
}

# Disabled DLMM can still retain old text mounts. Remove only those lines.
if (-not $dlmmEnabled -and (Test-Path -LiteralPath $dlmmIni -PathType Leaf)) {
    $disabledLines = [IO.File]::ReadAllLines($dlmmIni)
    $cleanLines = @($disabledLines | Where-Object { $_ -notmatch '_text_[^\\/]*\.pak' })
    if ($cleanLines.Count -ne $disabledLines.Count) {
        $iniBk = Join-Path $modSubDir "mods.ini.backup-pre-yamato"
        if (-not (Test-Path -LiteralPath $iniBk)) { [IO.File]::Copy($dlmmIni, $iniBk) }
        [IO.File]::WriteAllLines($dlmmIni, [string[]]$cleanLines, [Text.UTF8Encoding]::new($false))
    }
}
if ($dlmmEnabled) {
    if ([IO.File]::ReadAllText($dlmmIni) -cne $iniSnapshot) { throw "mods.ini changed. Retry installation." }
    $iniBk = Join-Path $modSubDir "mods.ini.backup-pre-yamato"
    if (-not (Test-Path -LiteralPath $iniBk)) {
        Copy-Item -LiteralPath $dlmmIni -Destination $iniBk -Force
    }
    Publish-ScriptPak
    # mods.ini keeps exactly ONE mount line (the script pak carries no text at all).
    $lineMain = "Data3.pak = mods\DMC5_Yamato\DMC5_Yamato.pak"

    $outLines = New-Object System.Collections.Generic.List[string]
    $inMounts = $false
    $insertAt = -1
    foreach ($l in $iniLines) {
        if ($l -match '^\s*Data3\.pak\s*=.*DMC5_Yamato\.pak' -or $l -match '_text_[^\\/]*\.pak') { continue }
        if ($misplacedHF -and $l -eq $misplacedHF) { continue }
        $outLines.Add($l)
        if ($l.Trim().StartsWith('[')) { $inMounts = $l.Trim() -eq '[PakMounts]' }
        if ($inMounts) { $insertAt = $outLines.Count }
    }
    if ($insertAt -lt 0) {
        $outLines.Add('[PakMounts]')
        $insertAt = $outLines.Count
    }
    if ($misplacedHF) {
        $outLines.Insert($insertAt, $misplacedHF)
        $insertAt++
    }
    $outLines.Insert($insertAt, $lineMain)
    [System.IO.File]::WriteAllLines($dlmmIni, $outLines, (New-Object System.Text.UTF8Encoding($false)))

    Write-Host (Msg "  [OK] 已动态融合已有 DLMM 模组 (共 $($priorPaks.Count) 个前置包) 并挂载纯脚本包至 mods\mods.ini！" "  [OK] Dynamically merged $($priorPaks.Count) prior DLMM pak(s) and mounted the pure script pak in mods\mods.ini!") -ForegroundColor Green
    Write-Host "       -> $lineMain" -ForegroundColor Gray

    # A legacy non-DLMM install may have left a text table inside DW\Data3.pak
    # -> strip that single entry only (never roll the whole pak back).
    $data3Legacy = Join-Path $GameRoot "DW\Data3.pak"
    if (Test-Path -LiteralPath $data3Legacy) {
        if ((Test-YamatoOwnedPak $data3Legacy) -and (Test-PakHasTextTable $data3Legacy)) {
            try {
                $stripRes = Remove-EntryFromPak -PakPath $data3Legacy -EntryName "data/maps/common_texts_all.bin"
                if ($stripRes.Changed) {
                    Write-Host (Msg "  [OK] 已从 DW\Data3.pak 剥离旧版残留文本表" "  [OK] Stripped the legacy text table from DW\Data3.pak") -ForegroundColor Green
                }
            } catch {
                Write-Host (Msg "  [警告] 剥离 DW\Data3.pak 旧文本表失败: $($_.Exception.Message)" "  [WARN] Failed to strip the legacy text table from DW\Data3.pak: $($_.Exception.Message)") -ForegroundColor Yellow
            }
        } else {
            Write-Host (Msg "  [提示] DW\Data3.pak 非本模组自有包或不含文本表，已跳过文本表剥离以免误伤" "  [INFO] DW\Data3.pak is not owned by this mod or carries no text table - legacy text table strip skipped to avoid collateral damage") -ForegroundColor Gray
        }
    }
} else {
    $currentHash = $null
    if (Test-Path -LiteralPath $data3Dst) { $currentHash = (Get-FileHash -LiteralPath $data3Dst -Algorithm SHA256).Hash }
    if ($currentHash -ne $data3Hash) { throw "Data3.pak changed. Retry installation." }
    if ($data3Hash -and -not $isPureYamato -and -not (Test-Path -LiteralPath $data3Bk)) {
        [IO.File]::Copy($data3Dst, $data3Bk)
    }
    Publish-ScriptPak
    Write-Host (Msg "  [OK] 已安装纯脚本包 -> DW\Data3.pak" "  [OK] Installed scripts -> DW\Data3.pak") -ForegroundColor Green
}

# 5.2 统一语言包增量注入（DLMM 与非 DLMM 模式均执行）
$cnJsonPath = Join-Path $filesDir "newtexts_cn.json"
$enJsonPath = Join-Path $filesDir "newtexts_en.json"
foreach ($jPath in @($cnJsonPath, $enJsonPath)) {
    if (-not (Test-Path -LiteralPath $jPath)) {
        Write-Host (Msg "[错误] 缺少本地化词条文件: $jPath" "[ERROR] Missing localization entries file: $jPath") -ForegroundColor Red
        exit 4
    }
}

$textResult = $null
try {
    $textResult = Invoke-YamatoTextPatch -GameRoot $GameRoot -CnJsonPath $cnJsonPath -EnJsonPath $enJsonPath
} catch {
    Write-Host (Msg "[错误] 本地化文本注入失败: $($_.Exception.Message)" "[ERROR] Localization text injection failed: $($_.Exception.Message)") -ForegroundColor Red
    exit 5
}

$patchedPakList   = @($textResult.PatchedPaks)
$patchedLooseList = @($textResult.PatchedLoose)
$textErrList      = @($textResult.Errors)

Write-Host (Msg "  [OK] 已向已安装语言包原地增量注入 6 条阎魔刀本地化词条：" "  [OK] Injected 6 Yamato localization entries in place into the installed language packs:") -ForegroundColor Green
foreach ($tp in $patchedPakList)   { Write-Host ("       -> (pak)   " + $tp) -ForegroundColor Gray }
foreach ($tl in $patchedLooseList) { Write-Host ("       -> (loose) " + $tl) -ForegroundColor Gray }
if ($patchedPakList.Count -eq 0 -and $patchedLooseList.Count -eq 0) {
    Write-Host (Msg "       (未发现可注入的语言包或散装文本表，请确认游戏已安装对应语言包)" "       (No injectable language pack or loose text table found - please check the installed language packs)") -ForegroundColor Yellow
}
if ($textErrList.Count -gt 0) {
    Write-Host (Msg "  [错误] 本地化文本注入出现错误：" "  [ERROR] Localization text injection reported errors:") -ForegroundColor Red
    foreach ($te in $textErrList) { Write-Host ("       " + $te) -ForegroundColor Red }
    exit 6
}

# 5.3 manifest 账本（含文本注入账目，供卸载脚本精准回滚）
$manifestObj = [ordered]@{
    version            = $ModVersion
    mode               = $mountMode
    red_orb_preset     = $RedOrbPreset
    purple_orb_preset  = $PurpleOrbPreset
    blue_orb_preset    = $BlueOrbPreset
    installed_at       = (Get-Date -Format "yyyy-MM-dd HH:mm:ss")
    text_patch_mode    = "inplace_6keys"
    text_keys          = @($textResult.Keys)
    text_patched_paks  = @($patchedPakList)
    text_patched_loose = @($patchedLooseList)
}
$manifestJson = ($manifestObj | ConvertTo-Json -Depth 6)
$manifestPath = Join-Path $modSubDir "install_manifest.json"
[System.IO.File]::WriteAllText($manifestPath, $manifestJson, (New-Object System.Text.UTF8Encoding($false)))
Write-Host (Msg "  [OK] 已写入安装账本 -> mods\DMC5_Yamato\install_manifest.json (v$ModVersion)" "  [OK] Wrote the install ledger -> mods\DMC5_Yamato\install_manifest.json (v$ModVersion)") -ForegroundColor Green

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
