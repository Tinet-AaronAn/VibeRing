import base64
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zlib

from PIL import Image, ImageFont
from bridge import wake_dial


class WakeDialTests(unittest.TestCase):
    def test_raster_only_usb_and_ack(self):
        tmp = Path(self.enterContext(tempfile.TemporaryDirectory()))
        font, icon = tmp / "font.ttf", tmp / "icon.png"
        font.touch()
        Image.new("L", (32, 32), 255).save(icon)
        self.enterContext(patch.object(ImageFont, "truetype", return_value=ImageFont.load_default(size=28)))
        data = wake_dial.prepare(font, icon)
        self.assertEqual(len(data), 2016)
        self.assertEqual(data[-256:], b"\xff" * 256)
        self.assertTrue(all(any(data[i:i + 160]) for i in range(0, 1760, 160)))
        self.enterContext(patch("bridge.pairing._serial"))
        status = self.enterContext(patch("bridge.pairing._status"))
        exchange = self.enterContext(patch("bridge.pairing.exchange"))
        status.return_value = {"configured": True}
        with self.assertRaises(ValueError):
            wake_dial.manage("COM3", [font, icon])
        exchange.assert_not_called()
        status.return_value.update(extendedStorage=True, photo=True)
        exchange.return_value = {"crc32": zlib.crc32(data)}
        wake_dial.manage("COM3", [font, icon])
        request = exchange.call_args.args[1]
        self.assertLess(len(json.dumps(request)), 4096)
        self.assertEqual(base64.b64decode(request["data"]), data)
        exchange.return_value = {}
        with self.assertRaises(ValueError):
            wake_dial.manage("COM3", [font, icon])
        wake_dial.manage("COM3", [])
        self.assertEqual(exchange.call_args.args[1], {"type": "photoDialClear"})
