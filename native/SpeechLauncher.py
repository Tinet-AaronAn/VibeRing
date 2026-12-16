#!/usr/bin/env python3
"""Keep the Bridge's PCM/JSON pipes, but let Launch Services own speech access."""
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time


def fail(reason):
    print(json.dumps({"error": reason}, ensure_ascii=False))
    raise SystemExit(1)


def pipe(directory, name):
    # Launch Services resolves paths in a different process. Pass private
    # FIFOs, not /dev/stdin or regular files containing audio or transcripts.
    path = Path(directory) / name
    os.mkfifo(path, 0o600)
    return os.fdopen(os.open(path, os.O_RDWR | os.O_NONBLOCK), "r+b", buffering=0)


def launch(args, directory, pcm):
    app = Path(__file__).resolve().with_name("VibeRingSpeech.app")
    authorize = args == ["--authorize"]
    return launch_app(app, args, directory, pcm, timeout=95 if authorize else 22 if pcm else 4)


def launch_app(app, args, directory, payload, *, timeout, limit=4096):
    """Use Launch Services so the app, not the caller, owns its TCC grant."""
    command = ["/usr/bin/open", "-n", "--stdout", str(Path(directory) / "result")]
    if args != ["--authorize"]:
        command.append("-g")
    if payload:
        command.extend(["--stdin", str(Path(directory) / "input")])
    command.extend([str(app), "--args", *args])
    with pipe(directory, "result") as output, pipe(directory, "input") as source:
        # Wait for launch before closing our FIFO descriptors, even when the
        # entire recording fits in one write. The JSON line signals completion.
        subprocess.run(command, stdin=subprocess.DEVNULL, timeout=4, check=True)
        deadline = time.monotonic() + timeout
        data = bytearray()
        while len(data) < limit:
            if not payload:
                source.close()
            readable, writable, _ = select.select([output], [source] if payload else [], [],
                                                   max(0, deadline - time.monotonic()))
            if readable:
                data.extend(output.read(min(4096, limit - len(data))) or b"")
                if b"\n" in data:
                    return json.loads(data)
            elif writable:
                payload = payload[source.write(payload) or 0:]
            else:
                raise TimeoutError
        raise ValueError("oversize response")


def main(args):
    if args not in ([], ["--authorize"], ["--check"]):
        fail("参数无效")
    if args == ["--authorize"] and not sys.stdin.isatty():
        fail("请在交互式终端中授权")
    pcm = memoryview(sys.stdin.buffer.read(480001) if not args else b"")
    if not args and not pcm:
        fail("音频为空")
    if len(pcm) > 480000:
        fail("音频超过15秒")
    try:
        with tempfile.TemporaryDirectory(prefix="vibering-speech-") as directory:
            result = launch(args, directory, pcm)
    except (OSError, ValueError, subprocess.SubprocessError):
        fail("VibeRing Speech 未返回结果，请检查应用启动状态")
    if not isinstance(result, dict):
        fail("VibeRing Speech 启动失败")
    print(json.dumps(result, ensure_ascii=False))
    return int("error" in result)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
