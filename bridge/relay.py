"""Single StopWatch relay. Server: Python 3.10+, standard library only.

The watch's WSS session terminates at the Mac, never here. A separate,
mutually authenticated TLS connection carries the encrypted records between
the Mac and the relay. One uplink is consumed per watch connection.
"""
import argparse
import asyncio
import contextlib
import logging
from pathlib import Path
import ssl

MAC_PORT = 9443
WATCH_PORT = 9442


def tls_context(directory: Path, *, server: bool):
    purpose = ssl.Purpose.CLIENT_AUTH if server else ssl.Purpose.SERVER_AUTH
    ctx = ssl.create_default_context(purpose, cafile=str(directory / "ca.pem"))
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.verify_mode = ssl.CERT_REQUIRED
    ctx.load_cert_chain(directory / "cert.pem", directory / "key.pem")
    return ctx


async def transfer(left, right):
    """The application heartbeat is every 2 s; do not queue across outages."""
    async def copy(reader, writer):
        while True:
            data = await asyncio.wait_for(reader.read(16384), 15)
            if not data:
                return
            writer.write(data)
            await asyncio.wait_for(writer.drain(), 5)

    tasks = [asyncio.create_task(copy(left[0], right[1])),
             asyncio.create_task(copy(right[0], left[1]))]
    try:
        await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
    finally:
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)


class Relay:
    def __init__(self):
        self.waiting = None

    async def watch(self, reader, writer):
        try:
            # Only hand off a TLS ClientHello. Do not reserve the Mac for
            # idle TCP connections, health checks or HTTP requests.
            header = await asyncio.wait_for(reader.readexactly(6), 3)
            if header[:2] != b"\x16\x03" or header[5] != 1:
                return
            slot = self.waiting
            if slot is None or slot.done():
                return
            slot.set_result((reader, writer, header))
            writer = None  # the uplink now owns the watch connection
        except (OSError, EOFError, asyncio.TimeoutError):
            pass
        finally:
            if writer is not None:
                writer.close()

    async def mac(self, reader, writer):
        if self.waiting is not None:
            writer.close()
            return
        slot = self.waiting = asyncio.get_running_loop().create_future()
        try:
            while not slot.done():
                writer.write(b"?")
                await asyncio.wait_for(writer.drain(), 5)
                if await asyncio.wait_for(reader.readexactly(1), 5) != b"!":
                    return
                await asyncio.wait([slot], timeout=6)
            watch_in, watch_out, header = slot.result()
            writer.write(b"W" + header)
            await asyncio.wait_for(writer.drain(), 5)
            await transfer((reader, writer), (watch_in, watch_out))
        except (OSError, EOFError, asyncio.TimeoutError):
            pass
        finally:
            self.waiting = None
            if slot.done() and not slot.cancelled():
                slot.result()[1].close()
            writer.close()


class Uplink:
    """Outbound Mac side. Its sole destination is a private loopback WSS listener."""
    def __init__(self, directory, config):
        self.host = config["relayHost"]
        self.port = config["uplinkPort"]
        self.tls = tls_context(directory, server=False)
        self.state = "offline"

    async def once(self, local_port):
        reader, writer = await asyncio.wait_for(asyncio.open_connection(
            self.host, self.port, ssl=self.tls, ssl_handshake_timeout=5), 9)
        try:
            while True:
                command = await asyncio.wait_for(reader.readexactly(1), 15)
                if command == b"W":
                    break
                if command != b"?":
                    return
                self.state = "ready"
                writer.write(b"!")
                await asyncio.wait_for(writer.drain(), 5)
            local = await asyncio.open_connection("127.0.0.1", local_port)
            try:
                self.state = "linked"
                await transfer((reader, writer), local)
            finally:
                local[1].close()
        finally:
            self.state = "offline"
            writer.close()

    async def run(self, local_port):
        delay = 1
        while True:
            started = asyncio.get_running_loop().time()
            try:
                await self.once(local_port)
            except (OSError, EOFError) as exc:
                logging.info("中继连接中断：%s", type(exc).__name__)
            if asyncio.get_running_loop().time() - started > 10:
                delay = 1
            await asyncio.sleep(delay)
            delay = min(15, delay * 2)


async def run(args):
    relay = Relay()
    tls = tls_context(args.certs, server=True)
    async with contextlib.AsyncExitStack() as stack:
        await stack.enter_async_context(await asyncio.start_server(
            relay.mac, args.bind, args.mac_port, ssl=tls, ssl_handshake_timeout=5))
        await stack.enter_async_context(await asyncio.start_server(
            relay.watch, args.bind, args.watch_port, limit=16384))
        await asyncio.Future()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="VibeRing 单设备中继")
    parser.add_argument("certs", type=Path)
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--mac-port", type=int, default=MAC_PORT)
    parser.add_argument("--watch-port", type=int, default=WATCH_PORT)
    try:
        asyncio.run(run(parser.parse_args()))
    except KeyboardInterrupt:
        pass
