@echo off
setlocal
set "SCRIPT=%~dp0uninstall-easy.ps1"
if not exist "%SCRIPT%" (
    echo [ERROR] uninstall-easy.ps1 not found in package folder.
    pause
    exit /b 1
)
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if exist "%PS%" (
    "%PS%" -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%"
    exit /b %errorlevel%
)
where pwsh.exe >nul 2>nul
if %errorlevel%==0 (
    pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%"
    exit /b %errorlevel%
)
echo [ERROR] PowerShell was not found on this system.
pause
exit /b 1
