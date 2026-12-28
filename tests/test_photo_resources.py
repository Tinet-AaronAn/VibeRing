"""USB protocol tests: mock preprocessed bytes and the port, never open a device."""
import io
import unittest
import zlib
from unittest.mock import patch

from bridge import __main__ as cli, photo


class PhotoResourcesTests(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch("bridge.pairing._serial"))
        self.enterContext(patch("bridge.pairing.exchange", side_effect=self.exchange))
        self.output = self.enterContext(patch("sys.stdout", new_callable=io.StringIO))
        self.info = dict(present=True, capacity=4, count=2)
        self.calls = []

    def exchange(self, device, request, expected, seconds):
        self.calls.append(request)
        if expected == "status":
            return dict(configured=False, local=True, wifi=False, online=False, bound=False)
        if expected == "photoInfo":
            return self.info
        if expected == "photoReady":
            self.crc = request["crc32"]
            return {}
        if expected == "photoChunk":
            return {"received": 1}
        if expected == "photoSaved":
            return {"crc32": self.crc}
        if expected == "photoCleared":
            return {}
        self.fail(expected)

    def run_cli(self, *args):
        with patch("sys.argv", ["bridge", "photo", "COM3", *args]):
            cli.main()

    def test_info_and_legacy_fallback(self):
        self.run_cli("info")
        self.assertIn("2/4", self.output.getvalue())
        self.info = {"present": False}
        self.run_cli("info")
        self.assertIn("0/1", self.output.getvalue())
        with self.assertRaisesRegex(ValueError, "不支持"):
            self.run_cli("set", "a", "b")
        self.assertNotIn("photoBegin", [r["type"] for r in self.calls])

    def test_set_reuses_usb_and_clear(self):
        with patch.object(photo, "prepare", side_effect=[(b"a", 0), (b"b", 0)]):
            self.run_cli("set", "a", "b")
        self.assertEqual([r["crc32"] for r in self.calls if r["type"] == "photoBegin"],
                         [zlib.crc32(b"a"), zlib.crc32(b"b")])
        self.assertEqual(sum(r["type"] == "photoCommit" for r in self.calls), 2)
        self.run_cli("clear")
        self.assertEqual(self.calls[-1], {"type": "photoClear"})

    def test_invalid_info_and_partial_batch(self):
        self.info.update(count=5)
        with self.assertRaisesRegex(ValueError, "无效"):
            self.run_cli("set", "a", "b")
        self.info.update(capacity=5)
        with patch.object(photo, "prepare", side_effect=[(b"a", 0), ValueError("bad")]):
            with self.assertRaisesRegex(ValueError, "前 1 张已提交"):
                self.run_cli("set", "a", "b")
        self.assertEqual(self.calls[-1], {"type": "photoCommit"})

    def test_reject_too_many_files(self):
        with patch("sys.stderr", new_callable=io.StringIO), self.assertRaises(SystemExit):
            self.run_cli("set", "a", "b", "c", "d", "e")
        self.assertFalse(self.calls)
