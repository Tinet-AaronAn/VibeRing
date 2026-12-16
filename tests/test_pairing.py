import base64
import hmac
import io
import json
import os
from pathlib import Path
import pty
import select
import tempfile
import threading
import unittest
from unittest.mock import patch

from bridge import pairing
from bridge.desk import Desk, Task
from bridge.history import History
from cryptography.hazmat.primitives.ciphers.aead import AESGCM


class PairingTests(unittest.TestCase):
    def test_seed_only_empty_offline_dial_and_only_send_labels(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            pairing.initialize(home, "192.168.1.20", 8765)
            token = pairing.load(home)[0]["token"].encode()
            d = Desk()
            d.tasks["private"] = Task("gen", "项目", d.clock(), slot=1, reply="正文不应传输")
            History(home, token, d).flush()
            status = dict(configured=True, online=False, cachedSlots=0)
            with patch.object(pairing, "exchange", side_effect=[
                    {"nonce": "ce" * 12}, {"cachedSlots": 1}]) as send, patch("builtins.print"):
                for change in (dict(configured=False), dict(online=True), dict(cachedSlots=1)):
                    with self.assertRaises(ValueError):
                        pairing.seed_home(home, None, dict(status, **change))
                send.assert_not_called()
                pairing.seed_home(home, None, status)
                packet = send.call_args.args[1]
                self.assertEqual(set(packet), {"type", "bundle"})
                context = b"VibeRing/usb-home/v1"
                key = hmac.digest(token, context, "sha256")
                plain = AESGCM(key).decrypt(b"\xce" * 12, base64.b64decode(packet["bundle"]), context)
                self.assertEqual(json.loads(plain), ["项目", "", "", "", ""])

    def test_status_uses_reported_firmware_and_display_fields_only(self):
        status = dict(configured=True, wifi=True, online=False)
        for version in (None, "1.0", "1.2.3"):
            response = dict(status, version=version, screenOff=True, screenOffSeconds=30,
                            powerKeyGuard=True) if version else status
            with patch("bridge.pairing.serial.Serial"), patch("bridge.pairing.exchange", return_value=response), \
                    patch("builtins.print") as output:
                pairing.usb(None, "watch", "status")
                output.assert_called_once_with(response)

    def test_usb_contract_over_pty(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            pairing.initialize(home, "192.168.1.20", 8765)
            master, slave = pty.openpty()
            self.addCleanup(os.close, master)
            self.addCleanup(os.close, slave)
            frames = []

            def device():
                buf = b""
                while len(frames) < 2 and select.select([master], [], [], 3)[0]:
                    buf += os.read(master, 4096)
                    while b"\n" in buf:
                        raw, buf = buf.split(b"\n", 1)
                        frames.append(json.loads(raw))
                        if frames[-1]["type"] == "status":
                            os.write(master, b'Boot\n{"type":"status","configured":false,"wifi":false,"online":false}\n')
                        else:
                            os.write(master, b'{"type":"paired"}\n')

            worker = threading.Thread(target=device, daemon=True)
            worker.start()
            with patch("sys.stdin.isatty", return_value=True), patch("builtins.input", return_value="办公室"), \
                    patch("getpass.getpass", return_value="example-only"), patch("sys.stdout", new_callable=io.StringIO) as out:
                pairing.usb(home, os.ttyname(slave), "pair")
            worker.join(2)
            self.assertEqual([f["type"] for f in frames], ["status", "pair"])
            packet = frames[1]
            self.assertEqual(len(packet), 7)
            self.assertLess(len(json.dumps(packet).encode()), 4096)
            self.assertEqual(packet["ssid"], "办公室")
            self.assertEqual(packet["ca"], (home / "ca.pem").read_text())
            for field in ("password", "token", "ca"):
                self.assertNotIn(packet[field], out.getvalue())
            for item in home.iterdir():
                self.assertFalse(item.stat().st_mode & 0o077)
                self.assertNotIn(b"example-only", item.read_bytes())
            with self.assertRaises(ValueError):
                pairing.initialize(home, "192.168.1.20", 8765)
