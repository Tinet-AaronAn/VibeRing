#Requires -Version 7.0
[CmdletBinding(PositionalBinding=$false)]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if ($env:UV_PROJECT_ENVIRONMENT -and $env:UV_PROJECT_ENVIRONMENT -ne (Join-Path $root '.venv')) {
    throw 'UV_PROJECT_ENVIRONMENT 指向其他环境，已取消。'
}
$uv = (Get-Command uv.exe -CommandType Application -ErrorAction Stop).Source
Write-Host "请确认信任 $root 和 $uv。将用 uv sync --locked 在项目 .venv 中安装 USB 配网依赖（可能联网）。"
if ((Read-Host '输入 YES 继续') -cne 'YES') { return }
Push-Location -LiteralPath $root
try {
    & $uv sync --locked
    if ($LASTEXITCODE) { throw 'uv 同步失败。' }
} finally {
    Pop-Location
}
Write-Host '连接手表后双击 windows\WiFi.cmd，选择端口并点击「读取手表」。图形窗口需要带 Tcl/Tk 的 Python 3.11+。'
Write-Host '也可在项目目录运行以下命令，将 COM3 替换为设备管理器中的实际端口：'
Write-Host '.\.venv\Scripts\python.exe -m bridge pair COM3'
Write-Host '.\.venv\Scripts\python.exe -m bridge status COM3'
Write-Host '.\.venv\Scripts\python.exe -m bridge wifi COM3 list'
