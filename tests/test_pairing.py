import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from bridge import __main__ as cli, local, pairing


class PairingTests(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory())) / "usb"
        self.config = self.home / "config.json"
        self.enterContext(patch.object(local, "HOME", self.home))
        self.device = self.enterContext(patch("bridge.pairing.serial.Serial")).return_value.__enter__.return_value
        self.status = dict(type="status", configured=False, wifi=False, online=False, bound=False)
        self.tty = self.enterContext(patch("sys.stdin.isatty", return_value=True))
        self.name = self.enterContext(patch("builtins.input", return_value="办公室"))
        self.secret = self.enterContext(patch("getpass.getpass", return_value="example-only"))
        self.output = self.enterContext(patch("sys.stdout", new_callable=io.StringIO))

    def run_cli(self, *args):
        with patch("sys.argv", ["bridge", *args]):
            cli.main()

    def respond(self, *replies):
        self.device.read_until.side_effect = [
            json.dumps(msg).encode() + b"\n" for msg in (self.status, *replies)]

    def requests(self):
        return [json.loads(call.args[0]) for call in self.device.write.call_args_list]

    def test_flash_diagnostics_requires_extended_layout(self):
        self.respond()
        with self.assertRaisesRegex(ValueError, "32 MiB"):
            self.run_cli("flash-diagnostics", "COM3")
        self.assertEqual(self.requests(), [{"type": "status"}])

    def test_running_offset_uses_known_waveshare_slots_only(self):
        for value in (0x10000, 0x650000, 0, "0x650000", True, 0xc90000):
            self.status.update(boardId="waveshare-175c", runningOffset=value)
            self.respond()
            self.assertEqual(pairing._status(self.device).get("runningOffset"),
                             hex(value) if value in (0x10000, 0x650000) else None)

    def test_flash_diagnostics_filters_device_input(self):
        self.status.update(extendedStorage=True, boardId="waveshare-175c")
        event = dict(type="ota", stage="install", error="cache", code=-1, http=206,
                     progress=54, retries=3, seq=3, boot=1, ms=30000)
        result = dict(available=True, events=[dict(type="boot", seq=1, boot=1, ms=0, reason=1),
                                              dict(type="wifi", seq=2, boot=1, ms=42, reason=202), event,
                                              dict(type="audioWrite", seq=4, boot=1, ms=31000,
                                                   writeMs=4005, tlsError=-1, queued=12)])
        self.respond(dict(type="flashDiagnostics", **result))
        self.run_cli("flash-diagnostics", "COM3")
        self.assertEqual(self.requests()[-1], {"type": "flashDiagnostics"})
        self.assertEqual(json.loads(self.output.getvalue()), result)
        for bad in (dict(event, ssid="private"), dict(event, progress=True),
                    dict(event, error="private"), dict(event, stage="unknown")):
            self.respond(dict(type="flashDiagnostics", available=True, events=[bad]))
            with self.assertRaises(ValueError):
                self.run_cli("flash-diagnostics", "COM3")
        self.assertNotIn("private", self.output.getvalue())

    def test_first_pair_sends_only_token(self):
        self.tty.return_value = False
        self.respond({"type": "paired"})
        self.run_cli("pair", "COM3")
        token = local.usb_token(self.home)
        self.assertEqual(self.requests(), [{"type": "status"}, {"type": "pair", "token": token}])
        self.assertEqual(list(self.home.iterdir()), [self.config])
        self.assertEqual(json.loads(self.config.read_bytes()), {"token": token})
        self.assertNotIn(token, self.output.getvalue())
        self.name.assert_not_called()
        self.secret.assert_not_called()

    def test_gui_initialization_uses_only_token_from_legacy_config(self):
        self.home.mkdir()
        token = "Aa" * 32
        original = json.dumps(dict(token=token, host="unused", port=8765, ca="unused")).encode()
        self.config.write_bytes(original)
        self.respond({"type": "paired"})
        pairing.pair(self.home, "COM3")
        self.assertEqual(self.requests()[-1], dict(type="pair", token=token))
        self.assertEqual(self.config.read_bytes(), original)
        self.name.assert_not_called()
        self.secret.assert_not_called()

    def test_unconfirmed_pair_keeps_key_and_never_retries(self):
        self.respond({"type": "error"})
        with self.assertRaisesRegex(ValueError, "拒绝"):
            self.run_cli("pair", "COM3")
        self.assertEqual(len(self.requests()), 2)
        self.assertEqual(self.requests()[-1]["token"], local.usb_token(self.home))
        self.assertNotIn("已完成", self.output.getvalue())

    def test_existing_pair_does_not_send_another_request(self):
        self.status["configured"] = True
        self.tty.return_value = False
        self.respond()
        with self.assertRaises(ValueError):
            self.run_cli("pair", "COM3")
        self.assertEqual(self.requests(), [{"type": "status"}])
        self.secret.assert_not_called()
        self.name.assert_not_called()
        self.assertFalse(self.home.exists())

    def test_watch_created_identity_can_be_adopted_only_while_unbound(self):
        self.status.update(local=True)
        self.respond({"type": "paired"})
        self.run_cli("pair", "COM3")
        self.assertEqual(self.requests()[-1], {"type": "pair", "token": local.usb_token(self.home)})
        self.device.write.reset_mock()
        self.status.update(bound=True)
        self.respond()
        with self.assertRaisesRegex(ValueError, "解除绑定"):
            self.run_cli("pair", "COM3")
        self.assertEqual(self.requests(), [{"type": "status"}])
        for local_flag in (1, "true", None):
            self.status.update(local=local_flag, bound=False)
            self.respond()
            with patch("builtins.print") as out:
                self.run_cli("status", "COM3")
            self.assertNotIn("local", out.call_args.args[0])

    def test_status_is_allowlisted_and_bound_must_be_boolean(self):
        self.status.update(version="2.0", screenOff=True, screenOffSeconds=30, powerKeyGuard=True, bound=True,
                           authHttp=403, accessRestricted=True, rssi=-55, voiceSlots=1, previewSlots=2)
        visible = self.status.copy()
        del visible["type"]
        self.status.update(route=1, relayConfigured=True, relayCapable=True, link="old", token="redacted",
                           ssid="private", phase={"password": "private"}, authStage="private", unknown="not printed")
        self.respond()
        with patch("builtins.print") as out:
            self.run_cli("status", "COM3")
            out.assert_called_once_with(visible)
        self.status.update(link="zenava", phase="online", online=True, reason="sensitive",
                           authStage="refresh", voiceSlots=True)
        del visible["voiceSlots"]
        self.respond()
        with patch("builtins.print") as out:
            self.run_cli("status", "COM3")
            out.assert_called_once_with(dict(visible, online=True, link="zenava", phase="online", authStage="refresh"))
        for bound in (0, "true", None):
            self.status.update(bound=bound)
            self.respond()
            with self.assertRaises(ValueError):
                self.run_cli("status", "COM3")
        self.assertFalse(self.home.exists())

    def test_board_status_only_accepts_known_ids_and_boolean_capabilities(self):
        for board, ota in (("m5stack-stopwatch", True), ("waveshare-175c", False)):
            fields = dict(boardId=board, ota=ota, display=True, touch=True, pmu=False)
            self.status.update(fields)
            self.respond()
            result = pairing._status(self.device)
            self.assertEqual({k: result[k] for k in fields}, fields)
        self.status.update(boardId="unexpected", ota=1, display="true", touch=0, pmu=None)
        self.respond()
        self.assertTrue(fields.keys().isdisjoint(pairing._status(self.device)))

    def test_cli_status_reads_ota_diagnostics_without_replacing_capability_or_link_phase(self):
        for board, state, error, http, code in (
            ("m5stack-stopwatch", "downloading", "none", 200, 0),
            ("waveshare-175c", "install-failed", "flash-write", 200, -1),
        ):
            self.status.update(boardId=board, ota=True, phase="ota", authHttp=403, otaState=state,
                               otaProgress=50, otaBytes=1048576, otaTotal=2097152, otaBytesPerSecond=81920,
                               otaRetries=2, otaError=error, otaHttp=http, otaCode=code)
            expected = self.status.copy()
            del expected["type"]
            frame = json.dumps(dict(self.status, otaUrl="private", otaMessage="private")).encode() + b"\n"
            self.device.read_until.side_effect = [frame[:256], frame[256:]]
            with patch("builtins.print") as out:
                self.run_cli("status", "COM3")
                out.assert_called_once_with(expected)

    def test_status_ignores_invalid_ota_diagnostics(self):
        fields = dict(otaState="invalid", otaProgress=101, otaBytes=-1, otaTotal=2**32,
                      otaBytesPerSecond=True, otaRetries=256, otaHttp="403", otaCode=2**31)
        for error in ("private", "timeout\nprivate", "https://private", "x" * 33, None, {"error": "private"}):
            self.status.update(fields, otaError=error, ota=True)
            self.respond()
            result = pairing._status(self.device)
            self.assertEqual({key: value for key, value in result.items() if key.startswith("ota")}, {"ota": True})

    def test_diagnostics_returns_only_validated_events_without_pairing(self):
        events = [[2**32-1, "ws.online", 1, -72], [10, "mic.stop", 120000, 6000]]
        self.respond(dict(type="diagnostics", events=events, text="private"))
        self.run_cli("diagnostics", "COM3")
        self.assertEqual(self.requests(), [{"type": "status"}, {"type": "diagnostics"}])
        self.assertEqual(json.loads(self.output.getvalue()), {"events": events})
        self.assertFalse(self.home.exists())

    def test_diagnostics_rejects_invalid_or_oversized_events(self):
        for events in (None, [[1, "wifi.up", 0, 0]] * 57, [[1, "mic.stop", 0]],
                       [[True, "ws.end", 1, 0]], [[0, "text\n", 2, 3]], [[0, "x", 1, False]]):
            self.respond(dict(type="diagnostics", events=events))
            with self.assertRaisesRegex(ValueError, "诊断"):
                self.run_cli("diagnostics", "COM3")
        self.assertEqual(self.output.getvalue(), "")

    def test_only_usb_subcommands(self):
        with patch("sys.stderr", new_callable=io.StringIO), patch("bridge.wifi_gui.run") as gui:
            self.run_cli("wifi-gui")
            gui.assert_called_once_with(self.home)
            for args in (("serve",), ("init", "localhost"), ("pair", "COM3", "--relay"),
                         ("wifi", "COM3", "list", "1"), ("wifi", "COM3", "prefer")):
                with self.assertRaises(SystemExit) as exit_info:
                    self.run_cli(*args)
                self.assertEqual(exit_info.exception.code, 2)
        self.device.write.assert_not_called()
