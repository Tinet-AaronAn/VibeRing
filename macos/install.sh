#!/bin/bash
set -euo pipefail

die() { printf '%s\n' "$*" >&2; exit 1; }
[[ $(uname -s) == Darwin && $EUID -ne 0 ]] || die '请在当前登录用户的 Mac 终端运行，不要使用 sudo。'
[[ $# == 0 ]] || die '用法：bash macos/install.sh'
CDPATH='' cd -- "$(dirname -- "$0")/.."
command -v uv >/dev/null || die '请先安装 uv。'
[[ ${UV_PROJECT_ENVIRONMENT:-$PWD/.venv} == "$PWD/.venv" ]] || die 'UV_PROJECT_ENVIRONMENT 指向其他环境，已取消。'
echo "请确认信任 $PWD。将用 uv sync --locked 在项目 .venv 中安装 USB 配网依赖（可能联网）。"
read -r -p '输入 YES 继续：' answer
[[ $answer == YES ]] || exit 0
uv sync --locked
echo '连接手表后双击 macos/WiFi.command，选择端口并点击「读取手表」。图形窗口需要带 Tcl/Tk 的 Python 3.11+。'
echo '也可在项目目录运行以下命令，将端口替换为手表实际端口：'
echo '.venv/bin/python3 -m bridge pair /dev/cu.usbmodem101'
echo '.venv/bin/python3 -m bridge status /dev/cu.usbmodem101'
echo '.venv/bin/python3 -m bridge wifi /dev/cu.usbmodem101 list'
