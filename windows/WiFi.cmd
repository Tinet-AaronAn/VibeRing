@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
pushd "%~dp0.." || exit /b 1
if not exist ".venv\Scripts\python.exe" goto missing
".venv\Scripts\python.exe" -Es -m bridge wifi-gui
if errorlevel 1 goto failed
popd
exit /b 0

:missing
echo 未找到项目环境。请先在项目目录运行 uv sync --locked 或用 PowerShell 7 运行 .\windows\Install.ps1，再双击 WiFi.cmd。
goto finish

:failed
echo 无法打开 Wi-Fi 设置。请确认已安装带 Tcl/Tk 的 Python 3.11 或更高版本，并检查项目环境。

:finish
popd
pause
exit /b 1
