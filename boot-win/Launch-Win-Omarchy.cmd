@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"
if exist "%~dp0lo-win64.exe" (
  "%~dp0lo-win64.exe" --dir="%~dp0" --bus
)
start "" "%~dp0b8g-display-win32.exe"
endlocal
