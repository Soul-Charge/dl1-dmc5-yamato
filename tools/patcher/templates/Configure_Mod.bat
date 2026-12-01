@echo off
setlocal
cd /d "%~dp0"
if not exist "%~dp0installer\configure_mod.ps1" (
    echo [ERROR] Missing installer\configure_mod.ps1. Please extract ALL files from the ZIP archive before running!
    echo.
    pause
    exit /b 1
)
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\configure_mod.ps1" %*
set "EXIT_CODE=%ERRORLEVEL%"
echo.
pause
exit /b %EXIT_CODE%
