import configparser
import csv
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from firmware.tools import package_release as release


def esp_image(payload, flash):
    data = bytearray(24)
    data[0], data[1], data[3], data[12], data[23] = 0xe9, 1, flash | 0xf, 9, 1
    payload += b"\0" * (-len(payload) % 4)
    data += struct.pack("<II", 0x3c000020, len(payload)) + payload
    checksum = 0xef
    for value in payload:
        checksum ^= value
    data += b"\0" * (15 - len(data) % 16) + bytes([checksum])
    return bytes(data + hashlib.sha256(data).digest())


class FirmwareReleaseTests(unittest.TestCase):
    def test_arduino_initial_selector_matches_idf_app0(self):
        # ESP-IDF CRC32_LE(UINT32_MAX, little_endian(1)).
        initial = (b"\x01\0\0\0" + b"\xff" * 24 + bytes.fromhex("9a984347")).ljust(0x1000, b"\xff")
        initial += b"\0" * 4 + b"\xff" * 0xffc
        self.assertEqual(release.migration.INITIAL_OTA, initial)
        if release.BOOT_APP.exists():
            self.assertEqual(release.BOOT_APP.read_bytes(), initial)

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
        for board, flash in ((release.STOPWATCH, 0x40), (release.WAVESHARE, 0x50)):
            image = esp_image(b"boot", flash)
            release.check_image(image, board)
            for index in (0, 1, 3, 12, 23, 28, -33, -1):
                damaged = bytearray(image)
                damaged[index] ^= 0x10
                if index != -1:
                    damaged[-32:] = hashlib.sha256(damaged[:-32]).digest()
                with self.subTest(board=board, index=index), self.assertRaises(ValueError):
                    release.check_image(damaged, board)
            with self.assertRaises(ValueError):
                release.check_image(image + b"extra", board)

    def test_platformio_and_csv_match_both_release_layouts(self):
        config = configparser.ConfigParser(interpolation=None)
        firmware = release.ROOT / "firmware"
        config.read(firmware / "platformio.ini")
        m5, ws = config["env:m5stack-stopwatch"], config["env:waveshare-175c"]
        self.assertEqual(m5["board_upload.flash_size"], "16MB")
        self.assertEqual(m5["board_build.partitions"], "default_16MB.csv")
        self.assertEqual(ws["board_upload.flash_size"], "32MB")
        with (firmware / ws["board_build.partitions"]).open() as stream:
            rows = [[x.strip() for x in row] for row in csv.reader(stream) if not row[0].startswith("#")]
        subtypes = {"nvs": 2, "ota": 0, "ota_0": 16, "ota_1": 17, "spiffs": 0x82, "coredump": 3}
        self.assertEqual(len(rows), 11)
        entries = b""
        for name, kind, subtype, addr, size, flags in rows:
            self.assertFalse(flags)
            code = subtypes[subtype] if subtype in subtypes else int(subtype, 0)
            entries += struct.pack("<HBBII16sI", 0x50aa, {"data": 1, "app": 0}[kind], code,
                                   int(addr, 0), int(size, 0), name.encode(), 0)

        def table(data):
            return (data + b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(data).digest()).ljust(0xc00, b"\xff")

        for board, data in ((release.STOPWATCH, entries[:6 * 32]), (release.WAVESHARE, entries)):
            good = table(data)
            release.check_layout(good, board)
            other = release.STOPWATCH if board == release.WAVESHARE else release.WAVESHARE
            with self.assertRaises(ValueError):
                release.check_layout(good, other)
            for pos in range(len(data)):
                wrong = bytearray(data)
                wrong[pos] ^= 1
                with self.subTest(pos=pos), self.assertRaises(ValueError):
                    release.check_layout(table(wrong), board)
            for bad in (table(data + data[:32]), table(data[:-32]), good[:-1],
                        good[:-1] + b"\0", data.ljust(0xc00, b"\xff")):
                with self.assertRaises(ValueError):
                    release.check_layout(bad, board)

    def test_mislabeled_or_wrong_ota_build_cannot_ship(self):
        for board, other in ((release.STOPWATCH, release.WAVESHARE),
                             (release.WAVESHARE, release.STOPWATCH)):
            def image(marker, target, endpoint):
                data = b"VibeRing v2.3.0\0" + marker
                data += f"VIBERING_TARGET:{target}:2.3.0:END\0/api/companions/firmware/{endpoint}/latest".encode()
                return esp_image(data, 0x40 if board == release.STOPWATCH else 0x50)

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

    def test_factory_rejects_mixed_bootloader_selector_and_merge_gaps(self):
        pio = Path(self.enterContext(tempfile.TemporaryDirectory()))
        build = pio / "build" / release.WAVESHARE
        build.mkdir(parents=True)
        self.enterContext(patch.object(release, "PIO", pio))
        self.enterContext(patch.object(release, "BOOT_APP", pio / "boot_app0.bin"))
        boot = esp_image(b"boot", 0x50)
        app = esp_image(b'VibeRing v2.5.0\0"boardId":"waveshare-175c","ota":true\0'
                        b'VIBERING_TARGET:waveshare-175c:2.5.0:END\0/api/companions/firmware/waveshare-175c/latest',
                        0x50)
        table = release.migration.partition_table(release.WAVESHARE)
        (build / "firmware.bin").write_bytes(app)
        (build / "partitions.bin").write_bytes(table)
        (build / "bootloader.bin").write_bytes(esp_image(b"boot", 0x40))
        release.BOOT_APP.write_bytes(release.migration.INITIAL_OTA)
        factory = boot.ljust(0x8000, b"\xff") + table.ljust(0x6000, b"\xff") + release.migration.INITIAL_OTA + app
        merge = self.enterContext(patch.object(release.subprocess, "run",
            side_effect=lambda args, check: args[args.index("-o") + 1].write_bytes(factory)))
        with self.assertRaises(ValueError):
            release.images(release.WAVESHARE, "2.5.0")
        (build / "bootloader.bin").write_bytes(boot)
        release.BOOT_APP.write_bytes(b"\xff" * 0x2000)
        with self.assertRaises(ValueError):
            release.images(release.WAVESHARE, "2.5.0")
        merge.assert_not_called()
        release.BOOT_APP.write_bytes(release.migration.INITIAL_OTA)
        self.assertEqual(release.images(release.WAVESHARE, "2.5.0"), (factory, app))
        factory = factory[:0x9000] + b"\x00" + factory[0x9001:]
        with self.assertRaises(ValueError):
            release.images(release.WAVESHARE, "2.5.0")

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
                    prefix + "waveshare-175c-usb.zip": {"factory.bin": b"factory-ws", "application.bin": b"ws",
                        "migrate_waveshare.py": (release.ROOT / "firmware/tools/migrate_waveshare.py").read_bytes()}}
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
