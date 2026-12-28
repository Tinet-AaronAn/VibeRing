import base64
import hmac
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from bridge import local, pairing


class Watch:
    """Model the other side of the line protocol, including both AEAD directions."""

    def __init__(self, token):
        self.request = AESGCM(hmac.digest(token, b"VibeRing/usb-wifi/request/v1", "sha256"))
        self.reply = AESGCM(hmac.digest(token, b"VibeRing/usb-wifi/reply/v1", "sha256"))
        self.status = dict(type="status", configured=True, wifi=True, online=False, bound=False, wifiCapable=True)
        self.frames = []
        self.received = []
        self.counter = 0
        self.modify = lambda result: result
        self.tamper = False
        self.local = False

    def result(self, command):
        action = command["action"]
        result = dict(action=action, count=2, preferred=1, current=2)
        if action == "list":
            result["names"] = ["办公室", "小安的 iPhone"]
        elif action == "prefer":
            result.update(preferred=command["index"], index=command["index"])
        elif action == "remove":
            result.update(count=1, current=0, index=command["index"])
        elif action == "unpair":
            result = {"action": action}
        return result

    def write(self, data):
        self.frames.append(data)
        msg = json.loads(data)
        kind = msg["type"]
        if kind == "status":
            self.response = self.status
        elif kind == "wifiChallenge":
            self.counter += 1
            self.nonce = self.counter.to_bytes(12, "big")
            self.response = dict(type=kind, nonce=self.nonce.hex())
        elif kind == "wifi":
            assert set(msg) == {"type", "bundle"}
            packet = base64.b64decode(msg["bundle"], validate=True)
            client, sealed = packet[:12], packet[12:]
            try:
                command = json.loads(self.request.decrypt(client, sealed, self.nonce))
            except InvalidTag:
                self.response = {"type": "error"}
                return
            self.received.append(command)
            plain = json.dumps(self.modify(self.result(command)), ensure_ascii=False).encode()
            reply = self.reply.encrypt(self.nonce, plain, client)
            if self.tamper:
                reply = reply[:-1] + bytes([reply[-1] ^ 1])
            self.response = dict(type="wifiResult", bundle=base64.b64encode(reply).decode())
        elif kind == "wifiLocal":
            assert self.local
            command = dict(msg)
            del command["type"]
            self.received.append(command)
            self.response = dict(type="wifiLocalResult", result=self.modify(self.result(command)))
        else:
            raise AssertionError(kind)

    def read_until(self, *args):
        data = json.dumps(self.response, ensure_ascii=False).encode() + b"\n"
        self.frames.append(data)
        return data


