# Build yamato_patcher.exe (zero-dependency x64 multi-mod incremental container patcher)
$ErrorActionPreference = "Stop"

$srcDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$modRoot = (Resolve-Path (Join-Path $srcDir "..\..")).Path
$workspaceRoot = (Resolve-Path (Join-Path $modRoot "..\..")).Path
$outDir = Join-Path $modRoot "dist"
if (-not (Test-Path $outDir)) {
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
}
$outExe = Join-Path $outDir "yamato_patcher.exe"

# Quarantine any pre-existing binary to workspace Trash/ per P0 no-physical-delete rule
if (Test-Path $outExe) {
    $stamp = Get-Date -Format "yyyyMMdd-HHmmss"
    $trashDir = Join-Path $workspaceRoot "Trash\yamato-patcher-build-$stamp"
    New-Item -ItemType Directory -Force -Path $trashDir | Out-Null
    Move-Item -Path $outExe -Destination (Join-Path $trashDir "yamato_patcher.exe")
}

$gxxCmd = Get-Command g++ -ErrorAction SilentlyContinue
if ($null -ne $gxxCmd) {
    $gxx = $gxxCmd.Source
} else {
    $fallbackGxx = "E:\MyData\__Document__\Study\Computing\C\environment\mingw64\bin\g++.exe"
    if (-not (Test-Path $fallbackGxx)) {
        throw "MinGW-w64 g++.exe not found in PATH or fallback path: $fallbackGxx"
    }
    $env:PATH = "$(Split-Path -Parent $fallbackGxx);$env:PATH"
    $gxx = $fallbackGxx
}

Write-Host "[BUILD] Compiler: $gxx"
& $gxx -O2 -std=c++17 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=1 `
    -Wall -Wextra -Werror `
    (Join-Path $srcDir "yamato_patcher.cpp") `
    -o $outExe `
    -static -lz -s

if ($LASTEXITCODE -ne 0) {
    throw "g++ build failed with exit code $LASTEXITCODE"
}

$fi = Get-Item $outExe
$hash = (Get-FileHash $outExe -Algorithm SHA256).Hash
Write-Host "[BUILD] OK: $($fi.FullName) ($($fi.Length) B) sha256=$($hash.Substring(0,16))"