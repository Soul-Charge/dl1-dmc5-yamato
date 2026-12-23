param(
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$HfPak,
    [string]$ScriptPath
)
$ErrorActionPreference = 'Stop'
if (-not $ScriptPath) { $ScriptPath = Join-Path $PSScriptRoot '..\patcher\templates\install.ps1' }
$Installer = (Resolve-Path $Installer).Path
$HfPak = (Resolve-Path $HfPak).Path
$filesDir = Join-Path $Installer 'files'
. (Join-Path $Installer 'lib_textsbin.ps1')
function Msg($cn,$en) { $en }
# Exercise the installer sections without patching any game containers or deploying DLLs.
$src = [IO.File]::ReadAllText((Resolve-Path $ScriptPath))
function Get-Section($start,$end) {
    $a = $src.IndexOf($start)
    $b = $src.IndexOf($end,$a)
    [scriptblock]::Create($src.Substring($a,$b-$a))
}
$prepare = Get-Section 'Add-Type -AssemblyName System.IO.Compression' '# 3. Incremental'
$mount = Get-Section 'function Publish-ScriptPak' '# 5.3 '
$root = Join-Path $PSScriptRoot ("..\..\temp\{0}-hf-{1}" -f (Get-Date -Format yyyyMMdd),[guid]::NewGuid().ToString('N'))
function Assert-Test($ok,$label) { if (-not $ok) { throw "FAILED $case $label" } }
function Invoke-Fixture([string]$case) {
    $GameRoot = Join-Path $root $case
    $workDir = Join-Path $GameRoot 'work'
    $dw = Join-Path $GameRoot 'DW'
    $mods = Join-Path $GameRoot 'mods'
    $ini = Join-Path $mods 'mods.ini'
    $data3 = Join-Path $dw 'Data3.pak'
    $backup = "$data3.backup-pre-yamato"
    $loose = Join-Path $dw 'DataCn\Data\Maps'
    $hfDir = Join-Path $mods 'MGRR_HF_Blades'
    $yam = Join-Path $mods 'DMC5_Yamato'
    New-Item -ItemType Directory -Force -Path $loose,$hfDir,$yam | Out-Null
    $pure = Join-Path $filesDir 'DMC5_Yamato.pak'
    $dlmm = $case -in 'dlmm','eof','conflict','missing','mixed','recoverDLMM'
    if ($case -ne 'solo') {
        [IO.File]::WriteAllText("$GameRoot\avifil32.dll",'fixture')
        [IO.File]::WriteAllText("$hfDir\hf_blades_manifest.json",'{}')
    }
    if ($dlmm) {
        $lines = @('[PakMounts]','Data3.pak = mods\DMC5_Yamato\DMC5_Yamato_text_cn.pak')
        if ($case -eq 'eof') { $lines += '[Other]' }
        if ($case -notin 'mixed','recoverDLMM') { $lines += 'Data3.pak = mods\MGRR_HF_Blades\MGRR_HF_Blades.pak' }
        if ($case -eq 'conflict') {
            Copy-Item $pure "$mods\other.pak"
            $lines += 'Data3.pak = mods\other.pak'
        }
        [IO.File]::WriteAllLines($ini,($lines + '[Other]' + 'keep=yes'))
        if ($case -ne 'missing') { Copy-Item $HfPak "$hfDir\MGRR_HF_Blades.pak" }
    }
    if ($case -in 'direct','disabled','mixed','changed') { Copy-Item $HfPak $data3 }
    if ($case -eq 'disabled') {
        [IO.File]::WriteAllLines($ini,@('[PakMounts]','Data3.pak = mods\DMC5_Yamato\DMC5_Yamato_text_cn.pak'))
        [IO.File]::WriteAllText("$mods\dlmm_config.ini","[General]`nEnableMod=0")
    }
    if ($case -in 'recover','recoverDLMM','lost') { Copy-Item $pure $data3 }
    if ($case -in 'recover','recoverDLMM') { Copy-Item $HfPak $backup }
    if ($case -in 'lost','conflict','missing') {
        $failed = $false
        try { . $prepare } catch { $failed = $_.Exception.Message -match 'Missing active HF|Missing or conflicting weapon|HF Blades scripts missing' }
        Assert-Test $failed 'preflight rejection'
        Assert-Test (-not (Test-Path "$yam\DMC5_Yamato.pak")) 'no mount written'
        Write-Host "PASS $case"
        return
    }
    if ($case -eq 'changed') {
        . $prepare
        Copy-Item $pure $data3 -Force
        $failed = $false
        try { . $mount } catch { $failed = $_.Exception.Message -match 'Data3.pak changed' }
        Assert-Test ($failed -and (Get-FileHash $data3).Hash -eq (Get-FileHash $pure).Hash) 'concurrent edit'
        Write-Host "PASS $case"
        return
    }
    $table = Write-TextsBinBytes -Table ([ordered]@{MGR_HF_Blade_N='HF'})
    $textPath = 'data/maps/common_texts_all.bin'
    [IO.File]::WriteAllBytes("$loose\common_texts_all.bin",$table)
    foreach ($pass in 1,2) {
        . $prepare
        if ($pass -eq 1) {
            foreach ($lang in 'Cn','En') { Write-DeterministicPak "$dw\Data$lang.pak" @{$textPath=$table} }
        }
        . $mount
        Assert-Test ($dlmmEnabled -eq $dlmm) 'mode'
        Assert-Test (-not (Test-PakHasTextTable $dstMainPak)) 'script-only'
        $defs = [Text.Encoding]::ASCII.GetString((Read-VfsEntryBytes @($dstMainPak) 'data/scripts/inventory/inventory_special.scr'))
        $ids = [Text.Encoding]::ASCII.GetString((Read-VfsEntryBytes @($dstMainPak) 'data/scripts/inventory/validitemids.scr'))
        $names = @('DMC5_Yamato')
        if ($case -ne 'solo') {
            $names += 'MGR_HF_Blade','MGR_HF_Murasama'
            Assert-Test ((Read-VfsEntryBytes @($dstMainPak) $hfAudio).Length -gt 0) 'audio'
            if (-not $dlmm) {
                Assert-Test ((Get-FileHash $backup).Hash -eq (Get-FileHash $HfPak).Hash) 'HF snapshot'
                Assert-Test ((Read-VfsEntryBytes @($dstMainPak) 'data/scripts/inventory/tricky_weapons.scr').Length -gt 0) 'extra script'
            }
        }
        foreach ($name in $names) {
            Assert-Test ([regex]::Matches($defs,'(?m)^\s*Item\("'+$name+'",').Count -eq 1) "$name definition"
            Assert-Test ([regex]::Matches($ids,'"'+$name+'"').Count -eq 1) "$name id"
        }
        if ($case -eq 'disabled') { Assert-Test ([IO.File]::ReadAllText($ini).Trim() -eq '[PakMounts]') 'disabled clean' }
        if ($case -eq 'solo') { Assert-Test (-not (Test-Path $backup)) 'no self-backup' }
        if ($case -eq 'recoverDLMM') {
            Assert-Test ((Read-VfsEntryBytes @($dstMainPak) 'data/scripts/inventory/tricky_weapons.scr').Length -gt 0) 'recovered behaviour'
        }
        if ($dlmm) {
            $raw = [IO.File]::ReadAllText($ini)
            if ($case -in 'dlmm','eof') {
                Assert-Test ($raw.IndexOf('MGRR_HF_Blades.pak') -ge 0 -and $raw.IndexOf('MGRR_HF_Blades.pak') -lt $raw.IndexOf('DMC5_Yamato.pak')) 'HF mount order'
            }
            Assert-Test ($raw -notmatch '_text_' -and [regex]::Matches($raw,'DMC5_Yamato\.pak').Count -eq 1 -and $raw.IndexOf('DMC5_Yamato.pak') -lt $raw.IndexOf('[Other]')) 'mount section'
        }
        foreach ($lang in 'Cn','En','Loose') {
            if ($lang -eq 'Loose') { $bytes = [IO.File]::ReadAllBytes("$loose\common_texts_all.bin") }
            else { $bytes = Read-VfsEntryBytes @("$dw\Data$lang.pak") $textPath }
            $decoded = Read-TextsBinBytes -Bytes $bytes
            $expectedName = if ($lang -eq 'En') { 'Yamato' } else { '阎魔刀' }
            Assert-Test ($decoded.DMC5_Yamato_N -eq $expectedName -and $decoded.MGR_HF_Blade_N -eq 'HF') "text $lang"
        }
    }
    Write-Host "PASS $case"
}
foreach ($scenario in 'direct','dlmm','eof','recover','disabled','mixed','recoverDLMM','solo','lost','conflict','missing','changed') { Invoke-Fixture $scenario }