class WifiTests(unittest.TestCase):
    def setUp(self):
        self.directory = Path(self.enterContext(tempfile.TemporaryDirectory())) / "usb"
        self.token = local.usb_token(self.directory, create=True).encode()
        self.watch = Watch(self.token)
        self.serial = self.enterContext(patch("bridge.pairing.serial.Serial"))
        self.serial.return_value.__enter__.return_value = self.watch
        self.out = self.enterContext(patch("sys.stdout", new_callable=io.StringIO))

    def wifi(self, action, index=None):
        pairing.wifi(self.directory, "COM12", action, index)

    def test_list_and_mutations(self):
        self.wifi("list")
        self.wifi("prefer", 2)
        self.wifi("remove", 2)
        self.assertEqual(self.watch.received,
                         [dict(action="list"), dict(action="prefer", index=2), dict(action="remove", index=2)])
        text = self.out.getvalue()
        self.assertIn("1. '办公室' 首选", text)
        self.assertIn("2. '小安的 iPhone' 已连接", text)
        self.assertNotIn("办公室".encode(), b"".join(self.watch.frames))
        self.assertNotIn(self.token, b"".join(self.watch.frames))

    def test_stalled_usb_reply_only_probes_status_without_repeating_edit(self):
        for split in (0, 64):
            with self.subTest(split=split):
                device = unittest.mock.Mock()
                result = json.dumps({"type": "wifiResult", "bundle": "a" * 128}).encode() + b"\n"
                device.read_until.side_effect = [result[:split], b"", result[split:]]
                request = {"type": "wifi", "bundle": "single-use"}
                self.assertEqual(pairing.exchange(device, request, "wifiResult", 5), json.loads(result))
                self.assertEqual([json.loads(call.args[0]) for call in device.write.call_args_list],
                                 [request, {"type": "status"}])

    def test_wrong_owner_rejected_before_read_or_change(self):
        self.serial.return_value.__enter__.return_value = other = Watch(b"z" * 64)
        for action, index in (("list", None), ("remove", 1), ("prefer", 2)):
            with self.assertRaisesRegex(ValueError, "拒绝"):
                self.wifi(action, index)
        self.assertEqual(other.received, [])
        self.assertEqual(self.out.getvalue(), "")

    def test_tampered_or_inconsistent_results_never_printed(self):
        self.watch.tamper = True
        with self.assertRaisesRegex(ValueError, "验证"):
            self.wifi("list")
        self.watch.tamper = False
        for change in (dict(names=["private"]), dict(current=True), dict(preferred=4), dict(action="add")):
            self.watch.modify = lambda result: dict(result, **change)
            with self.assertRaises(ValueError):
                self.wifi("list")
        self.assertEqual(self.out.getvalue(), "")

    def test_validation_before_mutation(self):
        for action, index in (("other", None), ("add", None), ("remove", None), ("prefer", True),
                              ("prefer", 0), ("remove", 7), ("list", 2), ("add", 1)):
            with self.assertRaises(ValueError):
                self.wifi(action, index)
        self.serial.assert_not_called()
        self.assertEqual(self.watch.counter, 0)

    def test_list_requires_current_firmware_and_pairing(self):
        self.watch.status.pop("wifiCapable")
        with self.assertRaisesRegex(ValueError, "更新"):
            self.wifi("list")
        self.watch.status.update(configured=False, wifiCapable=True)
        with self.assertRaisesRegex(ValueError, "初始化"):
            self.wifi("list")
        self.assertEqual(self.watch.counter, 0)

    def test_watch_created_identity_manages_wifi_without_usb_key(self):
        self.watch.local = True
        self.watch.status.update(configured=False, local=True)
        self.wifi("list")
        self.wifi("prefer", 2)
        self.wifi("remove", 2)
        self.assertEqual(self.watch.received,
                         [dict(action="list"), dict(action="prefer", index=2), dict(action="remove", index=2)])
        types = [json.loads(frame)["type"] for frame in self.watch.frames
                 if isinstance(frame, bytes) and frame.startswith(b"{") and frame.endswith(b"\n")]
        self.assertIn("wifiLocal", types)
        self.assertNotIn("wifiChallenge", types)
        text = self.out.getvalue()
        self.assertIn("1. '办公室' 首选", text)
        self.assertIn("2. '小安的 iPhone' 已连接", text)

    def test_authenticated_unpair_preserves_local_management_key(self):
        pairing.usb(self.directory, "COM12", "unpair")
        self.assertEqual(self.watch.received, [dict(action="unpair")])
        self.assertNotIn(b'"type":"unpair"', b"".join(self.watch.frames))
        self.assertEqual(local.usb_token(self.directory).encode(), self.token)
        self.assertIn("未确认清除照片", self.out.getvalue())

    def test_unpair_only_confirms_album_clear_from_boolean_receipt(self):
        for cleared in (True, False, 1, "true"):
            self.out.seek(0)
            self.out.truncate()
            self.watch.modify = lambda result: dict(result, photosCleared=cleared)
            pairing.usb(self.directory, "COM12", "unpair")
            self.assertEqual("已确认清除唤醒照片" in self.out.getvalue(), cleared is True)

    def test_bound_or_unconfigured_watch_is_not_erased(self):
        self.watch.status.update(bound=True)
        with self.assertRaisesRegex(ValueError, "云端绑定"):
            pairing.usb(self.directory, "COM12", "unpair")
        self.watch.status.update(bound=False, configured=False)
        pairing.usb(self.directory, "COM12", "unpair")
        self.assertEqual(self.watch.received, [])
        self.assertTrue(all(json.loads(frame)["type"] == "status" for frame in self.watch.frames))

    def test_unpair_rejection_never_falls_back_to_plaintext(self):
        self.serial.return_value.__enter__.return_value = other = Watch(b"0" * 64)
        with self.assertRaisesRegex(ValueError, "拒绝"):
            pairing.usb(self.directory, "COM12", "unpair")
        self.assertNotIn(b'"type":"unpair"', b"".join(other.frames))
        self.assertEqual(self.out.getvalue(), "")

    def test_windows_and_posix_serial_options(self):
        with patch("sys.platform", "win32"):
            self.wifi("list")
            self.assertNotIn("exclusive", self.serial.call_args.kwargs)
            pairing.usb(self.directory, "COM12", "status")
            self.assertNotIn("exclusive", self.serial.call_args.kwargs)
        with patch("sys.platform", "darwin"):
            self.wifi("list")
            self.assertIs(self.serial.call_args.kwargs["exclusive"], True)
