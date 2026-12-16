"""Ephemeral watch dictation. A clipboard draft never enters the follow-up queue."""
import asyncio
import contextlib
from dataclasses import dataclass, field
import json
from pathlib import Path
import re
import secrets
import subprocess
import tempfile
import uuid

from websockets.exceptions import ConnectionClosed
from websockets.protocol import State

RECOGNITION_TIMEOUT = 20
COPY_STATES = {"done", "error", "idle"}
DIRECT_MESSAGES = {
    "permission": "请授权发送应用", "editor": "请打开原会话", "target": "未定位原会话",
    "busy": "输入框已有内容", "changed": "会话已切换", "write": "输入框不可写",
    "draft": "草稿未发送", "button": "发送键不可用", "pressed": "已点发送",
}


def send_app(app, nonce):
    # The launch pipe carries no prompt, only an expiring one-shot challenge.
    from native.SpeechLauncher import launch_app
    with tempfile.TemporaryDirectory(prefix="vibering-send-") as directory:
        return launch_app(app, ["--deliver"], directory, (nonce + "\n").encode(), timeout=10)


def identifier(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{16}", value) is not None


def response(data):
    if len(data.splitlines()) != 1:
        raise ValueError("语音工具响应无效")
    result = json.loads(data)
    if not isinstance(result, dict) or len(result) != 1:
        raise ValueError("语音工具响应无效")
    return result


def check(binary):
    probe = subprocess.run([binary, "--check"], input=b"", stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, timeout=5)
    result = response(probe.stdout)
    if probe.returncode or result.get("ready") is not True:
        error = result.get("error")
        raise ValueError(error if isinstance(error, str) and error.isprintable() else "本机语音不可用")


async def transcribe(binary, pcm):
    proc = await asyncio.create_subprocess_exec(
        str(binary), stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.DEVNULL)
    try:
        async with asyncio.timeout(RECOGNITION_TIMEOUT):
            output, _ = await proc.communicate(pcm)
    finally:
        if proc.returncode is None:
            with contextlib.suppress(ProcessLookupError):
                proc.kill()
            await proc.wait()
    if proc.returncode:
        raise ValueError("识别失败")
    text = response(output).get("text")
    if not isinstance(text, str) or not text.strip() or not text.isprintable():
        raise ValueError("识别失败")
    return text


@dataclass(repr=False)
class Recording:
    id: str
    ref: str
    cid: str
    generation: str
    size: int
    copy_only: bool
    direct: bool = False
    preview_only: bool = False
    nonce: str | None = None
    stage: str = "target"
    pcm: bytearray = field(default_factory=bytearray)
    job: asyncio.Task | None = None
    text: str | None = None
    confirmed: bool = False
    deadline: float = 0
    timer: asyncio.TimerHandle | None = None


async def acknowledge(ws, id, message):
    with contextlib.suppress(ConnectionClosed):
        await ws.send(json.dumps(dict(type="voiceAck", id=id if identifier(id) else "",
                                      message=message), ensure_ascii=False))


class Voice:
    """One upload at a time per authenticated socket; at most one follow-up per turn."""

    def __init__(self, bridge, ws, binary):
        self.bridge, self.ws, self.binary = bridge, ws, binary
        self.clipboard = Path(binary).with_name("vibering-voice-copy")
        self.can_copy = not bridge.direct and self.clipboard.is_file()
        self.visible = set()
        self.items: dict[str, Recording] = {}
        self.jobs = set()

    def spawn(self, coroutine):
        job = asyncio.create_task(coroutine)
        self.jobs.add(job)
        job.add_done_callback(self.jobs.discard)
        return job

    def arm(self, item, seconds):
        if item.timer:
            item.timer.cancel()
        item.deadline = self.bridge.desk.clock() + seconds
        item.timer = asyncio.get_running_loop().call_later(seconds, self.drop, item, "语音已过期")

    def drop(self, item, reason=None):
        del self.items[item.id]
        item.timer.cancel()
        if item.job and item.job is not asyncio.current_task():
            item.job.cancel()
        if reason:
            self.spawn(acknowledge(self.ws, item.id, reason))

    async def close(self):
        for item in list(self.items.values()):
            self.drop(item)
        for job in self.jobs:
            job.cancel()
        await asyncio.gather(*self.jobs, return_exceptions=True)

    def valid(self, item):
        desk = self.bridge.desk
        task = desk.tasks.get(item.cid)
        if not task or task.card or task.archived != item.preview_only:
            return False
        if (item.preview_only or item.copy_only) and task.status not in COPY_STATES:
            return False
        if item.direct and task.status not in COPY_STATES | {"active"}:
            return False
        if not (item.direct or item.copy_only or item.preview_only) and task.status != "active":
            return False
        return (self.ws.state == State.OPEN and self.bridge.watch is self.ws
                and desk.clock() < item.deadline
                and task.ref == item.ref and task.generation == item.generation
                and (item.confirmed or (task.page == self.bridge.page and item.ref in self.visible)))

    def invalidate(self):
        for item in list(self.items.values()):
            if item.stage != "spent" and not self.valid(item):
                self.drop(item, "语音已失效")

    def event(self, event):
        """Consume before Desk changes the task and before any socket I/O."""
        for item in list(self.items.values()):
            if item.direct or item.copy_only or item.preview_only or event.get("conversation_id") != item.cid:
                continue
            kind, gen = event.get("event"), event.get("generation_id")
            if gen and gen != item.generation:
                continue  # Late callbacks for another generation can't affect this one.
            if kind in ("stop", "sessionEnd", "postToolUseFailure") or event.get("result") == "error":
                if (kind == "stop" and gen == item.generation and event.get("result") == "completed"
                        and event.get("voiceHook") is True and item.confirmed and self.valid(item)):
                    self.drop(item)
                    return item.text
                self.drop(item, "语音已失效")

    async def recognize(self, item):
        pcm, item.pcm = item.pcm, bytearray()
        try:
            text = await transcribe(self.binary, pcm)
        except (ValueError, OSError, TimeoutError):
            text = None
        del pcm
        if not self.valid(item):
            self.drop(item, "语音已失效")
        elif not text:
            self.drop(item, "识别失败")
        elif len(text) > 48 or len(text.encode()) > 160:
            self.drop(item, "语音文字过长")
        else:
            self.arm(item, 60)
            try:
                await self.ws.send(json.dumps(dict(type="voiceDraft", id=item.id, text=text),
                                              ensure_ascii=False))
            except ConnectionClosed:
                return
            if item.preview_only:
                # No address exists for this legacy row. Keep only the watch
                # preview: no server-side text, follow-up, copy or send action.
                if self.items.get(item.id) is item:
                    self.drop(item)
                return
            item.job = None
            item.text = text

    def step(self, nonce, step):
        """Only the local helper holding this launch's nonce may fetch or submit a draft."""
        if not isinstance(nonce, str) or not re.fullmatch("[0-9a-f]{64}", nonce):
            return {}
        for item in self.items.values():
            if (not item.direct or not item.confirmed or not item.nonce or
                    not secrets.compare_digest(item.nonce, nonce) or item.stage != step or
                    not self.valid(item)):
                continue
            if step == "target":
                item.stage = "fill"
                return {"target": item.cid}
            if step == "fill":
                item.stage = "press"
                return {"text": item.text}
            if step == "press":
                item.nonce = None
                item.stage = "spent"
                return {"permit": "press"}
        return {}

    async def deliver(self, item):
        message = "请核对电脑"
        try:
            app = Path(self.binary).with_name("VibeRing Send.app")
            result = await asyncio.to_thread(send_app, app, item.nonce)
            code = result.get("result") if isinstance(result, dict) else None
            if isinstance(code, str) and (code != "pressed" or item.stage == "spent"):
                message = DIRECT_MESSAGES.get(code, message)
        except (OSError, ValueError, subprocess.SubprocessError):
            pass
        self.drop(item, message)

    def start(self, id, ref, size, copy_only, direct, preview_only=False):
        if type(size) is not int or not 8000 <= size <= 480000 or size % 2:
            return "录音长度无效"
        if not identifier(ref) or ref not in self.visible:
            return "任务已失效"
        matches = [(cid, t) for cid, t in self.bridge.desk.tasks.items() if t.ref == ref]
        if len(matches) != 1:
            return "任务已失效"
        cid, task = matches[0]
        if preview_only is not task.archived:
            return "仅历史记录"
        if direct is not (self.bridge.direct and not preview_only):
            return "发送方式已变更"
        if direct:
            try:
                if str(uuid.UUID(cid)) != cid.lower() or not uuid.UUID(cid).int:
                    return "会话编号无效"
            except ValueError:
                return "会话编号无效"
        if copy_only is not (self.can_copy and not preview_only and task.status in COPY_STATES):
            return "任务状态已变化"
        if any(r.cid == cid for r in self.items.values()):
            return "本轮已有语音"
        item = Recording(id, ref, cid, task.generation, size, copy_only, direct, preview_only)
        self.items[id] = item
        self.arm(item, 30)
        if not self.valid(item):
            self.drop(item)
            return "任务已失效"

    async def frame(self, frame):
        current = next((r for r in self.items.values() if not r.confirmed), None)
        if isinstance(frame, bytes):
            if (current and not current.job and current.text is None and self.valid(current)
                    and 0 < len(frame) <= 1024 and len(current.pcm) + len(frame) <= current.size):
                current.pcm.extend(frame)
                return
            if current:
                self.drop(current)
            return await acknowledge(self.ws, current.id if current else "", "录音数据无效")

        kind, id, ref = frame["type"], frame.get("id"), frame.get("ref")
        if not identifier(id):
            if current:
                self.drop(current)
            return await acknowledge(self.ws, "", "语音编号无效")
        if kind in ("voiceStart", "voiceCopy", "voiceSend"):
            # The desk owns retention; drafts still have their own short deadline.
            self.bridge.desk.expire()
        item = self.items.get(id)
        if item and item.direct and item.confirmed:
            return  # Never replace or repeat a confirmed button press.
        if kind == "voiceCancel":
            if item:
                self.drop(item)
            return await acknowledge(self.ws, id, "已取消" if item else "语音已失效")
        if kind == "voiceStart":
            if current or item:
                # Binary chunks have no ID. Never splice overlapping recordings.
                self.drop(current or item)
                return await acknowledge(self.ws, id, "重复录音")
            error = self.start(id, ref, frame.get("bytes"), frame.get("copyOnly", False),
                               frame.get("direct", False), frame.get("previewOnly", False))
            if error:
                await acknowledge(self.ws, id, error)
            return
        if item and not item.confirmed and self.valid(item):
            if (kind == "voiceEnd" and not item.job and item.text is None
                    and frame.get("ref", item.ref) == item.ref and len(item.pcm) == item.size):
                item.job = self.spawn(self.recognize(item))
                return
            expected = "voiceSend" if item.direct else "voiceCopy" if item.copy_only else "voiceConfirm"
            if (kind == expected
                    and ref == item.ref and item.text is not None
                    and set(frame) == {"type", "id", "ref"}):
                if item.direct:
                    if any(r.direct and r.confirmed for r in self.items.values()):
                        return self.drop(item, "正在发送")
                    item.confirmed = True
                    item.nonce = secrets.token_hex(32)
                    self.arm(item, 12)
                    item.job = self.spawn(self.deliver(item))
                    return
                if item.copy_only:
                    # Consume once. Copy only the reviewed, server-held text.
                    self.drop(item)
                    try:
                        await asyncio.to_thread(subprocess.run, [self.clipboard, "--copy"],
                                                input=item.text.encode(), timeout=3, check=True,
                                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    except (OSError, subprocess.SubprocessError):
                        return await acknowledge(self.ws, id, "复制失败")
                    return await acknowledge(self.ws, id, "已复制到 Mac")
                item.confirmed = True
                self.arm(item, 120)
                return await acknowledge(self.ws, id, "已排队")
        if item or current:
            self.drop(item or current)
        await acknowledge(self.ws, id, "语音已失效")
