"""Loopback only: synthetic Hook envelopes, watch frames and a temporary fake recognizer."""
import asyncio
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
import uuid
from unittest.mock import patch

from websockets.asyncio.client import connect
from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed

from bridge import __main__ as cli
from bridge.server import Bridge


TOKEN = "a" * 64
ID = "abcdef0123456789"
TEXT = "请解释上一轮的结果"


def helper(directory):
    binary = Path(directory) / "fake-speech"
    binary.write_text(f"""#!{sys.executable}
import json, sys, time
if sys.argv[1:] == ["--check"]:
    print(json.dumps(dict(ready=True)))
    sys.exit()
assert len(sys.argv) == 1
pcm = sys.stdin.buffer.read()
assert pcm == pcm[:1] * 8000
mode = pcm[0]
if mode == 1:
    time.sleep(30)
if mode == 2:
    print(json.dumps(dict(error="本机识别失败")))
elif mode == 3:
    print("malformed")
else:
    text = {{4: "   ", 5: "a\\nb", 6: "字"*49, 7: "😀"*41, 8: "字"*48}}.get(mode, {TEXT!r})
    print(json.dumps(dict(text=text)))
""")
    binary.chmod(0o700)
    clipboard = binary.with_name("vibering-voice-copy")
    clipboard.write_text(f"""#!{sys.executable}
import sys
assert sys.argv[1:] == ["--copy"]
assert sys.stdin.buffer.read() == {TEXT.encode()!r}
""")
    clipboard.chmod(0o700)
    return binary


class ModeTests(unittest.TestCase):
    def test_explicit_opt_in_only(self):
        with (tempfile.TemporaryDirectory() as tmp, patch.object(cli, "SPEECH", helper(tmp)),
              patch.object(cli.server, "run") as run, patch.object(cli.logging, "basicConfig")):
            def serve(*args):
                with patch.object(sys, "argv", ["bridge", "serve", *args]):
                    cli.main()

            serve("--voice")
            self.assertEqual(run.await_args.kwargs["voice"], cli.SPEECH)
            run.reset_mock()
            cli.SPEECH.write_text(f"#!{sys.executable}\nprint('{{\"error\":\"未授权\"}}')\nexit(1)\n")
            with self.assertRaisesRegex(ValueError, "未授权"):
                serve("--voice")
            for args in (("--demo", "--voice"), ("--experimental-native", "--voice"), ("--voi",)):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    serve(*args)
            run.assert_not_called()
            serve()
            self.assertIsNone(run.await_args.kwargs["voice"])


class VoiceTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        tmp = self.enterContext(tempfile.TemporaryDirectory())
        self.bridge = Bridge(dict(token=TOKEN), voice=helper(tmp))
        self.now = 100
        self.bridge.desk.clock = lambda: self.now
        self.socket = Path(tmp) / "test.sock"
        await self.enterAsyncContext(await asyncio.start_unix_server(self.bridge.local, self.socket))
        server = await self.enterAsyncContext(await serve(self.bridge.handle, "127.0.0.1", 0))
        self.url = f"ws://127.0.0.1:{server.sockets[0].getsockname()[1]}/watch"
        for cid in "abcdef":
            await self.event(cid, event="beforeSubmitPrompt")
        self.tasks = self.bridge.desk.tasks
        self.ref = self.tasks["a"].ref

    async def event(self, cid="a", gen="1", event="stop", **kwargs):
        payload = dict(type="event", conversation_id=cid, generation_id=gen, event=event)
        if event == "stop":
            payload.update(result="completed", voiceHook=True)
        payload.update(kwargs)
        reader, writer = await asyncio.open_unix_connection(self.socket)
        writer.write(json.dumps(payload).encode() + b"\n")
        result = await asyncio.wait_for(reader.read(), 1)
        writer.close()
        await writer.wait_closed()
        return result

    async def watch(self, enabled=True):
        self.ws = await self.enterAsyncContext(connect(self.url, proxy=None))
        await self.send("hello", token=TOKEN, pages=True)
        snapshot = await self.recv("snapshot")
        self.assertIs(snapshot["voice"], enabled)
        self.assertEqual(snapshot["tasks"][0]["ref"], self.ref)
        return snapshot

    async def send(self, kind, **values):
        await self.ws.send(json.dumps(dict(type=kind, **values)))

    async def recv(self, kind):
        async with asyncio.timeout(3):
            while True:
                msg = json.loads(await self.ws.recv())
                if msg["type"] == "ping":
                    await self.send("pong")
                    if kind == "ping":
                        return msg
                elif msg["type"] == "snapshot" and kind != "snapshot":
                    self.assertNotIn(TEXT, str(msg))
                else:
                    self.assertEqual(msg["type"], kind)
                    return msg

    async def ack(self, expected=None, id=ID):
        msg = await self.recv("voiceAck")
        self.assertEqual(msg["id"], id)
        self.assertTrue(0 < len(msg["message"]) <= 9)
        if expected:
            self.assertEqual(msg["message"], expected)
        else:
            self.assertNotEqual(msg["message"], "已排队")

    async def start(self, ref=None, size=8000, id=ID, **options):
        await self.send("voiceStart", id=id, ref=ref or self.ref, bytes=size, **options)

    async def upload(self, mode=0, id=ID, ref=None, **options):
        await self.start(id=id, ref=ref, **options)
        for _ in range(8):
            await self.ws.send(bytes([mode]) * 1000)
        await self.send("voiceEnd", id=id)

    async def draft(self, mode=0, text=TEXT):
        await self.upload(mode)
        self.assertEqual(await self.recv("voiceDraft"), dict(type="voiceDraft", id=ID, text=text))

    async def queue(self):
        await self.draft()
        await self.send("voiceConfirm", id=ID, ref=self.ref)
        await self.ack("已排队")

    async def test_authenticated_matching_success_once(self):
        other = await self.enterAsyncContext(connect(self.url, proxy=None))
        await other.send(json.dumps(dict(type="hello", token="invalid")))
        with self.assertRaises(ConnectionClosed):
            await other.recv()
        self.assertIsNone(self.bridge.voice)
        await self.watch()
        await self.queue()
        self.assertEqual(await self.event("b"), b"")
        self.assertEqual(await self.event(gen="late"), b"")
        self.assertEqual(await self.event(event="afterFileEdit", voiceHook=True, result="completed"), b"")
        reply = await self.event()
        self.assertEqual(len(reply.splitlines()), 1)
        self.assertEqual(json.loads(reply), {"followup_message": TEXT})
        self.assertEqual(await self.event(), b"")
        self.assertFalse(self.bridge.voice.items)

    async def test_two_queued_sessions_never_share_text(self):
        await self.watch()
        await self.queue()
        other, ref = "0" * 16, self.tasks["b"].ref
        await self.upload(8, other, ref)
        self.assertEqual(await self.recv("voiceDraft"), dict(type="voiceDraft", id=other, text="字" * 48))
        await self.send("voiceConfirm", id=other, ref=ref)
        await self.ack("已排队", other)
        self.assertEqual(json.loads(await self.event("b")), {"followup_message": "字" * 48})
        self.assertEqual(json.loads(await self.event()), {"followup_message": TEXT})

    async def direct_watch(self):
        cid = str(uuid.uuid4())
        rows = [(cid if key == "a" else key, task) for key, task in self.tasks.items()]
        self.tasks.clear()
        self.tasks.update(rows)
        self.bridge.direct = True
        rows = (await self.watch())["tasks"]
        self.assertNotIn(cid, str(rows))
        self.assertEqual(rows[0]["voiceChat"], self.tasks[cid].chat_ref)
        self.assertNotIn("voiceCopy", rows[0])
        return cid

    async def test_direct_consumes_one_reviewed_prompt_per_press(self):
        # Real watch frames and local socket, fake AX app. No real UI or clipboard.
        cid = await self.direct_watch()

        def sender(app, nonce):
            import socket

            def step(name):
                with socket.socket(socket.AF_UNIX) as client:
                    client.settimeout(1)
                    client.connect(str(self.socket))
                    client.sendall(json.dumps(dict(type="voice-step", step=name, nonce=nonce)).encode() + b"\n")
                    return json.loads(client.recv(1024))

            self.assertEqual(step("press"), {})
            self.assertEqual(step("target"), {"target": cid})
            self.assertEqual(step("target"), {})
            self.assertEqual(step("fill"), {"text": TEXT})
            self.assertEqual(step("press"), {"permit": "press"})
            self.assertEqual(step("press"), {})
            return {"result": "pressed"}

        with patch("bridge.voice.send_app", side_effect=sender) as launch:
            for status in ("done", "idle", "error", "active"):
                self.tasks[cid].status = status
                await self.upload(direct=True)
                self.assertEqual((await self.recv("voiceDraft"))["text"], TEXT)
                await self.send("voiceSend", id=ID, ref=self.ref)
                await self.ack("已点发送")
                await self.send("voiceSend", id=ID, ref=self.ref)
                await self.ack("语音已失效")
                self.assertEqual(await self.event(cid), b"")
            self.assertEqual(launch.call_count, 4)

    async def test_archived_transcription_has_no_delivery_route(self):
        self.tasks["b"].archived = True
        self.tasks["b"].status = "done"
        self.bridge.direct = True
        row = (await self.watch())["tasks"][1]
        self.assertIs(row["voicePreview"], True)
        self.assertNotIn("voiceChat", row)
        self.assertNotIn("voiceCopy", row)
        ref = row["ref"]
        with patch("bridge.voice.send_app") as launch, patch("bridge.voice.subprocess.run") as copy:
            await self.start(ref=ref, direct=True)
            await self.ack("仅历史记录")
            await self.start(ref=ref, previewOnly=True, direct=True)
            await self.ack("发送方式已变更")
            await self.upload(ref=ref, previewOnly=True)
            self.assertEqual((await self.recv("voiceDraft"))["text"], TEXT)
            self.assertFalse(self.bridge.voice.items)
            for kind in ("voiceConfirm", "voiceSend", "voiceCopy"):
                await self.send(kind, id=ID, ref=ref)
                await self.ack("语音已失效")
            launch.assert_not_called()
            copy.assert_not_called()

    async def test_terminal_snapshot_advertises_direct_before_recording(self):
        cid = await self.direct_watch()
        for gen, result in enumerate(("completed", "error", "aborted"), 1):
            if gen > 1:
                await self.event(cid, str(gen), "beforeSubmitPrompt")
                await self.recv("snapshot")
            await self.event(cid, str(gen), result=result)
            row = (await self.recv("snapshot"))["tasks"][0]
            self.assertEqual(row["voiceChat"], self.tasks[cid].chat_ref)
            await self.upload(ref=row["ref"], direct=True)
            self.assertEqual((await self.recv("voiceDraft"))["text"], TEXT)
            await self.send("voiceCancel", id=ID)
            await self.ack("已取消")

    async def test_direct_rejects_mode_switch_and_injected_text(self):
        cid = await self.direct_watch()
        with patch("bridge.voice.send_app") as launch:
            await self.start()
            await self.ack("发送方式已变更")
            for kind, extra in [("voiceConfirm", {}), ("voiceCopy", {}), ("voiceSend", {"text": "替换"})]:
                await self.upload(direct=True)
                await self.recv("voiceDraft")
                await self.send(kind, id=ID, ref=self.ref, **extra)
                await self.ack("语音已失效")
            launch.assert_not_called()
            self.assertEqual(await self.event(cid), b"")

    async def test_direct_revoked_between_fill_and_press(self):
        cid = await self.direct_watch()
        voice = self.bridge.voice
        await self.upload(direct=True)
        await self.recv("voiceDraft")
        with patch.object(voice, "deliver", side_effect=lambda item: None):
            await voice.frame(dict(type="voiceSend", id=ID, ref=self.ref))
            nonce = voice.items[ID].nonce
            self.assertEqual(voice.step("0" * 64, "target"), {})
            self.assertEqual(voice.step(nonce, "target"), {"target": cid})
            self.assertEqual(voice.step(nonce, "fill"), {"text": TEXT})
            await self.event(cid, "new", "beforeSubmitPrompt")
            self.assertEqual(voice.step(nonce, "press"), {})
            await self.ack("语音已失效")

    async def test_direct_no_fallback_on_permission_failure(self):
        cid = await self.direct_watch()
        with patch("bridge.voice.send_app", return_value={"result": "permission"}) as launch:
            await self.upload(direct=True)
            await self.recv("voiceDraft")
            await self.send("voiceSend", id=ID, ref=self.ref)
            await self.ack("请授权发送应用")
            launch.assert_called_once()
            self.assertEqual(await self.event(cid), b"")

    async def test_read_only(self):
        await self.event("b")
        self.bridge.speech = None
        snapshot = await self.watch(enabled=False)
        self.assertNotIn("voiceCopy", snapshot["tasks"][1])
        await self.start()
        await self.ack()
        await self.send("voiceConfirm", ref=self.ref, id=ID)
        await self.ack()
        self.assertEqual(await self.event(), b"")

    async def test_terminal_drafts_are_copy_only(self):
        for cid, result in zip("bcd", ("completed", "error", "aborted")):
            await self.event(cid, result=result)
        rows = (await self.watch())["tasks"]
        self.assertNotIn("voiceCopy", rows[0])
        await self.start(copyOnly=True)
        await self.ack()
        for cid, row in zip("bcd", rows[1:]):
            self.assertIs(row["voiceCopy"], True)
            ref = row["ref"]
            await self.upload(ref=ref, copyOnly=True)
            self.assertEqual((await self.recv("voiceDraft"))["text"], TEXT)
            self.assertEqual(await self.event(cid), b"")  # late stop cannot take this draft
            await self.send("voiceCopy", id=ID, ref=ref)
            await self.ack("已复制到 Mac")
            self.assertFalse(self.bridge.voice.items)
            await self.send("voiceCopy", id=ID, ref=ref)
            await self.ack("语音已失效")
            self.assertEqual(await self.event(cid), b"")

    async def test_clipboard_requires_exact_confirmation_and_current_turn(self):
        await self.event()
        await self.watch()
        with patch("bridge.voice.subprocess.run") as copy:
            for kind, extra in [("voiceConfirm", {}), ("voiceCopy", {"text": "替换"}),
                                ("voiceCancel", {}), ("voiceCopy", {})]:
                await self.upload(copyOnly=True)
                await self.recv("voiceDraft")
                if kind == "voiceCopy" and not extra:
                    await self.event(gen="2", event="beforeSubmitPrompt")
                    await self.ack("语音已失效")
                await self.send(kind, id=ID, ref=self.ref, **extra)
                await self.ack()
            copy.assert_not_called()
        self.assertEqual(await self.event(gen="2"), b"")

    async def test_retained_task_can_dictate_until_displaced(self):
        self.now += 1
        await self.event()
        self.now += 86400
        rows = (await self.watch())["tasks"]
        self.assertIs(rows[0]["voiceCopy"], True)
        await self.upload(copyOnly=True)
        await self.recv("voiceDraft")
        await self.send("voiceCopy", id=ID, ref=self.ref)
        await self.ack("已复制到 Mac")
        await self.upload(copyOnly=True)
        await self.recv("voiceDraft")
        for cid in "bcdef":
            await self.event(cid, event="preToolUse")
        await self.send("voiceCopy", id=ID, ref=self.ref)
        await self.ack("语音已失效")
        self.assertNotIn("a", self.tasks)

    async def test_clipboard_failure_does_not_queue_followup(self):
        await self.event()
        await self.watch()
        await self.upload(copyOnly=True)
        await self.recv("voiceDraft")
        self.bridge.voice.clipboard.unlink()
        await self.send("voiceCopy", id=ID, ref=self.ref)
        await self.ack("复制失败")
        self.assertFalse(self.bridge.voice.items)
        self.assertEqual(await self.event(), b"")

    async def test_target_and_framing_rejections(self):
        self.bridge.desk.cards([dict(conversation_id="c", id="card", title="授权",
                                     options=["是", "否"], approval=True)])
        await self.event("b")
        await self.watch()
        for ref in ("?", self.tasks["b"].ref, self.tasks["c"].ref, self.tasks["f"].ref):
            await self.start(ref)
            await self.ack()
        for size in (7998, 8001, 480002, 8000.0, True):
            await self.start(size=size)
            await self.ack()
        await self.start(id="z" * 16)
        await self.ack(id="")
        await self.start()
        await self.ws.send(bytes(1025))
        await self.ack()
        await self.start()
        await self.ws.send(bytes(1000))
        await self.send("voiceEnd", id=ID)
        await self.ack()
        await self.start()
        await self.send("voiceConfirm", ref=self.ref, id=ID)
        await self.ack()
        self.assertFalse(self.bridge.voice.items)
        self.assertIsNotNone(self.tasks["c"].card)

    async def test_invalid_drafts_and_exact_preview(self):
        await self.watch()
        for mode in range(2, 8):
            await self.upload(mode)
            await self.ack()
            self.assertFalse(self.bridge.voice.items)
        await self.draft(8, "字" * 48)
        await self.send("voiceConfirm", id=ID, ref=self.tasks["b"].ref)
        await self.ack()
        self.assertEqual(await self.event(), b"")
        self.assertEqual(await self.event("b"), b"")

    async def test_out_of_order_and_page_change(self):
        await self.watch()
        await self.start()
        await self.start(self.tasks["b"].ref, id="0" * 16)
        await self.ack(id="0" * 16)
        self.assertFalse(self.bridge.voice.items)
        await self.start()
        await self.send("voiceEnd", id="0" * 16)
        await self.ack(id="0" * 16)
        self.assertFalse(self.bridge.voice.items)
        await self.draft()
        await self.send("voiceConfirm", id=ID, ref=self.ref, text="替换转写")
        await self.ack()
        await self.draft()
        await self.send("page", page=2)
        await self.ack()
        await self.send("voiceConfirm", id=ID, ref=self.ref)
        await self.ack()
        self.assertEqual(await self.event(), b"")

    async def test_helper_timeout(self):
        await self.watch()
        with patch("bridge.voice.RECOGNITION_TIMEOUT", 0.1):
            await self.upload(1)
            await self.ack()
        self.assertFalse(self.bridge.voice.items)
        self.assertEqual(await self.event(), b"")

    async def test_nonblocking_recognition_and_cancellation(self):
        await self.watch()
        await self.upload(1)
        await self.event("b", event="preToolUse")
        await self.recv("snapshot")
        await self.recv("ping")
        await self.send("voiceCancel", id=ID)
        await self.ack("已取消")
        await self.queue()
        await self.send("voiceCancel", id=ID)
        await self.ack("已取消")
        self.assertEqual(await self.event(), b"")

    async def test_deadlines_and_unconfirmed_stop(self):
        await self.watch()
        await self.draft()
        self.now += 60
        await self.send("voiceConfirm", id=ID, ref=self.ref)
        await self.ack()
        await self.queue()
        self.now += 120
        self.assertEqual(await self.event(), b"")
        await self.ack()
        await self.event(gen="2", event="beforeSubmitPrompt")
        self.ref = self.tasks["a"].ref
        await self.recv("snapshot")
        await self.draft()
        self.assertEqual(await self.event(gen="2"), b"")

    async def test_changed_turn_card_and_disconnect(self):
        await self.watch()
        await self.queue()
        await self.event(gen="2", event="beforeSubmitPrompt")
        await self.ack()
        self.assertNotEqual(self.ref, self.tasks["a"].ref)
        await self.start()
        await self.ack()
        self.ref = self.tasks["a"].ref
        await self.queue()
        self.bridge.desk.cards([dict(conversation_id="a", id="x", title="授权", options=["是", "否"])])
        self.bridge.changed.set()
        await self.ack()
        self.bridge.desk.cards([])
        self.bridge.changed.set()
        await self.recv("snapshot")
        await self.queue()
        await self.ws.close()
        self.assertEqual(await self.event(gen="2"), b"")

    async def test_no_fallback_or_retry_after_failure(self):
        await self.watch()
        for i, kwargs in enumerate((dict(voiceHook=1), dict(result="error"), dict(result="cancelled"),
                                    dict(event="sessionEnd"), dict(event="postToolUseFailure")), 1):
            await self.queue()
            self.assertEqual(await self.event(gen=str(i), **kwargs), b"")
            self.assertFalse(self.bridge.voice.items)
            self.assertEqual(await self.event(gen=str(i)), b"")
            await self.ack()
            await self.event(gen=str(i + 1), event="beforeSubmitPrompt")
            self.ref = self.tasks["a"].ref
            await self.recv("snapshot")
