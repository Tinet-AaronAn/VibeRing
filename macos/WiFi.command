#!/bin/bash
cd -- "$(dirname -- "$0")/.." || exit 1
if [[ ! -x .venv/bin/python3 ]]; then
    /usr/bin/osascript -e 'display alert "VibeRing · 未找到项目环境" message "请先在项目目录运行 bash macos/install.sh，再双击 WiFi.command。"'
    exit 1
fi
if ! .venv/bin/python3 -Es -m bridge wifi-gui; then
    /usr/bin/osascript -e 'display alert "VibeRing · 无法打开 Wi-Fi 设置" message "请确认使用带 Tcl/Tk 的 Python 3.11 或更高版本，并检查项目环境。"'
    exit 1
fi
