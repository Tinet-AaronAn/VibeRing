import hashlib
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from firmware.tools import package_release as release


class FirmwareReleaseTests(unittest.TestCase):
    def test_tag_must_match_a_numeric_ota_version(self):
        release.check_version("2.0.10", None)
        release.check_version("2.0.10", "v2.0.10")
        for tag in ("2.0.10", "v2.0.1", "v2.0.10-rc1"):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                release.check_version("2.0.10", tag)
        for version in ("v2.0.1", "2.0.1rc1", "2.0.01", "2.0.4294967296"):
            with self.subTest(version=version), self.assertRaises(ValueError):
                release.check_version(version, None)

    def test_wrong_chip_flash_size_or_damaged_image_is_rejected(self):
        header = bytearray(24)
        header[0], header[3], header[12], header[23] = 0xe9, 0x4f, 9, 1
        image = header + hashlib.sha256(header).digest()
        release.check_image(image, "test")
        for index in (0, 3, 12, 23, -1):
            damaged = image.copy()
            damaged[index] = 0
            if index != -1:
                damaged[-32:] = hashlib.sha256(damaged[:-32]).digest()
            with self.subTest(index=index), self.assertRaises(ValueError):
                release.check_image(damaged, "test")

    def test_changed_factory_offsets_block_packaging(self):
        def row(kind, subtype, offset, size):
            return struct.pack("<HBBII20x", 0x50aa, kind, subtype, offset, size)

        data = row(1, 0, 0xe000, 0x2000)
        app0 = row(0, 16, 0x10000, 0x640000)
        app1 = row(0, 17, 0x650000, 0x640000)
        release.check_layout(data + app0 + app1)
        for table in (app0 + app1, data + app0, data + row(0, 16, 0x20000, 0x640000) + app1):
            with self.assertRaises(ValueError):
                release.check_layout(table)

    def test_mislabeled_or_wrong_ota_build_cannot_ship(self):
        def image(marker, board, endpoint):
            data = bytearray(24)
            data[0], data[3], data[12], data[23] = 0xe9, 0x4f, 9, 1
            data += b"VibeRing v2.3.0\0" + marker
            data += f"VIBERING_TARGET:{board}:2.3.0:END\0/api/companions/firmware/{endpoint}/latest".encode()
            return data + hashlib.sha256(data).digest()

        for board, other in ((release.STOPWATCH, release.WAVESHARE),
                             (release.WAVESHARE, release.STOPWATCH)):
            marker = f'"boardId":"{board}","ota":true'.encode()
            good = image(marker, board, board)
            release.check_application(good, board, "2.3.0")
            for bad in (image(b"", board, board), image(marker, board, other),
                        image(marker, other, board), image(marker * 2, board, board),
                        image(marker.replace(board.encode(), other.encode()), board, board)):
                with self.assertRaises(ValueError):
                    release.check_application(bad, board, "2.3.0")
            with self.assertRaises(ValueError):
                release.check_application(good, other, "2.3.0")
            with self.assertRaises(ValueError):
                release.check_application(good, board, "2.3.1")

    def test_release_isolates_usb_and_legacy_ota_and_checksums_all_images(self):
        output = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.object(release, "OUTPUT", output))
        images = {release.STOPWATCH: (b"factory-m5", b"m5"), release.WAVESHARE: (b"factory-ws", b"ws")}
        build = self.enterContext(patch.object(release, "images", side_effect=lambda board, _: images[board]))
        release.package("2.3.0", "v2.3.0")
        prefix = "VibeRing-v2.3.0-"
        ota = prefix + "ota.bin"
        self.assertEqual((output / ota).read_bytes(), b"m5")
        self.assertEqual(json.loads((output / "ota.json").read_bytes()), {
            "version": "2.3.0", "file": ota, "size": 2, "sha256": hashlib.sha256(b"m5").hexdigest()})
        archives = {prefix + "factory.zip": {"factory.bin": b"factory-m5"},
                    prefix + "waveshare-175c-usb.zip": {"factory.bin": b"factory-ws", "application.bin": b"ws"}}
        for name, files in archives.items():
            with zipfile.ZipFile(output / name) as bundle:
                self.assertEqual(set(bundle.namelist()), {*files, "README.md", "SHA256SUMS"})
                self.assertEqual({k: bundle.read(k) for k in files}, files)
                self.assertEqual(bundle.read("SHA256SUMS").decode(),
                                 "".join(release.checksum(k, v) for k, v in files.items()))
        assets = {*archives, ota, "ota.json", "ota-boards.json"}
        index = json.loads((output / "ota-boards.json").read_bytes())
        self.assertEqual(index["schemaVersion"], 1)
        self.assertEqual([entry["boardId"] for entry in index["boards"]], list(images))
        for item in index["boards"]:
            board = item["boardId"]
            data = images[board][1]
            name = prefix + board + "-ota.bin"
            self.assertEqual(item, dict(boardId=board, version="2.3.0", file=name,
                                        size=len(data), sha256=hashlib.sha256(data).hexdigest()))
            self.assertEqual((output / name).read_bytes(), data)
            assets.add(name)
        self.assertEqual({p.name for p in output.iterdir()}, {*assets, "SHA256SUMS"})
        self.assertCountEqual((output / "SHA256SUMS").read_text().splitlines(keepends=True),
                              [release.checksum(k, (output / k).read_bytes()) for k in assets])
        build.side_effect = [images[release.STOPWATCH], FileNotFoundError()]
        with self.assertRaises(FileNotFoundError):
            release.package("2.3.1", None)
        self.assertFalse(list(output.glob("*2.3.1*")))
