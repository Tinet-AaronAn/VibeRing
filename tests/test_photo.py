import base64
import io
import json
import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch
import zlib

from PIL import Image

from bridge import __main__ as cli, pairing, photo


def image_bytes(size, fmt="PNG", color=(200, 100, 50)):
    buffer = io.BytesIO()
    Image.new("RGB", size, color).save(buffer, fmt)
    return buffer.getvalue()


class PhotoDecodeTests(unittest.TestCase):
    def test_limits_and_formats(self):
        for fmt in ("JPEG", "PNG", "WEBP"):
            data = photo.decode(image_bytes((600, 400), fmt))
            self.assertEqual(len(data), photo.PIXEL_BYTES)
        with self.assertRaisesRegex(ValueError, "JPEG"):
            photo.decode(image_bytes((256, 256), "GIF"))
        with self.assertRaisesRegex(ValueError, "像素"):
            photo.decode(image_bytes((255, 300)))
        with self.assertRaisesRegex(ValueError, "像素"):
            photo.decode(image_bytes((4097, 300)))
        with self.assertRaisesRegex(ValueError, "8 MiB"):
            photo.decode(b"x" * (8 * 1024 * 1024 + 1))
        with self.assertRaisesRegex(ValueError, "无法读取"):
            photo.decode(b"not an image")

    def test_round_mask_and_rgb565(self):
        data = photo.decode(image_bytes((466, 466), color=(248, 124, 4)))
        center = struct_pixel(data, 233, 233)
        self.assertEqual(center, ((248 >> 3) << 11) | ((124 >> 2) << 5) | (4 >> 3))
        self.assertEqual(struct_pixel(data, 0, 0), 0)
        # Center crop uses a square slice instead of stretching a wide photo.
        wide = Image.new("RGB", (900, 300), (0, 0, 255))
        for x in range(300, 600):
            for y in range(300):
                wide.putpixel((x, y), (255, 0, 0))
        buffer = io.BytesIO()
        wide.save(buffer, "PNG")
        cropped = photo.decode(buffer.getvalue())
        self.assertEqual(struct_pixel(cropped, 233, 233), 0xf800)


def struct_pixel(data, x, y):
    at = (y * photo.WIDTH + x) * 2
    return data[at] | data[at + 1] << 8


class PhotoCommandTests(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory())) / "usb"
        self.device = self.enterContext(patch("bridge.pairing._serial")).return_value.__enter__.return_value
        self.sent = []
        self.uploaded = bytearray()
        self.status = dict(type="status", configured=True, wifi=True, online=True, bound=True)

    def exchange(self, device, request, expected, seconds):
        self.sent.append(request)
        kind = request["type"]
        if kind == "status":
            return self.status
        if kind == "photoInfo":
            return dict(type="photoInfo", present=True, width=466, height=466, bytes=photo.PIXEL_BYTES)
        if kind == "photoBegin":
            self.assertEqual(request["length"], photo.PIXEL_BYTES)
            return dict(type="photoReady")
        if kind == "photoChunk":
            raw = base64.b64decode(request["data"])
            self.assertEqual(request["offset"], len(self.uploaded))
            self.assertLessEqual(len(raw), photo.CHUNK_BYTES)
            self.uploaded.extend(raw)
            return dict(type="photoChunk", received=len(self.uploaded))
        if kind == "photoCommit":
            return dict(type="photoSaved", crc32=zlib.crc32(self.uploaded) & 0xffffffff)
        if kind == "photoClear":
            return dict(type="photoCleared")
        self.fail(kind)

    def test_set_streams_every_chunk(self):
        source = Path(self.enterContext(tempfile.TemporaryDirectory())) / "me.png"
        source.write_bytes(image_bytes((512, 512)))
        with patch("bridge.pairing.exchange", side_effect=self.exchange), \
                patch("builtins.print") as output:
            pairing.photo(self.home, "COM3", "set", str(source))
            self.assertIn("2 秒", output.call_args.args[0])
        self.assertEqual(bytes(self.uploaded), photo.decode(source.read_bytes()))
        self.assertEqual([r["type"] for r in self.sent[:3]], ["status", "photoBegin", "photoChunk"])
        self.assertEqual(self.sent[-1], {"type": "photoCommit"})
        self.assertEqual(len([r for r in self.sent if r["type"] == "photoChunk"]), 189)

    def test_watch_created_identity_can_use_usb_photo(self):
        # 2.1.2+ watch initialized on the watch itself: local key, no computer key.
        self.status = dict(type="status", configured=False, local=True, wifi=True, online=True, bound=True)
        source = Path(self.enterContext(tempfile.TemporaryDirectory())) / "me.png"
        source.write_bytes(image_bytes((512, 512)))
        with patch("bridge.pairing.exchange", side_effect=self.exchange), \
                patch("builtins.print") as output:
            pairing.photo(self.home, "COM3", "set", str(source))
            self.assertIn("2 秒", output.call_args.args[0])
        self.assertEqual(self.sent[-1], {"type": "photoCommit"})

    def test_uninitialized_watch_still_rejected(self):
        for status in (
            dict(type="status", configured=False, wifi=False, online=False, bound=False),
            dict(type="status", configured=False, local=False, wifi=False, online=False, bound=False),
        ):
            self.status = status
            self.sent = []
            with self.subTest(status=status), patch("bridge.pairing.exchange", side_effect=self.exchange), \
                    self.assertRaisesRegex(ValueError, "初始化"):
                pairing.photo(self.home, "COM3", "info")
            self.assertEqual(self.sent, [{"type": "status"}])

    def test_clear_and_invalid_argument(self):
        with patch("bridge.pairing.exchange", side_effect=self.exchange):
            pairing.photo(self.home, "COM3", "clear")
        self.assertEqual(self.sent[-1], {"type": "photoClear"})
        with self.assertRaisesRegex(ValueError, "指定"):
            pairing.photo(self.home, "COM3", "set")
        with patch("sys.stderr", new_callable=io.StringIO), patch("sys.argv", ["bridge", "photo", "COM3", "info", "unexpected"]):
            with self.assertRaises(SystemExit) as exited:
                cli.main()
            self.assertEqual(exited.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
