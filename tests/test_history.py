import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from bridge.desk import Desk, RETENTION, Task
from bridge.history import FORMAT, History


class HistoryTests(unittest.TestCase):
    def setUp(self):
        self.directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.now = 5000
        self.wall = 100000
        self.desk = Desk(clock=lambda: self.now)
        self.cache = History(self.directory, b"x" * 64, self.desk, wall=lambda: self.wall)

    def add(self, cid, gen="one", evt="beforeSubmitPrompt", **kwargs):
        self.desk.event(dict(event=evt, conversation_id=cid, generation_id=gen,
                             project="project", **kwargs))

    def restart(self, downtime=0):
        self.wall += downtime
        self.now = 1
        self.desk = Desk(clock=lambda: self.now)
        self.cache = History(self.directory, b"x" * 64, self.desk, wall=lambda: self.wall)
        self.cache.restore()

    def test_restore_dial_and_reply_without_capabilities(self):
        for name in "abcde":
            self.add(name)
        self.add("a", "two", topic="任务详情")
        self.add("a", "two", "afterAgentResponse", reply="回复预览")
        for cid, result in zip("bcd", ("completed", "aborted", "error")):
            self.add(cid, evt="stop", result=result)
        self.desk.cards([dict(conversation_id="e", id="approval-secret", title="sensitive card",
                              options=["Run", "Skip"])])
        old = self.desk.tasks["e"]
        self.cache.flush()
        blob = self.cache.path.read_bytes()
        self.assertEqual(self.cache.path.stat().st_mode & 0o777, 0o600)
        self.assertNotIn("回复预览".encode(), blob)
        plain = self.cache.cipher.decrypt(blob[:12], blob[12:], FORMAT).decode()
        for secret in (old.card.ticket, "approval-secret", "sensitive card", old.ref, old.chat_ref):
            self.assertNotIn(secret, plain)
        self.restart(86400)
        self.assertEqual(list(self.desk.tasks), list("abcde"))
        self.assertEqual([t.status for t in self.desk.tasks.values()],
                         ["active", "done", "idle", "error", "active"])
        self.assertEqual([t.slot for t in self.desk.tasks.values()], [1, 2, 3, 4, 5])
        self.assertEqual(self.desk.message_seq, 0)
        self.assertEqual(self.desk.tasks["a"].reply, "回复预览")
        self.assertEqual(self.desk.tasks["a"].topic, "任务详情")
        self.assertNotEqual(self.desk.tasks["e"].ref, old.ref)
        self.assertIsNone(self.desk.tasks["e"].card)
        self.assertIsNone(self.desk.choose(old.card.ticket, 0))
        self.add("a", "one")
        self.assertEqual(self.desk.tasks["a"].generation, "two")
        self.assertNotIn("回复预览", json.dumps(self.desk.snapshot(), ensure_ascii=False))

    def test_elapsed_downtime_and_latest_five(self):
        for cid in "abcdefg":
            self.add(cid)
            if cid != "a":
                self.add(cid, evt="stop", result="completed")
            self.wall += 1
            self.now += 1
        self.cache.flush()
        self.restart(RETENTION - 7)
        self.assertEqual(len(self.desk.tasks), 7)
        self.now += 1
        self.desk.expire()
        self.assertEqual(list(self.desk.tasks), list("acdefg"))
        self.cache.flush()
        self.restart(86400)
        self.assertEqual(list(self.desk.tasks), list("acdefg"))

    def test_archive_has_no_actions_and_yields_to_live_tasks(self):
        self.desk.tasks["legacy"] = Task("old", "legacy", 0, slot=1, status="done",
                                         archived=True, activity="历史记录")
        self.cache.flush()
        self.restart()
        self.add("legacy", "new")
        row, = self.desk.snapshot(1, direct=True)["tasks"]
        self.assertTrue(row["archived"])
        self.assertNotIn("voiceChat", row)
        self.assertEqual(row["status"], "done")
        for cid in "abcde":
            self.add(cid)
        self.desk.expire()
        self.assertEqual(list(self.desk.tasks), list("abcde"))

    def test_tamper_wrong_pairing_demo_and_interrupted_save(self):
        self.add("a")
        self.cache.flush()
        original = self.cache.path.read_bytes()
        demo = Desk(demo=True)
        History(self.directory, b"x" * 64, demo).flush()
        self.assertEqual(self.cache.path.read_bytes(), original)
        with self.assertLogs(level="WARNING"):
            other = Desk()
            History(self.directory, b"y" * 64, other).restore()
            self.assertFalse(other.tasks)
            with patch("bridge.history.os.replace", side_effect=OSError):
                self.cache.flush()
            self.assertEqual(self.cache.path.read_bytes(), original)
            self.cache.path.write_bytes(original[:-1])
            self.restart()
            self.assertFalse(self.desk.tasks)
