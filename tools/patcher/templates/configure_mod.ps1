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

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class WinIni {
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
    public static extern uint GetPrivateProfileString(string sec, string key, string def, StringBuilder ret, int size, string path);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
    public static extern bool WritePrivateProfileString(string sec, string key, string val, string path);
}
"@

function Get-IniVal([string]$path, [string]$sec, [string]$key, [string]$def) {
    $sb = New-Object System.Text.StringBuilder 128
    [void][WinIni]::GetPrivateProfileString($sec, $key, $def, $sb, 128, $path)
    return $sb.ToString().Trim()
}

function Set-IniVal([string]$path, [string]$sec, [string]$key, [string]$val) {
    [void][WinIni]::WritePrivateProfileString($sec, $key, $val, $path)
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
    $theme   = Get-IniVal $iniPath "UI" "ReticleBlueTheme" "0"
    $f9Menu  = Get-IniVal $iniPath "UI" "EnableTuningMenu" "0"
    $mDmg    = Get-IniVal $iniPath "MirageBlades" "FixedDamage" "360.0"
    $mScale  = Get-IniVal $iniPath "MirageBlades" "ScaleWithResonance" "0"
    $jcThresh = Get-IniVal $iniPath "JudgementCut" "ChargeThresholdMs" "500.0"
    $jjc12Mul = Get-IniVal $iniPath "JudgementCut" "Jjc12DamageMul" "3.30"
    $jjc3Mul  = Get-IniVal $iniPath "JudgementCut" "Jjc3FinisherDamageMul" "3.60"
    $vol     = Get-IniVal $iniPath "Audio" "MasterSfxVolume" "0.85"
    $dtInit  = Get-IniVal $iniPath "DevilTrigger" "InitialRunes" "3.0"

    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host (Msg "  DL1 x DMC5 阎魔刀 & 幻影剑 参数配置工具 (dmc5_yamato.ini)" "  DL1 x DMC5 Yamato & Mirage Blades Configurator") -ForegroundColor Cyan
    Write-Host "  $iniPath" -ForegroundColor Gray
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host ("  [1] " + (Msg "锁定瞄准环配色主题" "Lock-On Reticle Theme") + " : " + $(if ($theme -eq "1") { Msg "维吉尔冰青蓝 (#45C8FF)" "Vergil Ice Blue (#45C8FF)" } else { Msg "DMC5 原版荧光青翠绿 (#3CE882)" "DMC5 Mint Emerald (#3CE882)" }))
    Write-Host ("  [2] " + (Msg "幻影剑单发固定伤害" "Mirage Blade Fixed Damage") + " : $mDmg  (" + $(if ($mScale -eq "1") { Msg "随共鸣倍率缩放: 开" "Resonance Scale: ON" } else { Msg "纯固定伤害: 开" "Pure Fixed: ON" }) + ")")
    Write-Host ("  [3] " + (Msg "次元斩蓄力与连斩倍率" "Judgement Cut Charge & Chain Mult") + " : " + (Msg "蓄力 ${jcThresh}ms / JJC#1-2 ${jjc12Mul}x / JJC#3 ${jjc3Mul}x" "Charge ${jcThresh}ms / JJC#1-2 ${jjc12Mul}x / JJC#3 ${jjc3Mul}x"))
    Write-Host ("  [4] " + (Msg "维吉尔音效总音量" "Master Vergil SFX Volume") + " : $vol")
    Write-Host ("  [5] " + (Msg "初始紫色 DT 魔力格数" "Initial Purple DT Runes") + " : $dtInit / 10")
    Write-Host ("  [6] " + (Msg "游戏内 F9 实时调参面板" "In-Game F9 Tuning Menu") + " : " + $(if ($f9Menu -eq "1") { "ON" } else { "OFF" }))
    Write-Host ("  [7] " + (Msg "一键切换幻影剑是否随魔力共鸣成长" "Toggle Mirage Blade Resonance Scaling"))
    Write-Host ("  [0] " + (Msg "保存并退出" "Save & Exit"))
    Write-Host ""

    $choice = Read-Host (Msg "请输入选项序号 [0-7]" "Select option [0-7]")
    switch ($choice) {
        "1" { Set-IniVal $iniPath "UI" "ReticleBlueTheme" ($(if ($theme -eq "1") { "0" } else { "1" })) }
        "2" {
            $nv = Read-Host (Msg "输入幻影剑固定伤害数值 (默认 360.0)" "Enter Mirage Blade fixed damage (default 360.0)")
            if ($nv -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "MirageBlades" "FixedDamage" $nv }
        }
        "3" {
            $ct = Read-Host (Msg "输入次元斩蓄力阈值毫秒数 (默认 500.0，回车保持当前)" "Enter Judgement Cut charge threshold ms (default 500.0, Enter to keep)")
            if ($ct -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "ChargeThresholdMs" $ct }
            $m12 = Read-Host (Msg "输入完美连斩 JJC #1/#2 总倍率 (默认 3.30，回车保持当前)" "Enter JJC #1/#2 total damage multiplier (default 3.30, Enter to keep)")
            if ($m12 -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "Jjc12DamageMul" $m12 }
            $m3 = Read-Host (Msg "输入完美连斩终结 JJC #3 总倍率 (默认 3.60，回车保持当前)" "Enter JJC #3 Finisher total damage multiplier (default 3.60, Enter to keep)")
            if ($m3 -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "JudgementCut" "Jjc3FinisherDamageMul" $m3 }
        }
        "4" {
            $v = Read-Host (Msg "输入音效总音量 (0.0 ~ 1.5，默认 0.85)" "Enter Master SFX Volume (0.0 ~ 1.5, default 0.85)")
            if ($v -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "Audio" "MasterSfxVolume" $v }
        }
        "5" {
            $d = Read-Host (Msg "输入进入游戏时的初始 DT 格数 (0 ~ 10，默认 3.0，测试满魔可填 10)" "Enter Initial DT Runes (0 ~ 10, default 3.0)")
            if ($d -match '^\d+(\.\d+)?$') { Set-IniVal $iniPath "DevilTrigger" "InitialRunes" $d }
        }
        "6" { Set-IniVal $iniPath "UI" "EnableTuningMenu" ($(if ($f9Menu -eq "1") { "0" } else { "1" })) }
        "7" { Set-IniVal $iniPath "MirageBlades" "ScaleWithResonance" ($(if ($mScale -eq "1") { "0" } else { "1" })) }
        "0" {
            Write-Host (Msg "[OK] 配置已保存至 $iniPath" "[OK] Configuration saved to $iniPath") -ForegroundColor Green
            exit 0
        }
    }
}
