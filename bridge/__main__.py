"""VibeRing USB Wi-Fi utility."""
import argparse
import sys

from . import local, pairing


def main():
    parser = argparse.ArgumentParser(prog="python -m bridge", description="VibeRing · USB 工具")
    commands = parser.add_subparsers(dest="command", required=True)
    for name, help_text in (
        ("pair", "首次通过 USB 写入管理密钥，Wi-Fi 在手表上配置"),
        ("status", "查看手表连接、云端绑定和 OTA 更新状态"),
        ("diagnostics", "读取本次开机以来最近的录音和网络事件"),
        ("unpair", "清除手表本地 USB 配对和 Wi-Fi，须先解除云端绑定"),
        ("wifi", "通过 USB 管理手表上的 Wi-Fi"),
    ):
        cmd = commands.add_parser(name, help=help_text)
        cmd.add_argument("port", metavar="PORT", help="USB 串口，如 COM3 或 /dev/cu.usbmodem101")
        if name == "wifi":
            cmd.add_argument("action", choices=("list", "remove", "prefer"))
            cmd.add_argument("index", nargs="?", type=int, help="已保存网络的序号，从 1 开始")
    photo = commands.add_parser("photo", help="设置、查看或清除息屏唤醒照片")
    photo.add_argument("port", metavar="PORT", help="USB 串口，如 COM3 或 /dev/cu.usbmodem101")
    photo.add_argument("action", choices=("info", "set", "clear"))
    photo.add_argument("file", nargs="?", help="set 时的 JPEG、PNG 或 WebP 照片")
    commands.add_parser("wifi-gui", help="打开 USB Wi-Fi 配网窗口")
    args = parser.parse_args()
    if args.command == "wifi-gui":
        from . import wifi_gui
        wifi_gui.run(local.HOME)
    elif args.command == "wifi":
        indexed = args.action in ("remove", "prefer")
        if indexed != (args.index is not None) or (indexed and args.index < 1):
            parser.error("remove 和 prefer 需要正整数序号；list 不接受额外参数")
        pairing.wifi(local.HOME, args.port, args.action, args.index)
    elif args.command == "photo":
        if (args.action == "set") != (args.file is not None):
            parser.error("photo set 需要照片路径；info 和 clear 不接受额外参数")
        pairing.photo(local.HOME, args.port, args.action, args.file)
    else:
        pairing.usb(local.HOME, args.port, args.command)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
    except (ValueError, OSError) as error:
        sys.exit(f"VibeRing: {error}")
