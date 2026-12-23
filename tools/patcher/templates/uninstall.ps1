param(
    [string]$GameRoot = "",
    [ValidateSet("", "cn", "en")]
    [string]$UiLang = "",
    [switch]$NonInteractive
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

# 共享库：common_texts_all.bin 逐键读写 / 语言包原地增量注入与精准回滚
#   Invoke-YamatoTextUnpatch / Remove-EntryFromPak / Test-DlmmEnabled
. (Join-Path $PSScriptRoot "lib_textsbin.ps1")

if ([string]::IsNullOrWhiteSpace($UiLang)) {
    $cult = [System.Globalization.CultureInfo]::CurrentUICulture.Name
    if ($cult -match '^zh') { $UiLang = "cn" } else { $UiLang = "en" }
}
$isEn = ($UiLang -eq "en")

function Msg([string]$cn, [string]$en) {
    if ($isEn) { return $en } else { return $cn }
}

# Read-only probe: does this binary embed the ASCII byte sequence of $needle?
# Used to tell an OLD Yamato plugin DLL (which reads dmc5_yamato.ini) apart from a
# genuine third-party / system msacm32.dll that must be handed back to the game.
function Test-BinaryContainsAscii([string]$path, [string]$needle) {
    $bytes = $null
    try { $bytes = [System.IO.File]::ReadAllBytes($path) } catch { return $false }
    if ($null -eq $bytes -or $bytes.Length -lt $needle.Length) { return $false }
    $text = $null
    try {
        # ISO-8859-1 maps every byte 1:1 to a char, so an ordinal substring search
        # over the decoded text is exactly equivalent to a raw byte-sequence search.
        $text = [System.Text.Encoding]::GetEncoding(28591).GetString($bytes)
    } catch {
        try { $text = [System.Text.Encoding]::ASCII.GetString($bytes) } catch { return $false }
    }
    if ($null -eq $text) { return $false }
    return ($text.IndexOf($needle, [System.StringComparison]::Ordinal) -ge 0)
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

# 1. Restore game containers:
#    - *.backup-pre-yamato  -> Move-Item straight onto the target container (keeps HF Blades & other installed mods intact)
#    - *.backup-vanilla     -> Copy-Item fallback (the shared vanilla baseline file itself is NEVER moved/deleted)
#    - neither              -> loud yellow [WARN] naming the container + counted as "not restored"
Write-Host (Msg "[1/4] 正在还原游戏容器 (优先 *.backup-pre-yamato，其次 *.backup-vanilla 兜底)..." "[1/4] Restoring game containers (*.backup-pre-yamato first, *.backup-vanilla fallback)...") -ForegroundColor Cyan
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
$restoredPre       = 0
$restoredVanilla   = 0
$missingContainers = 0
$restoreErrors     = 0
foreach ($rel in $rels) {
    $tFile = Join-Path $GameRoot $rel
    $preBk = $tFile + ".backup-pre-yamato"
    $vanBk = $tFile + ".backup-vanilla"
    if (Test-Path -LiteralPath $preBk) {
        Write-Host ("  {0} ..." -f $rel) -NoNewline
        try {
            $bkLen = (Get-Item -LiteralPath $preBk).Length
            Move-Item -LiteralPath $preBk -Destination $tFile -Force
            $restoredPre++
            Write-Host (Msg " [OK] 已从 pre-yamato 快照无损还原 ($bkLen B，保留高频刀等已装模组)" " [OK] Restored from pre-Yamato snapshot ($bkLen B, HF Blades & other mods preserved)") -ForegroundColor Green
        } catch {
            Write-Host (Msg (" [失败] 还原出错: " + $_.Exception.Message) (" [FAILED] Restore error: " + $_.Exception.Message)) -ForegroundColor Red
            $restoreErrors++
        }
    } elseif (Test-Path -LiteralPath $vanBk) {
        Write-Host ("  {0} ..." -f $rel) -NoNewline
        try {
            $bkLen = (Get-Item -LiteralPath $vanBk).Length
            # Copy (never move): the shared .backup-vanilla baseline must survive for other mods & future reinstalls
            Copy-Item -LiteralPath $vanBk -Destination $tFile -Force
            $restoredVanilla++
            Write-Host (Msg " [OK] 未找到 pre-yamato 快照，已从 vanilla 备份还原 ($bkLen B，.backup-vanilla 原件保留)" " [OK] No pre-Yamato snapshot; restored from vanilla backup ($bkLen B, .backup-vanilla left intact)") -ForegroundColor Yellow
        } catch {
            Write-Host (Msg (" [失败] 还原出错: " + $_.Exception.Message) (" [FAILED] Restore error: " + $_.Exception.Message)) -ForegroundColor Red
            $restoreErrors++
        }
    } else {
        Write-Host (Msg "  [WARN] 未找到任何备份，未能还原: $rel" "  [WARN] No backup found, container NOT restored: $rel") -ForegroundColor Yellow
        $missingContainers++
    }
}

# 2. Precisely remove the 6 Yamato text entries from the language packs and the
#    loose text tables (Plan A+). The language packs are NEVER rolled back as a
#    whole, so entries owned by other mods (HF Blades & co.) stay intact.
#    This MUST run before mods\DMC5_Yamato is archived, because it reads the
#    install ledger from that folder.
Write-Host (Msg "[2/4] 正在从语言包与散装文本表中精准移除阎魔刀词条..." "[2/4] Precisely removing the Yamato text entries from language packs & loose text tables...") -ForegroundColor Cyan

$modSubDir = Join-Path $GameRoot "mods\DMC5_Yamato"
$manifestPath = Join-Path $modSubDir "install_manifest.json"

$mObj = $null
$manifestKeys  = @()
$manifestPaks  = @()
$manifestLoose = @()

if (Test-Path -LiteralPath $manifestPath) {
    try {
        $rawManifest = [System.IO.File]::ReadAllText($manifestPath, [System.Text.Encoding]::UTF8)
        $mObj = ConvertFrom-Json -InputObject $rawManifest
        $propNames = @($mObj.PSObject.Properties | ForEach-Object { $_.Name })
        if ($propNames -contains "text_keys")         { $manifestKeys  = @($mObj.text_keys) }
        if ($propNames -contains "text_patched_paks")  { $manifestPaks  = @($mObj.text_patched_paks) }
        if ($propNames -contains "text_patched_loose") { $manifestLoose = @($mObj.text_patched_loose) }
    } catch {
        Write-Host (Msg "  [警告] 读取 manifest 失败，将使用内置 6 词条清单: $($_.Exception.Message)" "  [WARN] Failed to read manifest; using the built-in 6-entry list: $($_.Exception.Message)") -ForegroundColor Yellow
    }
} else {
    Write-Host (Msg "  [提示] 未找到 install_manifest.json，将使用内置 6 词条清单" "  [INFO] install_manifest.json not found; using the built-in 6-entry list") -ForegroundColor Yellow
}

# Fallback list: exactly the 6 keys of patches/texts/newtexts_cn.json
$textKeys = $manifestKeys
if ($textKeys.Count -eq 0) {
    $textKeys = @(
        "DMC5_Yamato_N",
        "DMC5_Yamato_D",
        "Craftplan_DMC5_Yamato_N",
        "Craftplan_DMC5_Yamato_D",
        "Craftplan_DMC5_Yamato_Resonance_N",
        "Craftplan_DMC5_Yamato_Resonance_D"
    )
    Write-Host (Msg "  [提示] manifest 缺失或无 text_keys，回退使用内置 6 个词条键" "  [INFO] manifest missing text_keys; falling back to the built-in 6 entry keys") -ForegroundColor Yellow
}

$textCleanupFailed = $false
try {
    $unpatchResult = Invoke-YamatoTextUnpatch -GameRoot $GameRoot -Keys $textKeys -ManifestPaks $manifestPaks -ManifestLoose $manifestLoose
    $upPaks  = @($unpatchResult.UnpatchedPaks)
    $upLoose = @($unpatchResult.UnpatchedLoose)
    $upErrs  = @($unpatchResult.Errors)

    Write-Host (Msg ("  [OK] 已逐键移除 6 条词条：语言包 {0} 个，散装文本表 {1} 个" -f $upPaks.Count, $upLoose.Count) ("  [OK] Removed the 6 entries key-by-key: {0} language pack(s), {1} loose text table(s)" -f $upPaks.Count, $upLoose.Count)) -ForegroundColor Green
    foreach ($up in $upPaks)   { Write-Host ("       -> (pak)   " + $up) -ForegroundColor Gray }
    foreach ($up in $upLoose) { Write-Host ("       -> (loose) " + $up) -ForegroundColor Gray }
    if ($upPaks.Count -eq 0 -and $upLoose.Count -eq 0) {
        Write-Host (Msg "       (未发现需要清理的词条，可能未曾注入或已被还原)" "       (No entries found to clean - maybe never injected or already restored)") -ForegroundColor Gray
    }
    if ($upErrs.Count -gt 0) {
        $textCleanupFailed = $true
        Write-Host (Msg "  [错误] 文本词条清理出现错误：" "  [ERROR] Text entry cleanup reported errors:") -ForegroundColor Red
        foreach ($ue in $upErrs) { Write-Host ("       " + $ue) -ForegroundColor Red }
    }
} catch {
    $textCleanupFailed = $true
    Write-Host (Msg "[错误] 文本词条清理失败: $($_.Exception.Message)" "[ERROR] Text entry cleanup failed: $($_.Exception.Message)") -ForegroundColor Red
}

# 3. Restore Data3.pak or clean DLMM mods.ini
Write-Host (Msg "[3/4] 正在移除脚本包挂载条目..." "[3/4] Restoring script loader configuration...") -ForegroundColor Cyan
$data3Bk  = Join-Path $GameRoot "DW\Data3.pak.backup-pre-yamato"
$data3Dst = Join-Path $GameRoot "DW\Data3.pak"
$hadData3Backup = Test-Path -LiteralPath $data3Bk
if ($hadData3Backup) {
    if (Test-Path -LiteralPath $data3Dst) {
        Move-Item -LiteralPath $data3Dst -Destination (Join-Path $quarantineDir "Data3.pak.yamato") -Force
    }
    Move-Item -LiteralPath $data3Bk -Destination $data3Dst -Force
    Write-Host (Msg "  [OK] 已还原安装前的 DW\Data3.pak" "  [OK] Restored previous DW\Data3.pak") -ForegroundColor Green
}

# Direct installation without a previous Data3.pak: archive only a byte-identical Yamato package.
if (-not $hadData3Backup -and $mObj.mode -eq "Data3" -and (Test-Path -LiteralPath $data3Dst -PathType Leaf)) {
    $referencePak = Join-Path $installerDir "files\DMC5_Yamato.pak"
    if ((Test-Path -LiteralPath $referencePak -PathType Leaf) -and
        (Get-FileHash -LiteralPath $data3Dst -Algorithm SHA256).Hash -eq (Get-FileHash -LiteralPath $referencePak -Algorithm SHA256).Hash) {
        Move-Item -LiteralPath $data3Dst -Destination (Join-Path $quarantineDir "Data3.pak.yamato")
        Write-Host (Msg "  [OK] 已归档阎魔刀直装脚本包。" "  [OK] Archived the standalone Yamato script package.")
    } else {
        Write-Warning (Msg "保留已变更的 Data3.pak，请确认其他模组的挂载。" "Kept modified Data3.pak. Check other mods before changing it.")
    }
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

# 4. Archive msacm32.dll, dmc5_yamato.csb, and mods\DMC5_Yamato (dmc5_yamato.ini is MOVED out of the game root)
Write-Host (Msg "[4/4] 正在归档原生插件与音频资产..." "[4/4] Archiving native plugin & custom audio assets...") -ForegroundColor Cyan
$dllDst = Join-Path $GameRoot "msacm32.dll"
$dllBk  = Join-Path $GameRoot "msacm32.dll.backup-pre-yamato"
if (Test-Path -LiteralPath $dllDst) {
    Move-Item -LiteralPath $dllDst -Destination (Join-Path $quarantineDir "msacm32.dll") -Force
}
if (Test-Path -LiteralPath $dllBk) {
    # Probe the backup BEFORE restoring it: if it embeds "dmc5_yamato.ini" it is itself an OLD Yamato
    # plugin DLL, so putting it back into the game root would silently re-install an outdated mod.
    # Such a DLL is quarantined into the uninstall archive instead of being restored.
    if (Test-BinaryContainsAscii $dllBk "dmc5_yamato.ini") {
        Move-Item -LiteralPath $dllBk -Destination (Join-Path $quarantineDir "msacm32.dll.backup-pre-yamato") -Force
        Write-Host (Msg "  [OK] 备份是旧版阎魔刀插件 DLL，已隔离到卸载归档（未还原回游戏根目录）" "  [OK] Backup is an OLD Yamato plugin DLL - quarantined into the archive (NOT restored to the game root)") -ForegroundColor Green
    } else {
        Move-Item -LiteralPath $dllBk -Destination $dllDst -Force
        Write-Host (Msg "  [OK] 已还原原版 msacm32.dll (非阎魔刀 DLL)" "  [OK] Restored the original msacm32.dll (not a Yamato DLL)") -ForegroundColor Green
    }
}

$csbDst = Join-Path $GameRoot "DW\Data\dmc5_yamato.csb"
if (Test-Path -LiteralPath $csbDst) {
    Move-Item -LiteralPath $csbDst -Destination (Join-Path $quarantineDir "dmc5_yamato.csb") -Force
}

$rootIni = Join-Path $GameRoot "dmc5_yamato.ini"
if (Test-Path -LiteralPath $rootIni) {
    # Move (not copy): the game root must keep NO leftover dmc5_yamato.ini after uninstalling.
    Move-Item -LiteralPath $rootIni -Destination (Join-Path $quarantineDir "dmc5_yamato.ini.saved") -Force
    Write-Host (Msg "  [OK] dmc5_yamato.ini 已移入卸载归档（游戏根目录不再残留）" "  [OK] dmc5_yamato.ini moved into the archive (no leftover in the game root)") -ForegroundColor Green
}

if (Test-Path -LiteralPath $modSubDir) {
    Move-Item -LiteralPath $modSubDir -Destination (Join-Path $quarantineDir "DMC5_Yamato") -Force
}

Write-Host ""
$statColor = if (($missingContainers -gt 0) -or ($restoreErrors -gt 0)) { "Yellow" } else { "Green" }
Write-Host "============================================================" -ForegroundColor Green
Write-Host (Msg "  还原统计: pre-yamato 还原 $restoredPre 个 / vanilla 兜底还原 $restoredVanilla 个 / 缺失 $missingContainers 个" "  Restore stats: pre-yamato restored $restoredPre / vanilla fallback $restoredVanilla / missing $missingContainers") -ForegroundColor $statColor
if ($restoreErrors -gt 0) {
    Write-Host (Msg "  [WARN] 另有 $restoreErrors 个容器在还原过程中出错" "  [WARN] $restoreErrors container(s) failed during restore") -ForegroundColor Yellow
}
if ($missingContainers -gt 0 -or $restoreErrors -gt 0) {
    Write-Host (Msg "  [WARN] 存在未能还原的游戏容器，本次并非「干净移除」！" "  [WARN] Some containers were NOT restored - this was NOT a clean removal!") -ForegroundColor Yellow
    Write-Host (Msg "  [WARN] 请在 Steam 中右键《消逝的光芒》 -> 属性 -> 已安装文件 -> 验证游戏文件完整性，以修复这些容器。" "  [WARN] Please use Steam -> Right-click Dying Light -> Properties -> Installed Files -> Verify integrity of game files to recover them.") -ForegroundColor Yellow
} elseif ($textCleanupFailed) {
    Write-Host (Msg "  [WARN] 语言包中的阎魔刀词条未能全部清理，本次并非「干净移除」！" "  [WARN] The Yamato text entries could not be fully cleaned from the language packs - this was NOT a clean removal!") -ForegroundColor Red
    Write-Host (Msg "  [WARN] 请参照上方红色错误手动检查对应语言包（common_texts_all.bin）。" "  [WARN] Please check the reported language packs (common_texts_all.bin) manually.") -ForegroundColor Red
} else {
    Write-Host (Msg "  卸载完成！阎魔刀模组已干净移除，高频刀与其他已装模组完好保留。" "  Uninstall Complete! Yamato removed cleanly; HF Blades & other mods preserved.") -ForegroundColor Green
}
Write-Host (Msg "  (卸载归档与配置备份保存在: $quarantineDir)" "  (Archive & saved config stored at: $quarantineDir)") -ForegroundColor Gray
Write-Host "============================================================" -ForegroundColor Green
if ($textCleanupFailed) { exit 7 }
exit 0
