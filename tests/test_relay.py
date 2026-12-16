import asyncio
import json
from pathlib import Path
import ssl
import tempfile
import unittest
from unittest.mock import patch

from websockets.asyncio.client import connect
from websockets.exceptions import ConnectionClosed

from bridge import pairing, relay, server


class RelayTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        pairing.initialize(self.home, "127.0.0.1", 8765)
        pairing.initialize_relay(self.home, "127.0.0.1")
        self.config, self.tls = pairing.load(self.home)
        self.config["port"] = 0
        self.watch_tls = ssl.create_default_context(cafile=str(self.home / "ca.pem"))
        self.watch_tls.maximum_version = ssl.TLSVersion.TLSv1_2
        self.relay = relay.Relay()
        root = self.home / "relay"
        outer = relay.tls_context(root / "server", server=True)
        mac = await self.enterAsyncContext(await asyncio.start_server(
            self.relay.mac, "127.0.0.1", 0, ssl=outer))
        watch = await self.enterAsyncContext(await asyncio.start_server(
            self.relay.watch, "127.0.0.1", 0))
        self.url = f"wss://127.0.0.1:{watch.sockets[0].getsockname()[1]}/watch"
        endpoint = pairing.relay_config(self.home)
        self.mac_port = endpoint["uplinkPort"] = mac.sockets[0].getsockname()[1]
        self.bridge = server.Bridge(self.config, demo=True)
        self.bridge.uplink = relay.Uplink(root / "mac", endpoint)

    async def wait_ready(self):
        async with asyncio.timeout(6):
            while self.bridge.uplink.state != "ready" or self.bridge.watch is not None:
                await asyncio.sleep(.01)

    async def start(self):
        await self.enterAsyncContext(server.listeners(self.bridge, self.config, self.tls))
        await self.wait_ready()

    async def watch(self, token=None):
        ws = await self.enterAsyncContext(connect(
            self.url, ssl=self.watch_tls, compression=None, proxy=None, open_timeout=4))
        await ws.send(json.dumps(dict(type="hello", token=token or self.config["token"])))
        return ws

    async def receive(self, ws, kind):
        async with asyncio.timeout(4):
            while True:
                frame = json.loads(await ws.recv())
                if frame["type"] == "ping":
                    await ws.send('{"type":"pong"}')
                if frame["type"] == kind:
                    return frame

    async def test_round_trip_and_reconnect(self):
        await self.start()
        ws = await self.watch()
        first = await self.receive(ws, "snapshot")
        self.assertEqual(self.bridge.link, "relay")
        self.assertEqual(len(first["tasks"]), 5)
        old = first["tasks"][1]["request"]["id"]
        await ws.close()
        await self.wait_ready()
        ws = await self.watch()
        current = (await self.receive(ws, "snapshot"))["tasks"][1]["request"]["id"]
        self.assertNotEqual(old, current)
        for ticket, expected in [(old, "请求已失效"), (current, "模拟已响应"), (current, "请求已失效")]:
            await ws.send(json.dumps(dict(type="choose", id=ticket, index=0)))
            self.assertEqual((await self.receive(ws, "ack"))["message"], expected)
        await self.receive(ws, "ping")

    async def test_mac_dhcp_changed(self):
        # The paired identity still names the old address. Only the relay TCP
        # endpoint is reachable, and it must not become the TLS identity.
        directory = self.home / "old-mac"
        pairing.initialize(directory, "192.0.2.44", 8765)
        self.config, self.tls = pairing.load(directory)
        self.bridge = server.Bridge(self.config, demo=True)
        endpoint = pairing.relay_config(self.home)
        endpoint["uplinkPort"] = self.mac_port
        self.bridge.uplink = relay.Uplink(self.home / "relay/mac", endpoint)
        with self.assertLogs(level="WARNING") as logs:
            await self.start()
        self.assertIn("仅启用中继", str(logs.output))
        tls = ssl.create_default_context(cafile=str(directory / "ca.pem"))
        async with connect(self.url, ssl=tls, server_hostname="192.0.2.44", proxy=None) as ws:
            await ws.send(json.dumps(dict(type="hello", token=self.config["token"])))
            self.assertEqual(len((await self.receive(ws, "snapshot"))["tasks"]), 5)

    async def test_no_watch_token_at_relay(self):
        await self.start()
        for item in (self.home / "relay/server").iterdir():
            self.assertNotIn(self.config["token"].encode(), item.read_bytes())
            self.assertFalse(item.stat().st_mode & 0o077)
        wrong = await self.watch("not-paired")
        with self.assertRaises(ConnectionClosed):
            await wrong.recv()
        self.assertIsNone(self.bridge.watch)

    async def test_relay_cannot_replace_mac_certificate(self):
        # Clients intentionally abort handshakes in these two tests. Debug
        # mode prints the matching server-side connection reset as a traceback.
        asyncio.get_running_loop().set_debug(False)
        await self.start()
        wrong_ca = ssl.create_default_context(cafile=str(self.home / "relay/mac/ca.pem"))
        with self.assertRaises(ssl.SSLCertVerificationError):
            async with connect(self.url, ssl=wrong_ca, proxy=None, open_timeout=4):
                self.fail("watch accepted wrong certificate")

    async def test_uplink_requires_mac_certificate(self):
        asyncio.get_running_loop().set_debug(False)
        no_cert = ssl.create_default_context(cafile=str(self.home / "relay/mac/ca.pem"))
        async with asyncio.timeout(3):
            try:
                reader, writer = await asyncio.open_connection("127.0.0.1", self.mac_port, ssl=no_cert)
                try:
                    self.assertEqual(await reader.read(1), b"")
                finally:
                    writer.close()
            except (ConnectionResetError, ssl.SSLError):
                pass
        self.assertIsNone(self.relay.waiting)

    async def test_usb_relay_opt_in(self):
        status = dict(configured=True, wifi=False, online=False)
        with patch("bridge.pairing.serial.Serial"), patch("sys.stdin.isatty", return_value=True), \
                patch("builtins.input", return_value="手机热点"), patch("builtins.print"), \
                patch("getpass.getpass", return_value="sample-only"), \
                patch("bridge.pairing.exchange", return_value=status) as exchange:
            with self.assertRaisesRegex(ValueError, "更新"):
                pairing.usb(self.home, "mock", "pair", relay=True)
            self.assertEqual(exchange.call_count, 1)
            status["relayCapable"] = True
            pairing.usb(self.home, "mock", "pair", relay=True)
            packet = exchange.call_args.args[1]
        self.assertEqual(len(packet), 9)
        self.assertEqual(packet["relayPort"], 9442)
        self.assertEqual(pairing.relay_config(self.home)["uplinkPort"], 9443)
        unit = (Path(__file__).resolve().parents[1] / "deploy/vibering-relay.service").read_text()
        self.assertIn("--mac-port 9443 --watch-port 9442", unit)
        self.assertEqual(packet["relayHost"], "127.0.0.1")
        self.assertEqual(packet["ca"], (self.home / "ca.pem").read_text())
        self.assertEqual(packet["token"], self.config["token"])

    async def test_offline_no_buffer(self):
        async with asyncio.timeout(3):
            with self.assertRaises((OSError, EOFError)):
                async with connect(self.url, ssl=self.watch_tls, proxy=None):
                    self.fail("no Mac connected")

    async def test_no_implicit_replacement(self):
        with self.assertRaises(FileExistsError):
            pairing.initialize_relay(self.home, "new.example.org")
        with self.assertRaises(ValueError):
            pairing.initialize_relay(self.home, "https://example.org/watch")
