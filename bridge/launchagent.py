"""Manage the paired Mac's relay + voice Bridge in the logged-in GUI session."""
import argparse
import fcntl
import os
from pathlib import Path
import plistlib
import subprocess
import sys

from . import hook, pairing, voice
from .__main__ import SPEECH, atomic_write

LABEL = "local.vibering.bridge"
ROOT = Path(__file__).resolve().parents[1]
PLIST = Path.home() / "Library/LaunchAgents" / f"{LABEL}.plist"
DOMAIN = f"gui/{os.getuid()}"
SERVICE = f"{DOMAIN}/{LABEL}"


def configuration(root, home):
    # Keep the venv path: resolving the python symlink bypasses its packages.
    bin_dir = root / ".venv/bin"
    return {
        "Label": LABEL,
        "WorkingDirectory": str(root),
        "ProgramArguments": [str(bin_dir / "python3"), "-Es", "-m", "bridge",
                             "serve", "--relay", "--voice"],
        "EnvironmentVariables": {
            "PATH": f"{bin_dir}:/usr/bin:/bin:/usr/sbin:/sbin",
            "VIBERING_HOME": str(home),
        },
        "LimitLoadToSessionType": "Aqua",
        "RunAtLoad": True,
        "KeepAlive": True,
        "ThrottleInterval": 15,
        "Umask": 0o077,
    }


def launchctl(*args, check=True):
    return subprocess.run(["/bin/launchctl", *args], check=check, timeout=15,
                          capture_output=True, text=True)


def preflight():
    for executable in (ROOT / ".venv/bin/python3", SPEECH, SPEECH.with_name("vibering-voice-copy")):
        if not os.access(executable, os.X_OK):
            raise ValueError(f"缺少可执行文件：{executable}")
    pairing.load(hook.HOME)
    pairing.relay_config(hook.HOME)
    voice.check(SPEECH)


def manage(action):
    config = configuration(ROOT, hook.HOME.absolute())
    if PLIST.is_symlink() or (PLIST.exists() and plistlib.loads(PLIST.read_bytes()) != config):
        raise ValueError(f"同名文件与当前项目配置不同，未修改：{PLIST}")
    report = launchctl("print", SERVICE, check=False)
    if report.returncode not in (0, 113):  # 113: service not found
        report.check_returncode()
    loaded = report.returncode == 0
    if loaded and (not PLIST.exists() or f"path = {PLIST}" not in report.stdout):
        raise ValueError("同名服务不是由当前配置加载，未修改")
    if action == "status":
        if not loaded:
            raise ValueError("后台服务未加载")
        for line in report.stdout.splitlines():
            if line.startswith(("\tstate = ", "\tpid = ", "\truns = ", "\tlast exit code = ")):
                print(line.strip())
    elif action == "uninstall":
        if loaded:
            launchctl("bootout", SERVICE)
        PLIST.unlink(missing_ok=True)
        print("已移除登录项，保留配对、偏好及 Hooks")
    elif action == "restart":
        if not loaded:
            raise ValueError("请先运行 make service-install")
        preflight()
        # asyncio.run handles SIGINT and releases the socket and lock on exit.
        launchctl("kill", "SIGINT", SERVICE)
        print("已请求重启，launchd 将自动重新拉起 Bridge")
    elif not loaded:
        preflight()
        with (hook.HOME / "lock").open("a") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise ValueError("已有 Bridge 在运行，请先停止前台实例") from None
        PLIST.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        created = not PLIST.exists()
        if created:
            atomic_write(PLIST, plistlib.dumps(config), 0o600)
        try:
            launchctl("bootstrap", DOMAIN, str(PLIST))
        except (OSError, subprocess.CalledProcessError):
            if created:
                PLIST.unlink()
            raise
        print(f"已加载 {SERVICE}，用 make service-status 检查")
    else:
        print("服务已加载，未重启")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["install", "status", "restart", "uninstall"])
    args = parser.parse_args()
    if sys.platform != "darwin" or os.getuid() == 0:
        sys.exit("请在 Mac 上以当前登录用户运行，不要使用 sudo")
    try:
        manage(args.action)
    except subprocess.CalledProcessError as exc:
        sys.exit(exc.stderr.strip() or str(exc))
    except (OSError, ValueError, plistlib.InvalidFileException, subprocess.TimeoutExpired) as exc:
        sys.exit(f"VibeRing: {exc}")
