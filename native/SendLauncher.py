"""Calibrate the independently authorized VibeRing Send app and opt in locally."""
import argparse
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile

from SpeechLauncher import launch_app


def survey_index():
    home = Path(os.environ.get("VIBERING_HOME", Path.home() / ".vibering"))
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(2)
        client.connect(str(home / "events.sock"))
        client.sendall(b'{"type":"survey-index","composer":true}\n')
        with client.makefile("rb") as stream:
            data = stream.readline(4096)
        if not data.endswith(b"\n"):
            raise ValueError("Bridge 未返回任务索引")
        return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["authorize", "check", "survey", "enable", "disable"])
    mode = parser.parse_args().mode
    app = Path(__file__).resolve().parent / ".build/VibeRing Send.app"
    flag = Path.home() / ".vibering/direct-send"
    if mode in ("enable", "disable") and Path(os.getenv("VIBERING_HOME", flag.parent)) != flag.parent:
        raise SystemExit("直发仅支持当前用户的默认 Bridge 目录")
    if mode == "disable":
        flag.unlink(missing_ok=True)
        print("重启 Bridge 后恢复普通语音模式")
        return 0
    try:
        action = "survey" if mode == "enable" else mode
        payload = survey_index() if action == "survey" else b""
        with tempfile.TemporaryDirectory(prefix="vibering-send-") as directory:
            result = launch_app(app, ["--" + action], directory, payload, timeout=16, limit=131072)
        if mode == "enable" and "error" not in result:
            if not result.get("matches") or result.get("incomplete", True):
                raise SystemExit("未验证原会话、空输入框和发送键，未启用直发")
            flag.touch(mode=0o600)
            print("校准通过，重启 Bridge 后启用直发")
            return 0
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        raise SystemExit(f"VibeRing Send 检查失败：{exc}") from None
    print(json.dumps(result, ensure_ascii=False))
    return int("error" in result)


if __name__ == "__main__":
    raise SystemExit(main())
