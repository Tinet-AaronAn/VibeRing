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
        ("flash-diagnostics", "读取微雪 32 MiB 布局的跨重启故障记录"),
        ("unpair", "清除本地 USB 配对和 Wi-Fi，v2.5.0 起也清除照片和自定义时钟；须先解除云端绑定"),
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
    photo.add_argument("files", nargs="*", metavar="FILE",
                       help="set 时的 JPEG、PNG 或 WebP；支持多照片的微雪可按顺序上传 1–4 张")
    dial = commands.add_parser("wake-dial", help="微雪 32 MiB：在唤醒照片上显示自定义时钟")
    dial.add_argument("port", metavar="PORT")
    dial.add_argument("action", choices=("set", "clear"))
    dial.add_argument("files", nargs="*", metavar="FILE", help="set 时依次指定字体和 PNG 图标")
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
    elif args.command == "wake-dial":
        from . import wake_dial
        if len(args.files) != (2 if args.action == "set" else 0):
            parser.error("wake-dial set 需要字体和 PNG 图标；clear 不接受额外参数")
        wake_dial.manage(args.port, args.files)
    elif args.command == "photo":
        from . import photo as photos
        if (args.action == "set") != bool(args.files) or len(args.files) > photos.USB_LIMIT:
            parser.error("photo set 需要 1–4 个照片路径；info 和 clear 不接受额外参数")
        photos.manage(local.HOME, args.port, args.action, args.files)
    else:
        pairing.usb(local.HOME, args.port, args.command)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
    except (ValueError, OSError) as error:
        sys.exit(f"VibeRing: {error}")
