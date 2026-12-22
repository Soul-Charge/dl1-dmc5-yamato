param(
    [string]$GameRoot = "",
    [ValidateSet("", "cn", "en")]
    [string]$UiLang = ""
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

if ([string]::IsNullOrWhiteSpace($UiLang)) {
    $cult = [System.Globalization.CultureInfo]::CurrentUICulture.Name
    if ($cult -match '^zh') { $UiLang = "cn" } else { $UiLang = "en" }
}
$isEn = ($UiLang -eq "en")
function Msg([string]$cn, [string]$en) { if ($isEn) { return $en } else { return $cn } }

function Get-IniVal([string]$path, [string]$sec, [string]$key, [string]$def) {
    if (-not (Test-Path -LiteralPath $path)) { return $def }
    $inSec = $false
    $secLower = $sec.Trim().ToLowerInvariant()
    $keyLower = $key.Trim().ToLowerInvariant()
    foreach ($rawLn in [System.IO.File]::ReadAllLines($path, [System.Text.Encoding]::UTF8)) {
        $ln = $rawLn.Trim()
        if ($ln.Length -eq 0 -or $ln.StartsWith(";") -or $ln.StartsWith("#")) { continue }
        if ($ln.StartsWith("[") -and $ln.EndsWith("]")) {
            $curSec = $ln.Substring(1, $ln.Length - 2).Trim().ToLowerInvariant()
            $inSec = ($curSec -eq $secLower)
            continue
        }
        if ($inSec) {
            $eq = $ln.IndexOf("=")
            if ($eq -gt 0) {
                $k = $ln.Substring(0, $eq).Trim().ToLowerInvariant()
                if ($k -eq $keyLower) {
                    return $ln.Substring($eq + 1).Trim()
                }
            }
        }
    }
    return $def
}

function Set-IniVal([string]$path, [string]$sec, [string]$key, [string]$val) {
    $lines = New-Object System.Collections.Generic.List[string]
    if (Test-Path -LiteralPath $path) {
        foreach ($l in [System.IO.File]::ReadAllLines($path, [System.Text.Encoding]::UTF8)) {
            $lines.Add($l)
        }
    }
    $secLower = $sec.Trim().ToLowerInvariant()
    $keyLower = $key.Trim().ToLowerInvariant()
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
        $lines.Add("[$sec]")
        $lines.Add("$key=$val")
    } else {
        $updated = $false
        for ($i = $secStart + 1; $i -lt $secEnd; $i++) {
            $t = $lines[$i].Trim()
            if ($t.Length -eq 0 -or $t.StartsWith(";") -or $t.StartsWith("#")) { continue }
            $eq = $t.IndexOf("=")
            if ($eq -gt 0) {
                $k = $t.Substring(0, $eq).Trim().ToLowerInvariant()
                if ($k -eq $keyLower) {
                    $lines[$i] = "$key=$val"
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
            $lines.Insert($insIdx, "$key=$val")
        }
    }
    [System.IO.File]::WriteAllLines($path, $lines, (New-Object System.Text.UTF8Encoding($false)))
}

function Format-PurplePreset([string]$val) {
    switch ($val) {
        "0" { return (Msg "0 - 稳健档 (满10格共 14 颗)" "0 - Steady (14 Purple Orbs)") }
        "2" { return (Msg "2 - 硬核档 (满10格共 45 颗)" "2 - Hardcore (45 Purple Orbs)") }
        default { return (Msg "1 - 耐玩档 (满10格共 18 颗 · 默认)" "1 - Standard (18 Purple Orbs, default)") }
    }
}

function Format-BluePreset([string]$val) {
    switch ($val) {
        "0" { return (Msg "0 - 稳健档 (满10级共 120 颗)" "0 - Steady (120 Blue Orbs)") }
        "2" { return (Msg "2 - 硬核档 (满10级共 320 颗)" "2 - Hardcore (320 Blue Orbs)") }
        default { return (Msg "1 - 耐玩档 (满10级共 200 颗 · 默认)" "1 - Standard (200 Blue Orbs, default)") }
    }
}

function Find-DyingLightRoot {
    foreach ($reg in @("HKCU:\Software\Valve\Steam", "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam", "HKLM:\SOFTWARE\Valve\Steam")) {
        if (Test-Path $reg) {
            try {
                $sp = (Get-ItemProperty -Path $reg -ErrorAction SilentlyContinue).SteamPath
                if ($sp) {
                    $sp = $sp -replace '/', '\'
                    $c1 = Join-Path $sp "steamapps\common\Dying Light"
                    if (Test-Path (Join-Path $c1 "DyingLightGame.exe")) { return $c1 }
                    $vdf = Join-Path $sp "steamapps\libraryfolders.vdf"
                    if (Test-Path $vdf) {
                        foreach ($line in (Get-Content $vdf -ErrorAction SilentlyContinue)) {
                            if ($line -match '"path"\s+"([^"]+)"') {
                                $c2 = Join-Path ($Matches[1] -replace '\\\\', '\') "steamapps\common\Dying Light"
                                if (Test-Path (Join-Path $c2 "DyingLightGame.exe")) { return $c2 }
                            }
                        }
                    }
                }
            } catch {}
        }
    }
    foreach ($d in (Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
        $c = Join-Path $d.Root "SteamLibrary\steamapps\common\Dying Light"
        if (Test-Path (Join-Path $c "DyingLightGame.exe")) { return $c }
    }
    return ""
}

if ([string]::IsNullOrWhiteSpace($GameRoot)) { $GameRoot = Find-DyingLightRoot }
if ([string]::IsNullOrWhiteSpace($GameRoot) -or (-not (Test-Path (Join-Path $GameRoot "DyingLightGame.exe")))) {
    $GameRoot = (Read-Host (Msg "请粘贴《消逝的光芒》安装目录完整路径" "Paste full path to your Dying Light directory")).Trim('"').Trim()
}
$iniPath = Join-Path $GameRoot "dmc5_yamato.ini"

while ($true) {
    Clear-Host
    $redPreset = Get-IniVal $iniPath "Progression" "RedOrbPreset" "1"
    $preset   = Get-IniVal $iniPath "Progression" "PurpleOrbPreset" "1"
    $bpreset  = Get-IniVal $iniPath "Progression" "BlueOrbPreset" "1"
    $theme    = Get-IniVal $iniPath "UI" "ReticleBlueTheme" "0"
    $f9Menu   = Get-IniVal $iniPath "UI" "EnableTuningMenu" "0"
    $iaiMul   = Get-IniVal $iniPath "YamatoMoves" "ComboA1DamageMul" "0.85"
    $rapidMul = Get-IniVal $iniPath "YamatoMoves" "RapidSlashDamageMul" "1.50"
    $jcThresh = Get-IniVal $iniPath "JudgementCut" "ChargeThresholdMs" "500.0"
    $jcNorm   = Get-IniVal $iniPath "JudgementCut" "NormalDamageMul" "1.50"
    $jjc12Mul = Get-IniVal $iniPath "JudgementCut" "Jjc12DamageMul" "3.00"
    $jjc3Mul  = Get-IniVal $iniPath "JudgementCut" "Jjc3FinisherDamageMul" "3.60"
    $vol      = Get-IniVal $iniPath "Audio" "MasterSfxVolume" "0.85"
    $dtInit   = Get-IniVal $iniPath "DevilTrigger" "InitialRunes" "3.0"

    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host (Msg "  DL1 x DMC5 阎魔刀 & 幻影剑 参数配置工具 (dmc5_yamato.ini)" "  DL1 x DMC5 Yamato & Mirage Blades Configurator") -ForegroundColor Cyan
    Write-Host "  $iniPath" -ForegroundColor Gray
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host ("  [1] " + (Msg "紫魔魂石扩容需求档位" "Purple Orb DT Expansion Preset") + " : " + (Format-PurplePreset $preset))
    Write-Host ("  [2] " + (Msg "锁定环配色主题" "Lock-On Ring Theme") + " : " + $(if ($theme -eq "1") { Msg "维吉尔深蓝环 (Vergil Deep Blue)" "Vergil Deep Blue" } else { Msg "DMC5 原版青绿环 (DMC5 Mint Emerald)" "DMC5 Mint Emerald" }))
    Write-Host ("  [3] " + (Msg "居合与次元斩倍率" "Iai & Judgement Cut Multipliers") + " : " + (Msg "拔刀 ${iaiMul}x / 疾走 ${rapidMul}x / 蓄力 ${jcThresh}ms / JC ${jcNorm}x / JJC#1-2 ${jjc12Mul}x / JJC#3 ${jjc3Mul}x" "Iai ${iaiMul}x / Rapid ${rapidMul}x / Charge ${jcThresh}ms / JC ${jcNorm}x / JJC#1-2 ${jjc12Mul}x / JJC#3 ${jjc3Mul}x"))
    Write-Host ("  [4] " + (Msg "维吉尔音效总音量" "Master Vergil SFX Volume") + " : $vol")
    Write-Host ("  [5] " + (Msg "初始紫色 DT 魔力格数" "Initial Purple DT Runes") + " : $dtInit / 10")
    Write-Host ("  [6] " + (Msg "游戏内 F9 实时调参面板" "In-Game F9 Tuning Menu") + " : " + $(if ($f9Menu -eq "1") { "ON" } else { "OFF" }))
    Write-Host ("  [7] " + (Msg "蓝魔魂石最大生命扩容档位" "Blue Orb Max-HP Expansion Preset") + " : " + (Format-BluePreset $bpreset))
    Write-Host ("  [8] " + (Msg "红魂价格（0 稳健 / 1 主线默认 / 2 硬核原价）" "Red Orb prices (0 Steady / 1 Story default / 2 Hardcore original)") + " : $redPreset")
    Write-Host ("  [0] " + (Msg "保存并退出" "Save & Exit"))
    Write-Host ""
    Write-Host (Msg "  提示: 阎魔刀本体与幻影剑伤害请在游戏内 ESC 菜单「阎魔刀强化」用红魂升级；" "  Note: Upgrade Body/Mirage damage & skills with Red Orbs in the ESC pause menu;") -ForegroundColor Gray
    Write-Host (Msg "        紫魔魂石扩容档位仅在此工具或安装时修改，下次启动游戏生效且绝不回退已扩容格数。" "        Purple Orb preset changes apply on next game launch and never shrink unlocked DT runes.") -ForegroundColor Gray
    Write-Host (Msg "        蓝魔魂石扩容档位仅影响尚未解锁的生命上限阶梯，绝不回退已扩容等级。" "        Blue Orb preset only affects future max-HP tiers and never shrinks unlocked levels.") -ForegroundColor Gray
    Write-Host ""

    $choice = (Read-Host (Msg "请输入选项序号 [0-8]" "Select option [0-8]")).Trim()
    switch ($choice) {
        "8" {
            $nr = (Read-Host (Msg "红魂价格 [0/1/2，回车保持当前，下次启动生效]" "Red Orb prices [0/1/2, Enter to keep, applies on restart]")).Trim()
            if ($nr -match '^[012]$') { Set-IniVal $iniPath "Progression" "RedOrbPreset" $nr }
        }
        "1" {
            Write-Host ""
            if ($isEn) {
                Write-Host "  [0] Steady   ( 14 Purple Orbs total : 1 / 1 / 1 / 2 / 2 / 3 /  4)"
                Write-Host "  [1] Standard ( 18 Purple Orbs total : 1 / 1 / 2 / 2 / 3 / 4 /  5)  [Default]"
                Write-Host "  [2] Hardcore ( 45 Purple Orbs total : 2 / 3 / 4 / 5 / 7 / 10 / 14)"
                $np = (Read-Host "Select Purple Orb preset [0/1/2, Enter to keep current]").Trim()
            } else {
                Write-Host "  [0] 稳健档  (满10格共 14 颗 : 1 / 1 / 1 / 2 / 2 / 3 /  4)"
                Write-Host "  [1] 耐玩档  (满10格共 18 颗 : 1 / 1 / 2 / 2 / 3 / 4 /  5)  [默认]"
                Write-Host "  [2] 硬核档  (满10格共 45 颗 : 2 / 3 / 4 / 5 / 7 / 10 / 14)"
                $np = (Read-Host "请输入紫魔魂石档位序号 [0/1/2，回车保持当前]").Trim()
            }
            if ($np -match '^[012]$') { Set-IniVal $iniPath "Progression" "PurpleOrbPreset" $np }
        }
        "2" { Set-IniVal $iniPath "UI" "ReticleBlueTheme" ($(if ($theme -eq "1") { "0" } else { "1" })) }
        "3" {
            $ia = (Read-Host (Msg "输入居合拔刀一闪倍率 (默认 0.85，回车保持当前)" "Enter IaiSlash damage multiplier (default 0.85, Enter to keep)")).Trim()
            if ($ia -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "YamatoMoves" "ComboA1DamageMul" $ia }
            $rp = (Read-Host (Msg "输入疾走居合倍率 (默认 1.50，回车保持当前)" "Enter RapidSlash damage multiplier (default 1.50, Enter to keep)")).Trim()
            if ($rp -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "YamatoMoves" "RapidSlashDamageMul" $rp }
            $ct = (Read-Host (Msg "输入次元斩蓄力阈值毫秒数 (默认 500.0，回车保持当前)" "Enter Judgement Cut charge threshold ms (default 500.0, Enter to keep)")).Trim()
            if ($ct -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "ChargeThresholdMs" $ct }
            $mn = (Read-Host (Msg "输入普通次元斩 JC 总倍率 (默认 1.50，回车保持当前)" "Enter Normal JC total damage multiplier (default 1.50, Enter to keep)")).Trim()
            if ($mn -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "NormalDamageMul" $mn }
            $m12 = (Read-Host (Msg "输入完美连斩 JJC #1/#2 总倍率 (默认 3.00，回车保持当前)" "Enter JJC #1/#2 total damage multiplier (default 3.00, Enter to keep)")).Trim()
            if ($m12 -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "Jjc12DamageMul" $m12 }
            $m3 = (Read-Host (Msg "输入完美连斩终结 JJC #3 总倍率 (默认 3.60，回车保持当前)" "Enter JJC #3 Finisher total damage multiplier (default 3.60, Enter to keep)")).Trim()
            if ($m3 -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "Jjc3FinisherDamageMul" $m3 }
        }
        "4" {
            $v = (Read-Host (Msg "输入音效总音量 (0.0 ~ 1.5，默认 0.85)" "Enter Master SFX Volume (0.0 ~ 1.5, default 0.85)")).Trim()
            if ($v -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "Audio" "MasterSfxVolume" $v }
        }
        "5" {
            $d = (Read-Host (Msg "输入进入游戏时的初始 DT 格数 (0 ~ 10，默认 3.0，测试满魔可填 10)" "Enter Initial DT Runes (0 ~ 10, default 3.0)")).Trim()
            if ($d -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "DevilTrigger" "InitialRunes" $d }
        }
        "6" { Set-IniVal $iniPath "UI" "EnableTuningMenu" ($(if ($f9Menu -eq "1") { "0" } else { "1" })) }
        "7" {
            Write-Host ""
            if ($isEn) {
                Write-Host "  [0] Steady   (120 Blue Orbs total : 1 / 2 / 3 / 5 / 8 / 11 / 15 / 20 / 25 / 30)"
                Write-Host "  [1] Standard (200 Blue Orbs total : 1 / 2 / 4 / 8 / 12 / 18 / 25 / 32 / 42 / 56)  [Default]"
                Write-Host "  [2] Hardcore (320 Blue Orbs total : 1 / 3 / 6 / 10 / 16 / 24 / 35 / 50 / 75 / 100)"
                $nb = (Read-Host "Select Blue Orb preset [0/1/2, Enter to keep current]").Trim()
            } else {
                Write-Host "  [0] 稳健档  (满10级共 120 颗 : 1 / 2 / 3 / 5 / 8 / 11 / 15 / 20 / 25 / 30)"
                Write-Host "  [1] 耐玩档  (满10级共 200 颗 : 1 / 2 / 4 / 8 / 12 / 18 / 25 / 32 / 42 / 56)  [默认]"
                Write-Host "  [2] 硬核档  (满10级共 320 颗 : 1 / 3 / 6 / 10 / 16 / 24 / 35 / 50 / 75 / 100)"
                $nb = (Read-Host "请输入蓝魔魂石档位序号 [0/1/2，回车保持当前]").Trim()
            }
            if ($nb -match '^[012]$') { Set-IniVal $iniPath "Progression" "BlueOrbPreset" $nb }
        }
        "0" {
            Write-Host (Msg "[OK] 配置已保存至 $iniPath" "[OK] Configuration saved to $iniPath") -ForegroundColor Green
            exit 0
        }
    }
}
