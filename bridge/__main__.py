import argparse
import asyncio
import json
import logging
import os
from pathlib import Path
import shlex
import socket
import subprocess
import sys
import tempfile

from . import hook, pairing, server, voice
from .relay import MAC_PORT, WATCH_PORT


NATIVE = Path(__file__).resolve().parents[1] / "native/.build/vibering-ax"
SPEECH = NATIVE.with_name("vibering-speech")


def atomic_write(path, content, mode):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        temp.write(content)
        os.fchmod(temp.fileno(), mode)
    os.replace(temp.name, path)


def hooks(directory, target, remove=False):
    """Install a fixed copy so other workspaces never run code from this checkout."""
    script = directory / "hook.py"
    command = shlex.join([sys.executable, "-I", str(script)])
    if target.is_symlink():
        raise ValueError("Hooks 文件是符号链接，请手动合并")
    original = target.read_bytes() if target.exists() else None
    data = json.loads(original) if original is not None else {"version": 1, "hooks": {}}
    if data.get("version") != 1 or not isinstance(data.get("hooks"), dict):
        raise ValueError("不支持此 Hooks 文件格式，未修改")
    for event in hook.EVENTS:
        entries = data["hooks"].get(event, [])
        if not isinstance(entries, list) or not all(isinstance(e, dict) for e in entries):
            raise ValueError("未知 Hook 配置，未修改")
        entries = [e for e in entries if e.get("command") != command]
        if not remove:
            entries.append({"command": command, "timeout": 2})
        if entries:
            data["hooks"][event] = entries
        else:
            data["hooks"].pop(event, None)
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    if not remove:
        atomic_write(script, Path(hook.__file__).read_bytes(), 0o700)
    if original is not None:
        with tempfile.NamedTemporaryFile(dir=directory, prefix="hooks-backup-", delete=False) as backup:
            backup.write(original)
    elif remove:
        return
    target.parent.mkdir(mode=0o700, exist_ok=True)
    atomic_write(target, (json.dumps(data, ensure_ascii=False, indent=2) + "\n").encode(), 0o600)


def main():
    parser = argparse.ArgumentParser(prog="uv run python -m bridge")
    commands = parser.add_subparsers(dest="command", required=True)
    init = commands.add_parser("init", help="生成本机专用证书与配对凭据")
    init.add_argument("host", help="Mac 局域网 IPv4 地址")
    init.add_argument("--port", type=int, default=8765)
    relay = commands.add_parser("relay-init", help="离线生成中继两端的独立证书")
    relay.add_argument("host", help="已获准使用的中继域名或 IPv4")
    relay.add_argument("--watch-port", type=int, default=WATCH_PORT)
    relay.add_argument("--mac-port", type=int, default=MAC_PORT)
    for action in ("status", "pair", "unpair", "seed-home"):
        cmd = commands.add_parser(action)
        cmd.add_argument("serial", help="/dev/cu.usbmodem…")
        if action == "pair":
            cmd.add_argument("--relay", action="store_true", help="同时配置中继地址")
    commands.add_parser("inspect", help="检查运行中的桥接服务和任务状态")
    commands.add_parser("test-alert", help="通过在线链路测试亮屏和震动，不创建任务")
    commands.add_parser("survey-map", help="在本机比对前台控件与 Hook 会话，不点击")
    commands.add_parser("survey-ask", help="采集测试题的脱敏结构到 native/.build/ask-survey.json")
    commands.add_parser("install-hooks", help="合并安装用户级 Hooks（默认只读）")
    commands.add_parser("remove-hooks", help="移除本工具注册的 Hooks")
    run = commands.add_parser("serve", help="启动加密 WebSocket，默认只读", allow_abbrev=False)
    run.add_argument("--relay", action="store_true", help="连接已配置的自托管中继")
    mode = run.add_mutually_exclusive_group()
    mode.add_argument("--demo", action="store_true")
    mode.add_argument("--experimental-native", action="store_true")
    mode.add_argument("--voice", action="store_true", help="启用手表语音，确认后在本轮成功结束时续问")
    args = parser.parse_args()
    home = hook.HOME
    if args.command == "init":
        pairing.initialize(home, args.host, args.port)
        print(f"配对材料保存在 {home}，勿分享。")
    elif args.command == "relay-init":
        pairing.initialize_relay(home, args.host, args.watch_port, args.mac_port)
        print(f"中继配置已生成。仅将 {home}/relay/server 安全交付中继主机。")
    elif args.command in ("pair", "unpair", "status", "seed-home"):
        pairing.usb(home, args.serial, args.command, relay=getattr(args, "relay", False))
    elif args.command in ("inspect", "test-alert", "survey-map", "survey-ask"):
        mapping = args.command.startswith("survey-")
        kind = "survey-index" if mapping else "status" if args.command == "inspect" else "test-alert"
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(2)
            sock.connect(str(home / "events.sock"))
            sock.sendall((json.dumps({"type": kind}) + "\n").encode())
            response = sock.makefile("rb").readline(4096 if mapping else 1024 * 1024)
        if not response:
            raise ValueError("当前 Bridge 不支持此检查，请更新并重启")
        if args.command == "test-alert":
            if json.loads(response).get("online") is not True:
                raise ValueError("手表未连接，未发送测试提醒")
            print("已请求一次测试提醒，请核对手表状态")
        elif args.command == "survey-ask":
            data = subprocess.check_output([NATIVE, "survey-ask"], input=response, timeout=60)
            report = json.loads(data)
            result = report["result"]
            if result == "not_trusted":
                raise ValueError("请从已授权的独立终端运行，未采样")
            if result == "not_frontmost":
                raise ValueError("采样时未找到唯一的前台编辑器，请保持问题卡可见")
            atomic_write(NATIVE.parent / "ask-survey.json", data, 0o600)
            print(f"\a只读采样结束：{result}。脱敏结构已保存，无需粘贴 JSON，现在可以回答。")
        elif mapping:
            subprocess.run([NATIVE, "survey-map"], input=response, check=True, timeout=60)
        else:
            print(response.decode().strip())
    elif args.command.endswith("-hooks"):
        hooks(home, Path.home() / ".cursor/hooks.json", args.command == "remove-hooks")
        print(f"用户级 Hooks 已更新。已有配置的备份保存在 {home}。")
    elif args.command == "serve":
        native = None
        if args.voice:
            voice.check(SPEECH)
        if args.experimental_native:
            result = json.loads(subprocess.check_output([NATIVE, "probe"]))
            if not result["ax_trusted"] or not any(a["signature_verified"] for a in result["apps"]):
                raise ValueError("原生适配未获授权或应用无法验证；请先使用只读模式")
            native = NATIVE
        logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
        asyncio.run(server.run(home, args.demo, native, relay=args.relay,
                               voice=SPEECH if args.voice else None))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"VibeRing: {error}")
