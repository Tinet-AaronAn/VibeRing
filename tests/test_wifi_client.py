"""Desktop USB protocol tests: no network, real serial port or window needed."""
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from bridge import wifi_client as wifi


class WifiClientTests(unittest.TestCase):
    def setUp(self):
        self.serial = self.enterContext(patch.object(wifi.pairing, "_serial"))
        self.status = self.enterContext(patch.object(wifi.pairing, "_status", return_value={
            "configured": True, "wifiUi": True, "wifiCapable": True, "bound": False}))
        self.request = self.enterContext(patch.object(wifi.pairing, "_wifi_request"))
        self.enterContext(patch.object(wifi.time, "sleep"))
        self.args = (None, "COM3")

    def test_discovery_passive_and_prefers_stopwatch(self):
        ports = [SimpleNamespace(device=n, vid=v, pid=p) for n,v,p in (
            ("COM9", None, None), ("/dev/cu.bluetooth", None, None),
            ("/dev/cu.other", 1, 2), ("/dev/cu.usbmodem2101", 0x303A, 0x1001))]
        with patch.object(wifi.list_ports, "comports", return_value=ports):
            self.assertEqual(wifi.ports(), ["/dev/cu.usbmodem2101", "/dev/cu.other", "COM9"])
        self.serial.assert_not_called()

    def test_firmware_gate(self):
        for status in (dict(configured=False, wifiUi=True), dict(configured=True), dict(configured=True, wifiUi=1)):
            self.status.return_value = status
            with self.assertRaises(ValueError):
                wifi.scan(*self.args)
        self.request.assert_not_called()

    def test_local_identity_scans_and_lists_without_usb_key(self):
        self.status.return_value = dict(configured=False, local=True, wifiUi=True, wifiCapable=True)
        self.request.side_effect = [dict(state="scanning", job=7),
                                    dict(state="scanned", job=7, networks=[["Home", -55, True, True]])]
        self.assertEqual(wifi.scan(*self.args),
                         [dict(ssid="Home", rssi=-55, secure=True, supported=True)])
        self.assertTrue(all(call.kwargs == {"local": True} for call in self.request.call_args_list))
        self.request.reset_mock()
        self.request.side_effect = None
        self.request.return_value = dict(names=["Home"], count=1, current=1, preferred=1)
        self.assertEqual(wifi.saved(*self.args),
                         dict(configured=True, names=["Home"], current=1, preferred=1))
        self.assertEqual(self.request.call_args.kwargs, {"local": True})

    def test_only_unconfigured_status_allows_initialization(self):
        self.status.return_value["configured"] = False
        self.assertEqual(wifi.saved(*self.args), dict(configured=False, names=[], preferred=0, current=0))
        self.request.assert_not_called()
        self.status.return_value["configured"] = True
        self.request.side_effect = ValueError("无法验证")
        with self.assertRaisesRegex(ValueError, "无法验证"):
            wifi.saved(*self.args)
        with patch.object(wifi.pairing, "exchange") as send:
            with self.assertRaisesRegex(ValueError, "已初始化"):
                wifi.pair(*self.args)
            send.assert_not_called()

    def test_scan_uses_watch_and_preserves_ssids_without_returning_secrets(self):
        self.request.side_effect = [
            dict(state="scanning", job=61),
            dict(state="scanned", job=61, networks=[
                [" 小安’s iPhone ", -40, True, True],
                ["Hotel", -50, False, False], ["invalid\n", -33, True, True],
                ["x"*33, -32, True, True], ["fake", -23, False, True]])]
        self.assertEqual(wifi.scan(*self.args), [
            dict(ssid=" 小安’s iPhone ", rssi=-40, secure=True, supported=True),
            dict(ssid="Hotel", rssi=-50, secure=False, supported=False)])
        self.assertEqual([call.args[2] for call in self.request.call_args_list],
                         [dict(action="scan"), dict(action="poll", job=61)])

    def test_join_verified_only_once(self):
        self.request.side_effect = [dict(state="joining", job=15), dict(state="joining", job=15),
                                    dict(state="joined", job=15, index=3)]
        self.assertEqual(wifi.join(*self.args, "My Android"), 3)
        self.assertEqual([c.args[2] for c in self.request.call_args_list], [
            dict(action="join", ssid="My Android"),
            dict(action="poll", job=15), dict(action="poll", job=15)])
        self.request.side_effect = [dict(state="joined", job=22, index=1)]
        self.assertEqual(wifi.join(*self.args, "家"), 1)
        self.assertEqual(self.request.call_args.args[2], dict(action="join", ssid="家"))

    def test_join_new_network_sends_password_once(self):
        self.request.side_effect = [dict(state="joined", job=9, index=2)]
        self.assertEqual(wifi.join(*self.args, "New WiFi", "example-pass"), 2)
        self.assertEqual(self.request.call_args.args[2],
                         dict(action="join", ssid="New WiFi", password="example-pass"))
        self.assertEqual(self.request.call_args.kwargs, {"local": False})
        for bad in ("short", "x" * 64, "example\0pass", "example\npass", "密码"):
            with self.subTest(password=bad), self.assertRaises(ValueError):
                wifi.join(*self.args, "New WiFi", bad)
        self.request.assert_called_once()

    def test_rejected_expired_or_unconfirmed_never_retries_join(self):
        for end in (dict(state="joined", job=3, index=1), dict(state="joined", job=2, index=True),
                    dict(state="scanned", job=2), dict(state="saveError", job=2),
                    dict(state="failed", job=2), dict(state="full", job=2), TimeoutError()):
            self.request.reset_mock()
            self.request.side_effect = [dict(state="joining", job=2), end]
            with self.assertRaises((ValueError, TimeoutError)) as raised:
                wifi.join(*self.args, "home")
            self.assertNotIn("example1", str(raised.exception))
            self.assertEqual([c.args[2]["action"] for c in self.request.call_args_list], ["join", "poll"])

    def test_validation_precedes_connection(self):
        for name, secret in (("a", ""), ("中"*11, "example1"), ("a", "short"), ("a", "x"*64),
                             ("a", "example\0"), ("a\n", None)):
            with self.assertRaises(ValueError):
                wifi.join(*self.args, name, secret)
        for action, index in (("add", 1), ("unpair", 1), ("remove", 0), ("prefer", True)):
            with self.assertRaises(ValueError):
                wifi.manage(*self.args, action, index, "home")
        self.serial.assert_not_called()

    def test_profiles_never_request_credentials_from_watch(self):
        self.request.side_effect = [
            dict(names=["home", "office"], count=2, current=0, preferred=2, unrelated="x"),
            dict(index=1, count=2, current=0, preferred=1),
            dict(index=2, count=1, current=0, preferred=1)]
        self.assertEqual(wifi.saved(*self.args),
                         dict(configured=True, names=["home", "office"], current=0, preferred=2))
        wifi.manage(*self.args, "prefer", 1, "home")
        wifi.manage(*self.args, "remove", 2, "office")
        self.assertEqual([c.args[2] for c in self.request.call_args_list], [
            dict(action="list"), dict(action="prefer", index=1, ssid="home"),
            dict(action="remove", index=2, ssid="office")])
