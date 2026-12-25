@echo off
rem Portal 2 on Android: finds Python, then runs tools\setup_android.py.
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\setup_android.ps1" %*
set code=%errorlevel%
echo.
if not defined P2_NO_PAUSE pause
exit /b %code%
