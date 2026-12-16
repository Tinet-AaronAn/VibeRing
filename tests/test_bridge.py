import asyncio
import hashlib
import json
import os
from pathlib import Path
import shlex
import ssl
import sys
import tempfile
import unittest
import uuid

from websockets.asyncio.client import connect
from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed

from bridge import hook, pairing
from bridge.__main__ import hooks
from bridge.desk import Desk
from bridge.server import Bridge


def event(cid, gen="v1", event="beforeSubmitPrompt", **kwargs):
    return dict(type="event", event=event, conversation_id=cid,
                generation_id=gen, project="same", **kwargs)


def card(cid, name):
    return dict(conversation_id=cid, id=name, title="npm test", options=["Run", "Skip"])


class DeskTests(unittest.TestCase):
    def test_message_notifications_follow_content_not_pages_or_tool_activity(self):
        d = Desk()
        for cid in "abcdef":
            d.event(event(cid))
        d.event(event("a"))  # duplicate submission
        d.event(event("a", event="postToolUse"))
        self.assertEqual(d.snapshot(1)["messageSeq"], 6)
        self.assertEqual(d.snapshot(2)["activitySeq"], 1)
        for n, kind in enumerate(("preToolUse", "postToolUse", "postToolUseFailure",
                                   "afterFileEdit", "afterFileEdit"), 2):
            d.event(event("a", event=kind))
            self.assertEqual(d.snapshot(2)["activitySeq"], n)
            self.assertEqual(d.snapshot(1)["messageSeq"], 6)
        reply = event("f", event="afterAgentResponse", reply="结果出来了")
        d.event(reply)
        self.assertEqual(d.snapshot(1)["messageSeq"], 7)
        self.assertNotIn(reply["reply"], str(d.snapshot(1)))
        d.event(reply)
        d.event(event("f", event="stop", result="completed"))
        self.assertEqual(d.snapshot(2)["messageSeq"], 7)
        d.event(event("f", "v2"))
        d.event(reply)  # stale turn
        self.assertEqual(d.snapshot(1)["messageSeq"], 8)
        d.event(dict(reply, generation_id="v2"))
        self.assertEqual(d.snapshot(1)["messageSeq"], 9)
        d.cards([card("a", "first")])
        d.cards([card("a", "first")])
        d.reconnect()
        self.assertEqual(d.snapshot(2)["messageSeq"], 10)
        d.cards([])
        d.cards([card("a", "next")])
        self.assertEqual(d.snapshot(1)["messageSeq"], 11)

    def test_missing_reply_and_reversed_callback_order(self):
        for result in ("completed", "error", "aborted"):
            d = Desk(clock=lambda: 100)
            d.event(event("a"))
            epoch = d.snapshot(1)["messageEpoch"]
            d.event(event("a", event="stop", result=result))
            self.assertEqual(d.message_seq, 2)
            d.event(event("a", event="sessionEnd"))
            d.event(event("a", event="afterAgentResponse", reply="迟到的结果"))
            d.reconnect()
            self.assertEqual(d.message_seq, 2)
            self.assertEqual(d.snapshot(1)["messageEpoch"], epoch)
            d.event(event("a", "v2"))
            d.event(event("a", "v2", "stop", result=result))
            self.assertEqual(d.message_seq, 4)  # previous turn preview isn't a new result

    def test_five_conversations_and_late_events(self):
        d = Desk()
        for i in range(5):
            d.event(event(str(i)))
        d.event(event("0", event="postToolUseFailure"))
        self.assertEqual(d.tasks["0"].status, "active")
        d.event(event("0", "v2"))
        d.event(event("0", event="stop", result="error"))
        self.assertEqual(d.tasks["0"].status, "active")
        d.event(event("1", event="stop", result="completed"))
        d.event(event("1", event="afterFileEdit"))
        self.assertEqual(d.tasks["1"].status, "done")
        d.event(event("5"))
        self.assertEqual(d.tasks["5"].slot, 6)  # finished tasks keep their place for 30 minutes
        self.assertEqual([d.tasks[str(i)].slot for i in (0, 1, 2, 3, 4)], [1, 2, 3, 4, 5])

    def test_keep_running_and_hold_finished(self):
        now = 1000
        d = Desk(clock=lambda: now)
        d.event(event("run"))
        for cid, result, status in (("done-task", "completed", "done"),
                                    ("bad", "error", "error"), ("halt", None, "idle")):
            d.event(event(cid))
            d.event(event(cid, event="stop", **({} if result is None else {"result": result})))
            self.assertEqual(d.tasks[cid].status, status)
        d.tasks["run"].updated = now - 10000
        now += 1799
        self.assertEqual({row["slot"]: row["status"] for row in d.snapshot()["tasks"]},
                         {1: "active", 2: "done", 3: "error", 4: "idle"})
        now += 1
        self.assertEqual({row["slot"]: row["status"] for row in d.snapshot()["tasks"]},
                         {1: "active", 2: "done", 3: "error", 4: "idle"})
        d.event(event("fifth", event="stop", result="completed"))
        now += 86400
        self.assertEqual(len(d.snapshot()["tasks"]), 5)
        d.event(event("sixth"))
        self.assertEqual(len(d.snapshot()["tasks"]), 6)  # oldest is still running
        d.event(event("seventh"))
        d.expire()
        self.assertEqual(list(d.tasks), ["run", "bad", "halt", "fifth", "sixth", "seventh"])

    def test_keep_latest_five_by_update_and_expire_only_older_finished(self):
        now = 0
        desk = Desk(clock=lambda: now)
        for cid in "abcdefg":
            desk.event(event(cid, event="stop", result="completed"))
            now += 1
        desk.event(event("a", "v2"))
        desk.event(event("a", "v2", "stop", result="error"))
        now = 1800
        self.assertEqual(len(desk.snapshot()["tasks"]), 7)
        now += 1
        self.assertEqual(len(desk.snapshot()["tasks"]), 6)
        self.assertNotIn("b", desk.tasks)
        now += 1
        self.assertEqual(desk.snapshot(2)["pages"], 1)
        self.assertEqual(list(desk.tasks), list("adefg"))
        now += 86400
        self.assertEqual([t["slot"] for t in desk.snapshot()["tasks"]], [1, 2, 3, 4, 5])
        desk.event(event("h"))
        desk.expire()
        self.assertEqual(list(desk.tasks), list("aefgh"))

    def test_pages_keep_all_tasks_and_compact_after_expiry(self):
        now = 100
        d = Desk(clock=lambda: now)
        d.event(dict(event("0", event="stop", result="completed"), project="m5stack"))
        for i in range(1, 26):
            d.event(dict(event(str(i)), project=f"task{i}"))
        self.assertEqual(d.snapshot(1)["tasks"][0]["name"], "VibeRing")
        self.assertEqual(d.snapshot(1)["tasks"][0]["status"], "done")
        self.assertEqual(d.snapshot(6)["pages"], 6)
        self.assertEqual(d.snapshot(6)["tasks"][0]["name"], "task25")
        self.assertEqual(len(d.snapshot()["tasks"]), 26)
        d.cards([card("25", "pending")])
        self.assertEqual(d.snapshot(1)["pendingPage"], 6)
        self.assertNotIn("request", json.dumps(d.snapshot(1)))
        now += 1800
        last = d.snapshot(6)
        self.assertEqual((last["page"], last["pages"]), (5, 5))
        self.assertEqual([t["name"] for t in last["tasks"]], [f"task{i}" for i in range(21, 26)])
        self.assertEqual([t["slot"] for t in last["tasks"]], [1, 2, 3, 4, 5])
        self.assertEqual(d.snapshot(1)["tasks"][0]["name"], "task1")

    def test_interleaved_same_title_100(self):
        d = Desk()
        d.event(event("a"))
        d.event(event("b"))
        for i in range(50):
            rows = [card("a", f"a{i}"), card("b", f"b{i}")]
            d.cards(rows)
            a, b = [row["request"]["id"] for row in d.snapshot()["tasks"]]
            self.assertNotEqual(a, b)
            self.assertIsNone(d.choose(b, -1))
            self.assertIsNone(d.choose(b, True))
            self.assertEqual(d.choose(b, 1), f"b{i}")
            d.cards(rows)
            self.assertIsNone(d.choose(b, 0))
            self.assertEqual(d.choose(a, 0), f"a{i}")

    def test_approval_marker_is_explicit_and_bound_to_the_card(self):
        d = Desk()
        d.event(event("a"))
        d.event(event("b"))
        run = dict(card("a", "run"), approval=True)
        question = card("b", "ask")  # Same labels, not an authorization prompt.
        d.cards([run, question])
        first, second = d.snapshot(1)["tasks"]
        self.assertIs(first["approval"], True)
        self.assertNotIn("approval", second)
        d.cards([dict(run, approval=False), question])
        self.assertIsNone(d.choose(first["request"]["id"], 0))
        self.assertIsNone(d.tasks["a"].card)

    def test_invalidation(self):
        for action in ("edit", "duplicate", "withdraw", "timeout", "stop", "new", "disconnect"):
            with self.subTest(action=action):
                now = 100
                d = Desk(clock=lambda: now)
                d.event(event("a"))
                row = card("a", "test")
                d.cards([row])
                old = d.tasks["a"].card.ticket
                if action == "edit":
                    d.cards([{**row, "title": "different"}])
                elif action == "duplicate":
                    d.cards([row, row])
                elif action == "withdraw":
                    d.cards([])
                elif action == "timeout":
                    now += 91
                elif action == "stop":
                    d.event(event("a", event="stop"))
                elif action == "new":
                    d.event(event("a", "v2"))
                else:
                    d.reconnect()
                self.assertIsNone(d.choose(old, 0))

    def test_minimal_telemetry(self):
        raw = dict(conversation_id="a", generation_id="1", hook_event_name="preToolUse",
                   tool_name="Shell", workspace_roots=["/private/project"],
                   prompt="private prompt", tool_input={"command": "private command"})
        self.assertNotIn("private", json.dumps(hook.envelope(raw)))
        self.assertIsNone(hook.envelope(dict(raw, parent_conversation_id="b")))

    def test_topic_and_reply_are_bounded_per_conversation(self):
        desk = Desk()
        for cid, prompt, label in (("a", "设置自动熄屏", "自动熄屏"), ("b", "授权选择", "授权预选")):
            msg = hook.envelope(dict(hook_event_name="beforeSubmitPrompt", conversation_id=cid,
                                     generation_id="1", workspace_roots=["/private/m5stack"],
                                     prompt=f"private {prompt} confidential"))
            self.assertNotIn("private", json.dumps(msg))
            self.assertNotIn("confidential", json.dumps(msg))
            self.assertEqual(msg["topic"], label)
            desk.event(msg)
        for i in range(16):
            desk.event(event("a", "1", "preToolUse", tool="Shell" if i%2 else "Read",
                             topic="不应改变", tool_input="secret"))
        raw = dict(hook_event_name="afterAgentResponse", conversation_id="a", generation_id="1",
                   text="开头" + "字"*200 + "\n**完成**，见[结果](https://example.org/private)。",
                   tool_output="secret", prompt="private")
        msg = hook.envelope(raw)
        self.assertIsNone(hook.envelope(dict(raw, parent_conversation_id="parent")))
        self.assertIsNone(hook.envelope(dict(raw, hook_event_name="afterAgentThought")))
        self.assertIsNone(hook.envelope(dict(raw, text=" \n")))
        self.assertNotIn("reply", hook.envelope(dict(raw, hook_event_name="postToolUse")))
        self.assertNotIn("private", json.dumps(msg))
        desk.event(msg)
        desk.event(event("a", "1", "postToolUse"))
        a, b = desk.snapshot(1)["tasks"]
        self.assertEqual((a["topic"], b["topic"]), ("自动熄屏", "授权预选"))
        self.assertNotIn("recent", a)
        self.assertNotIn("reply", b)
        self.assertEqual(len(a["reply"]), hook.REPLY_LIMIT)
        self.assertTrue(a["reply"].startswith("…"))
        self.assertTrue(a["reply"].endswith("完成，见结果。"))
        self.assertNotIn("secret", json.dumps(a))
        self.assertNotIn("reply", desk.snapshot()["tasks"][0])
        self.assertNotIn("ref", desk.snapshot()["tasks"][0])
        desk.event(event("a", "2", topic="not an allowed label"))
        new = desk.snapshot(1)["tasks"][0]
        self.assertTrue(new["previous"])
        desk.event(dict(msg, reply="过期回复"))
        self.assertEqual(desk.snapshot(1)["tasks"][0]["reply"], a["reply"])
        self.assertNotIn("topic", new)
        self.assertNotEqual(new["ref"], a["ref"])
        self.assertEqual(new["name"], "VibeRing")
        self.assertIsNone(hook.topic_for(None))
        self.assertIsNone(hook.topic_for("继续"))

    def test_reply_and_stop_order_and_card_priority(self):
        now = 0
        desk = Desk(clock=lambda: now)
        desk.event(event("a"))
        desk.event(event("a", event="afterAgentResponse", reply="正在检查"))
        desk.cards([card("a", "run")])
        desk.event(event("a", event="afterAgentResponse", reply="检查完成"))
        self.assertNotIn("reply", desk.snapshot(1)["tasks"][0])
        desk.event(event("a", event="stop", result="completed"))
        now = 60
        desk.event(event("a", event="afterAgentResponse", reply="全部通过"))
        row = desk.snapshot(1)["tasks"][0]
        self.assertEqual((row["reply"], row["status"]), ("全部通过", "done"))
        for cid in "bcdef":
            desk.event(event(cid))
        now = 1800
        self.assertEqual(len(desk.snapshot(1)["tasks"]), 5)
        self.assertNotIn("a", desk.tasks)

    def test_installer_preserves_existing_hooks(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            target = root / "hooks.json"
            existing = {"version": 1, "hooks": {"stop": [{"command": "existing"}]}}
            target.write_text(json.dumps(existing))
            for _ in range(2):
                hooks(root, target)
            data = json.loads(target.read_bytes())
            self.assertEqual(len(data["hooks"]["stop"]), 2)
            self.assertEqual(len(data["hooks"]["afterAgentResponse"]), 1)
            hooks(root, target, remove=True)
            self.assertEqual(existing, json.loads(target.read_bytes()))


class BridgeTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.directory = Path(tmp.name)
        pairing.initialize(self.directory, "127.0.0.1", 8765)
        config, tls = pairing.load(self.directory)
        self.bridge = Bridge(config)
        self.token = config["token"]
        self.tls = ssl.create_default_context(cafile=str(self.directory / "ca.pem"))
        self.tls.maximum_version = ssl.TLSVersion.TLSv1_2
        self.server = await self.enterAsyncContext(await serve(
            self.bridge.handle, "127.0.0.1", 0, ssl=tls, compression=None))
        port = self.server.sockets[0].getsockname()[1]
        self.url = f"wss://127.0.0.1:{port}/watch"

    async def watch(self, token=None, **features):
        ws = await self.enterAsyncContext(connect(self.url, ssl=self.tls, proxy=None))
        await ws.send(json.dumps(dict(type="hello", token=token or self.token, **features)))
        return ws

    async def frame(self, ws, kind="snapshot"):
        async with asyncio.timeout(5):
            while True:
                msg = json.loads(await ws.recv())
                if msg["type"] == "ping":
                    await ws.send('{"type":"pong"}')
                if msg["type"] == kind:
                    return msg

    async def test_watch_pages_and_expiring_last_page(self):
        now = 0
        desk = self.bridge.desk
        desk.clock = lambda: now
        for i in range(5):
            desk.event(dict(event(str(i)), project=f"item{i}"))
        desk.event(dict(event("last", event="stop", result="error"), project="last"))
        ws = await self.watch(pages=True)
        first = await self.frame(ws)
        self.assertEqual((first["page"], first["pages"], len(first["tasks"])), (1, 2, 5))
        await ws.send('{"type":"page","page":2}')
        second = await self.frame(ws)
        self.assertEqual(second["page"], 2)
        self.assertEqual([(t["slot"], t["name"]) for t in second["tasks"]], [(1, "last")])
        now += 1800
        for i in range(5):
            desk.event(event(str(i), event="preToolUse"))
        self.bridge.changed.set()
        returned = await self.frame(ws)
        self.assertEqual((returned["page"], returned["pages"]), (1, 1))
        self.assertEqual([t["ref"] for t in returned["tasks"]], [t["ref"] for t in first["tasks"]])

    async def test_alert_only_changes_notification_counter(self):
        path = self.directory / "events.sock"
        await self.enterAsyncContext(await asyncio.start_unix_server(self.bridge.local, path))
        self.bridge.desk.event(event("a"))
        ws = await self.watch()
        before = await self.frame(ws)
        reader, writer = await asyncio.open_unix_connection(path)
        writer.write(b'{"type":"test-alert"}\n')
        self.assertEqual(json.loads(await reader.readline()), {"online": True})
        writer.close()
        await writer.wait_closed()
        self.assertEqual(await self.frame(ws), dict(before, messageSeq=before["messageSeq"] + 1))

    async def test_private_survey_index(self):
        path = self.directory / "events.sock"
        await self.enterAsyncContext(await asyncio.start_unix_server(self.bridge.local, path))

        async def request(kind):
            reader, writer = await asyncio.open_unix_connection(path)
            writer.write(json.dumps({"type": kind}).encode() + b"\n")
            await writer.drain()
            response = await reader.readline()
            writer.close()
            await writer.wait_closed()
            return json.loads(response)

        desk = self.bridge.desk
        cid, gen = str(uuid.uuid4()), str(uuid.uuid4())
        desk.event(event(cid.upper(), gen))
        desk.event(event("not-a-uuid", str(uuid.UUID(int=0))))
        stale = str(uuid.uuid4())
        desk.event(event(stale))
        desk.tasks[stale].updated -= 10000  # active work does not age into unknown
        for _ in range(3):
            desk.event(event(str(uuid.uuid4())))
        self.assertEqual(desk.snapshot()["overflow"], 0)
        self.assertEqual(desk.snapshot(1)["tasks"][2]["status"], "active")
        index = await request("survey-index")
        again = await request("survey-index")
        self.assertNotEqual(index["salt"], again["salt"])
        self.assertNotIn(cid, json.dumps(index).lower())
        self.assertNotIn(gen, json.dumps(index))
        self.assertEqual([row["slot"] for row in index["entries"]], [1, 1, 3, 4, 5])
        self.bridge.page = 2
        self.assertEqual([row["slot"] for row in (await request("survey-index"))["entries"]], [1])
        self.bridge.page = 1
        for row, kind, value in zip(index["entries"], ("conversation", "generation"), (cid, gen)):
            self.assertEqual(row["kind"], kind)
            self.assertEqual(row["digest"], hashlib.sha256((index["salt"] + value).encode()).hexdigest())
        desk.event(event(cid.upper(), gen, "stop", result="completed"))
        self.assertEqual(desk.tasks[cid.upper()].slot, 1)
        self.assertTrue(any(row["slot"] == 1 and row["status"] == "done"
                            for row in desk.snapshot()["tasks"]))
        base = desk.clock()
        desk.clock = lambda base=base: base + 1801
        self.assertEqual(len(desk.snapshot()["tasks"]), 6)
        for other in list(desk.tasks)[1:]:
            desk.event(event(other, desk.tasks[other].generation, "preToolUse"))
        self.assertEqual(len(desk.snapshot()["tasks"]), 5)
        self.assertNotIn(cid.upper(), desk.tasks)
        ws = await self.watch()
        for report in (await request("status"), await self.frame(ws)):
            self.assertNotIn("digest", json.dumps(report))
            self.assertNotIn("salt", json.dumps(report))
        await ws.send('{"type":"survey-index"}')
        with self.assertRaises(ConnectionClosed):
            await ws.recv()
        desk.demo = True
        self.assertEqual((await request("survey-index"))["entries"], [])

    async def test_auth_and_single_device(self):
        other = await self.watch("wrong")
        with self.assertRaises(ConnectionClosed):
            await other.recv()
        ws = await self.watch()
        self.assertEqual((await self.frame(ws))["tasks"], [])
        second = await self.watch()
        with self.assertRaises(ConnectionClosed):
            await second.recv()

    async def test_demo_and_wifi_reconnect(self):
        self.bridge.desk = Desk(demo=True)
        ws = await self.watch()
        first = await self.frame(ws)
        self.assertEqual(len(first["tasks"]), 5)
        old = first["tasks"][1]["request"]["id"]
        await ws.close()
        async with asyncio.timeout(2):
            while self.bridge.watch is not None:
                await asyncio.sleep(.01)
        ws = await self.watch()
        new = (await self.frame(ws))["tasks"][1]["request"]["id"]
        self.assertNotEqual(old, new)
        for ticket, result in ((old, "请求已失效"), (new, "模拟已响应")):
            await ws.send(json.dumps(dict(type="choose", id=ticket, index=1)))
            self.assertEqual((await self.frame(ws, "ack"))["message"], result)
        self.assertNotIn("request", (await self.frame(ws))["tasks"][1])
        await self.frame(ws, "ping")

    async def test_real_hook_process_to_tls(self):
        target = self.directory / "hooks.json"
        hooks(self.directory, target)
        command = json.loads(target.read_bytes())["hooks"]["preToolUse"][0]["command"]
        local = await asyncio.start_unix_server(self.bridge.local, self.directory / "events.sock")
        async with local:
            ws = await self.watch()
            await self.frame(ws)
            proc = await asyncio.create_subprocess_exec(
                *shlex.split(command), stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
                env={**os.environ, "VIBERING_HOME": str(self.directory)})
            payload = dict(conversation_id="a", generation_id="g", hook_event_name="preToolUse",
                           tool_name="Shell", workspace_roots=["/private/demo"], prompt="private")
            stdout, _ = await proc.communicate(json.dumps(payload).encode())
            self.assertEqual(json.loads(stdout), {"permission": "allow"})
            msg = await self.frame(ws)
            self.assertEqual(msg["tasks"][0]["name"], "demo")
            self.assertNotIn("private", json.dumps(msg))
            command = json.loads(target.read_bytes())["hooks"]["afterAgentResponse"][0]["command"]
            proc = await asyncio.create_subprocess_exec(
                *shlex.split(command), stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
                env={**os.environ, "VIBERING_HOME": str(self.directory)})
            payload.update(hook_event_name="afterAgentResponse", text="**验证通过**。")
            stdout, _ = await proc.communicate(json.dumps(payload).encode())
            self.assertEqual(json.loads(stdout), {})
            row = (await self.frame(ws))["tasks"][0]
            self.assertEqual(row["reply"], "验证通过。")
            self.assertNotIn("private", json.dumps(row))
            status = self.bridge.desk.snapshot()["tasks"][0]
            self.assertTrue(status["hasReply"])
            self.assertNotIn("reply", status)

    async def test_stop_hook_accepts_only_a_short_successful_followup(self):
        async def respond(reader, writer):
            event = json.loads(await reader.readline())
            if event.get("voiceHook"):
                text = "继续测试" if event["generation_id"] == "g" else "字"*49
                writer.write((json.dumps({"followup_message": text}) + "\n").encode())
                await writer.drain()
            writer.close()

        local = await asyncio.start_unix_server(respond, self.directory / "events.sock")
        async with local:
            for gen, status in [("g", "completed"), ("g", "error"), ("long", "completed")]:
                proc = await asyncio.create_subprocess_exec(
                    sys.executable, "-I", hook.__file__, stdin=asyncio.subprocess.PIPE,
                    stdout=asyncio.subprocess.PIPE, env={**os.environ, "VIBERING_HOME": str(self.directory)})
                payload = dict(conversation_id="a", generation_id=gen, hook_event_name="stop", status=status)
                stdout, _ = await proc.communicate(json.dumps(payload).encode())
                expected = {"followup_message": "继续测试"} if gen == "g" and status == "completed" else {}
                self.assertEqual(json.loads(stdout), expected)

    async def test_native_protocol_with_inert_process(self):
        script = self.directory / "inert.py"
        script.write_text(
            f"#!{sys.executable}\nimport json,sys\n"
            f"print({json.dumps(dict(type='cards', cards=[card('c', 'source')]))!r}, flush=True)\n"
            "for line in sys.stdin:\n"
            "    m=json.loads(line)\n"
            "    assert m==dict(type='choose', id='source', index=1)\n"
            "    print(json.dumps(dict(type='ack', id=m['id'], message='mock ack')), flush=True)\n")
        script.chmod(0o700)
        self.bridge.desk.event(event("c"))
        ws = await self.watch()
        await self.frame(ws)
        native = asyncio.create_task(self.bridge.adapter(script))
        try:
            ticket = (await self.frame(ws))["tasks"][0]["request"]["id"]
            await ws.send(json.dumps(dict(type="choose", id=ticket, index=1)))
            self.assertEqual((await self.frame(ws, "ack"))["message"], "mock ack")
        finally:
            native.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await native
