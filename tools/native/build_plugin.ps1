param(
    # The workspace deployer builds a private snapshot of this exact commit.
    [ValidatePattern('^(local|[0-9a-f]{40})$')]
    [string]$SourceRevision = 'local'
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Resolve-Path (Join-Path $here "..\..")
$outDll = Join-Path $repo "dist\msacm32.dll"

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outDll) | Out-Null

$srcs = @(
    (Join-Path $here "dllmain.cpp"),
    (Join-Path $here "config.cpp"),
    (Join-Path $here "yamato_progression.cpp"),
    (Join-Path $here "yamato_combat.cpp"),
    (Join-Path $here "yamato_style.cpp"),
    (Join-Path $here "yamato_style_ui.cpp"),
    (Join-Path $here "yamato_hud_dmc5.cpp"),
    (Join-Path $here "yamato_upgrade_ui.cpp"),
    (Join-Path $here "yamato_renderer.cpp"),
    (Join-Path $here "yamato_jce_vfx.cpp"),
    (Join-Path $here "yamato_portal_engine.cpp"),
    (Join-Path $here "yamato_portal_vfx.cpp"),
    (Join-Path $here "yamato_portal.cpp"),
    (Join-Path $here "yamato_shrine.cpp"),
    (Join-Path $here "yamato_scabbard.cpp"),
    (Join-Path $here "yamato_vfs_coexist.cpp"),
    (Join-Path $here "msacm32.def")
)

Write-Host "[BUILD] Compiling dist\msacm32.dll (x64 static MinGW-w64)..." -ForegroundColor Cyan
& g++ -shared -O2 -std=c++17 `
    -D_WIN32_WINNT=0x0601 -DWIN32_LEAN_AND_MEAN -DNOMINMAX `
    "-DYAMATO_BUILD_REV=$SourceRevision" `
    -fpermissive -Wno-attributes `
    -static `
    @srcs `
    -lz -lwinmm -lole32 -luser32 -lgdi32 `
    -s -o $outDll

if ($LASTEXITCODE -ne 0 -or -not (Test-Path $outDll)) {
    throw "Failed to compile msacm32.dll (exit=$LASTEXITCODE)"
}

$sz = (Get-Item $outDll).Length
Write-Host "[OK] Built $outDll ($sz bytes)" -ForegroundColor Green
