"""WSS clients cannot introduce commands, events or approvals via dictation."""
import asyncio
import contextlib
import errno
import fcntl
import hashlib
import hmac
import json
import logging
import secrets
import socket
import time
import uuid

from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed

from .desk import Desk
from .history import History
from .pairing import load, relay_config
from .relay import Uplink
from .voice import COPY_STATES, Voice, acknowledge


def encode(msg):
    return json.dumps(msg, ensure_ascii=False, separators=(",", ":"))


def decode(data):
    msg = json.loads(data)
    if not isinstance(msg, dict):
        raise ValueError("invalid frame")
    return msg


class Bridge:
    def __init__(self, config, *, demo=False, voice=None):
        if demo and voice:
            raise ValueError("演示模式不可启用语音")
        self.token = config["token"].encode("ascii")
        if len(self.token) != 64:
            raise ValueError("配对信息无效")
        self.desk = Desk(demo=demo)
        self.watch = None
        self.page = 1
        self.uplink = None
        self.link = None
        self.changed = asyncio.Event()
        self.native = None
        self.pending = {}
        self.speech = voice
        self.voice = None
        self.direct = False
        self.history = None

    def survey_index(self, *, composer=False):
        """One-shot, local-only comparison for AX diagnostics. Never issue a ticket."""
        salt = secrets.token_hex(16)
        entries = []
        self.desk.expire()
        for cid, task in self.desk.tasks.items():
            if self.desk.demo or task.page != self.page or (not composer and task.status != "active"):
                continue
            for kind, value in (("conversation", cid), ("generation", task.generation)):
                try:
                    identifier = uuid.UUID(value)
                except ValueError:
                    continue
                if not identifier.int or str(identifier) != value.lower():
                    continue
                digest = hashlib.sha256((salt + str(identifier)).encode("ascii")).hexdigest()
                entries.append(dict(kind=kind, slot=task.position, digest=digest))
        return dict(salt=salt, entries=entries)

    async def local(self, reader, writer):
        try:
            event = decode(await asyncio.wait_for(reader.readline(), 1))
            if event.get("type") == "event":
                followup = self.voice.event(event) if self.voice else None
                self.desk.event(event)
                if self.history:
                    self.history.changed()
                if self.voice:
                    self.voice.invalidate()
                self.changed.set()
                if followup:
                    writer.write((encode(dict(followup_message=followup)) + "\n").encode())
                    await writer.drain()
            elif event.get("type") == "voice-step" and self.voice:
                result = self.voice.step(event.get("nonce"), event.get("step"))
                writer.write((encode(result) + "\n").encode())
                await writer.drain()
            elif event.get("type") == "survey-index":
                index = self.survey_index(composer=event.get("composer") is True)
                writer.write((encode(index) + "\n").encode())
                await writer.drain()
            elif event == {"type": "test-alert"}:
                # Local-only diagnostic: use the same counter and delivery path
                # as a reply, without fabricating tasks or touching a conversation.
                online = self.watch is not None
                if online:
                    self.desk.notify()
                    self.changed.set()
                writer.write((encode(dict(online=online)) + "\n").encode())
                await writer.drain()
            elif event.get("type") == "status":
                # No card content, conversation IDs or credentials in diagnostics.
                snapshot = self.desk.snapshot()
                for task in snapshot["tasks"]:
                    task.pop("request", None)
                writer.write((encode(dict(snapshot, page=min(self.page, snapshot["pages"]),
                                          online=self.watch is not None,
                                          link=self.link, relay=self.uplink.state if self.uplink else "disabled",
                                          direct=self.direct, native=self.native is not None)) + "\n").encode())
                await writer.drain()
        except (OSError, ValueError, TypeError, TimeoutError):
            pass
        finally:
            writer.close()

    async def adapter(self, binary):
        """A disconnected or invalid native stream revokes all open requests."""
        process = await asyncio.create_subprocess_exec(
            str(binary), "watch", "--enable-actions",
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
        self.native = process
        try:
            async for line in process.stdout:
                update = decode(line)
                if update["type"] == "cards":
                    self.desk.cards(update["cards"])
                    self.changed.set()
                elif update["type"] == "ack":
                    result = self.pending.get(update["id"])
                    if result and not result.done():
                        result.set_result(update["message"])
        finally:
            self.native = None
            self.desk.cards([])
            self.changed.set()
            for result in self.pending.values():
                if not result.done():
                    result.set_result("结果未知")
            if process.returncode is None:
                with contextlib.suppress(ProcessLookupError):
                    process.terminate()
            await process.wait()
        raise RuntimeError("原生适配器已退出，审批不可用")

    async def decide(self, ticket, index):
        source = self.desk.choose(ticket, index)
        if not source:
            return "请求已失效"
        if self.desk.demo:
            return "模拟已响应"
        if not self.native:
            return "不可操作"
        result = asyncio.get_running_loop().create_future()
        self.pending[source] = result
        try:
            data = encode({"type": "choose", "id": source, "index": index})
            self.native.stdin.write((data + "\n").encode())
            return await asyncio.wait_for(result, 4)
        except (OSError, TimeoutError):
            return "结果未知"
        finally:
            self.pending.pop(source, None)

    async def publish(self, ws):
        last = None
        ping_at = time.monotonic() + 2
        while True:
            self.changed.clear()
            if self.voice:
                self.voice.invalidate()
            count = len(self.desk.tasks)
            snapshot = self.desk.snapshot(self.page, direct=self.direct)
            if self.history and count != len(self.desk.tasks):
                self.history.changed()
            snapshot["voice"] = self.voice is not None
            if self.voice:
                for task in snapshot["tasks"]:
                    if task["status"] not in COPY_STATES:
                        continue
                    if task.get("archived"):
                        task["voicePreview"] = True
                    elif self.voice.can_copy:
                        task["voiceCopy"] = True
            self.page = snapshot["page"]
            current = encode(snapshot)
            # The native helper withdraws a card before pressing it. Deliver the
            # acknowledgement first so the watch doesn't mistake this for a race.
            if current != last and not self.pending:
                await ws.send(current)
                if self.voice:
                    self.voice.visible = {t["ref"] for t in snapshot["tasks"]
                                          if t["status"] == "active" or t.get("voiceCopy")
                                          or t.get("voiceChat") or t.get("voicePreview")}
                last = current
            if time.monotonic() >= ping_at:
                await ws.send('{"type":"ping"}')
                ping_at = time.monotonic() + 2
            with contextlib.suppress(TimeoutError):
                await asyncio.wait_for(self.changed.wait(), max(0, ping_at - time.monotonic()))

    async def handle(self, ws, *, link="lan"):
        try:
            if ws.request.path != "/watch" or "Origin" in ws.request.headers:
                return await ws.close(1008)
            hello = decode(await asyncio.wait_for(ws.recv(), 4))
            token = hello.get("token")
            if (hello.get("type") != "hello" or not isinstance(token, str)
                    or not hmac.compare_digest(token.encode(), self.token)):
                return await ws.close(1008)
            if self.watch is not None:
                return await ws.close(1013)
            self.watch = ws
            self.link = link
            self.page = 1
            self.desk.reconnect()
            if self.speech:
                self.voice = Voice(self, ws, self.speech)
            logging.info("StopWatch 已连接")
            publisher = asyncio.create_task(self.publish(ws))
            try:
                while True:
                    raw = await asyncio.wait_for(ws.recv(), 7)
                    frame = raw if isinstance(raw, bytes) else decode(raw)
                    if isinstance(frame, bytes) or frame.get("type") in (
                            "voiceStart", "voiceEnd", "voiceConfirm", "voiceCopy", "voiceSend", "voiceCancel"):
                        if self.voice:
                            await self.voice.frame(frame)
                        else:
                            await acknowledge(ws, frame.get("id") if isinstance(frame, dict) else "",
                                              "语音未开启")
                        del frame, raw
                        continue
                    if frame.get("type") == "pong":
                        continue
                    if frame.get("type") == "page" and hello.get("pages") is True:
                        target = frame.get("page")
                        if type(target) is not int or target < 1:
                            return await ws.close(1008)
                        self.page = target
                        if self.voice:
                            self.voice.invalidate()
                        self.changed.set()
                        continue
                    ticket = frame.get("id")
                    if frame.get("type") != "choose" or not isinstance(ticket, str) or len(ticket) > 64:
                        return await ws.close(1008)
                    message = await self.decide(ticket, frame.get("index"))
                    await ws.send(encode(dict(type="ack", id=ticket, message=message)))
                    self.changed.set()
            finally:
                publisher.cancel()
                voice, self.voice = self.voice, None
                self.watch = None
                self.link = None
                logging.info("StopWatch 已断开")
                if voice:
                    await voice.close()
                with contextlib.suppress(asyncio.CancelledError, ConnectionClosed):
                    await publisher
        except (ConnectionClosed, TimeoutError, ValueError, TypeError):
            return


@contextlib.asynccontextmanager
async def listeners(bridge, config, tls):
    options = dict(ssl=tls, compression=None, max_size=1024, ping_interval=None,
                   close_timeout=2, ssl_handshake_timeout=5)
    async with contextlib.AsyncExitStack() as stack:
        # asyncio may discard EADDRNOTAVAIL when the only address is gone
        # after DHCP renewal. Bind explicitly so other errors still surface.
        try:
            lan = stack.enter_context(socket.create_server((config["host"], config["port"])))
        except OSError as exc:
            if not bridge.uplink or exc.errno != errno.EADDRNOTAVAIL:
                raise
            logging.warning("原局域网地址不可用，仅启用中继")
        else:
            await stack.enter_async_context(serve(bridge.handle, sock=lan, **options))
        if not bridge.uplink:
            yield
            return

        async def relayed(ws):
            await bridge.handle(ws, link="relay")

        # Neither the relay nor its messages can supply a local destination.
        local = await stack.enter_async_context(serve(relayed, "127.0.0.1", 0, **options))
        port = local.sockets[0].getsockname()[1]
        task = asyncio.create_task(bridge.uplink.run(port))
        try:
            yield
        finally:
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await task


async def run(directory, demo=False, native=None, *, relay=False, voice=None):
    if native and voice:
        raise ValueError("原生审批模式不可启用语音")
    config, tls = load(directory)
    bridge = Bridge(config, demo=demo, voice=voice)
    bridge.direct = bool(voice and (directory / "direct-send").is_file())
    if relay:
        bridge.uplink = Uplink(directory / "relay/mac", relay_config(directory))
    path = directory / "events.sock"
    with (directory / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if not demo:
            bridge.history = History(directory, bridge.token, bridge.desk)
            bridge.history.restore()
        if path.is_socket():
            path.unlink()
        local = await asyncio.start_unix_server(bridge.local, path, limit=4096)
        path.chmod(0o600)
        try:
            async with local, listeners(bridge, config, tls):
                mode = "演示" if demo else "原生试验" if native else "语音续问" if voice else "只读"
                logging.info("Bridge 已启动，模式：%s", mode)
                if native:
                    await bridge.adapter(native)
                else:
                    await asyncio.Future()
        finally:
            if bridge.history:
                bridge.history.flush()
            path.unlink(missing_ok=True)
