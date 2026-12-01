@echo off
setlocal
cd /d "%~dp0"
if exist "%~dp0installer\backup_saves.ps1" (
    "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\backup_saves.ps1" %*
) else if exist "%~dp0backup_saves.ps1" (
    "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0backup_saves.ps1" %*
) else (
    echo [ERROR] Missing backup_saves.ps1. Please extract ALL files from the ZIP archive before running!
    echo.
    pause
    exit /b 1
)
set "EXIT_CODE=%ERRORLEVEL%"
echo.
pause
exit /b %EXIT_CODE%
