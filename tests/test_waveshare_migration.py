import contextlib
import hashlib
import io
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

from firmware.tools import migrate_waveshare as ws
if __package__:
    from .test_release import esp_image
else:
    from test_release import esp_image


def record(seq, state=2):
    raw = struct.pack("<I", seq)
    return (raw + b"\xff" * 20 + struct.pack("<II", state, zlib.crc32(raw, 0xffffffff))).ljust(4096, b"\xff")


def application(version, flash, board="waveshare-175c"):
    data = f'VibeRing v{version}\0"boardId":"{board}","ota":'
    if version.startswith("2.3."):
        data += "false"
    else:
        data += f"true\0VIBERING_TARGET:{board}:{version}:END\0/api/companions/firmware/{board}/latest"
    return esp_image(data.encode(), flash)


def header(board):
    boot = esp_image(b"boot", 0x40 if board == ws.STOPWATCH else 0x50)
    return boot.ljust(0x8000, b"\xff") + ws.partition_table(board).ljust(0x1000, b"\xff")


class WaveshareMigrationTests(unittest.TestCase):
    def test_both_sector_orders_and_arduino_factory(self):
        blank = b"\xff" * 4096
        self.assertEqual(record(1, 0xffffffff) + record(0, 0xffffffff), ws.INITIAL_OTA)
        self.assertEqual(ws.selected_offset(ws.INITIAL_OTA), 0x10000)
        for other in (blank, record(1, 0xffffffff), record(3)):
            for sectors in (record(2) + other, other + record(2)):
                self.assertEqual(ws.selected_offset(sectors), 0x10000 if other == record(3) else 0x650000)

    def test_neither_an_invalid_sector_nor_an_ambiguous_pair_can_be_ignored(self):
        blank = b"\xff" * 4096
        for invalid in (record(0), record(0xffffffff), record(1), record(4), record(3),
                        record(2, 0), record(2, 1), record(2, 3), record(2, 4), record(2, 99),
                        record(2)[:-1] + b"\0", record(2)[:28] + b"\0" * 4 + blank[32:]):
            for sectors in (record(1) + invalid, invalid + record(1)):
                with self.assertRaises(ValueError):
                    ws.selected_offset(sectors)
        for sectors in (blank * 2, blank, ws.INITIAL_OTA[:-1], record(1) + record(0, 0xffffffff)):
            with self.assertRaises(ValueError):
                ws.selected_offset(sectors)

    def setUp(self):
        self.app = application("2.5.0", 0x50)
        self.factory = header(ws.WAVESHARE) + b"\xff" * 0x5000 + ws.INITIAL_OTA + self.app

    def backup(self, slot, original):
        backup = bytearray(b"\xff") * 0x2000000
        backup[:0x9000] = header(ws.STOPWATCH)
        backup[0x9000:0xe000] = b"N" * 0x5000
        backup[0xe000:0x10000] = ws.INITIAL_OTA if slot == 0x10000 else record(1) + record(2)
        backup[slot:slot + len(original)] = original
        backup[0xc90000:0xff0000] = b"P" * 0x360000
        backup[0xff0000:0x1000000] = b"C" * 0x10000
        return backup

    def test_size_digest_and_entire_high_area_are_required(self):
        backup = self.backup(0x10000, application("2.3.0", 0x40))
        with self.assertRaises(ValueError):
            ws.check_backup(backup, "0" * 64)
        for position in (0x1000000, 0x1ffffff):
            backup[position] = 0
            with self.assertRaises(ValueError):
                ws.check_backup(backup, hashlib.sha256(backup).hexdigest())
            backup[position] = 0xff
        del backup[0x1000000:]
        with self.assertRaises(ValueError):
            ws.check_backup(backup, hashlib.sha256(backup).hexdigest())

    def test_no_downgrade_wrong_board_fallback_or_stale_marker(self):
        for original in (application("2.4.3", 0x40, ws.STOPWATCH), application("2.5.1", 0x50),
                         esp_image(b"bad", 0x40) + application("2.4.2", 0x40)):
            backup = self.backup(0x650000, original)
            backup[0x10000:0x10000 + len(self.app)] = self.app
            with self.assertRaises(ValueError):
                ws.migration_parts(backup, self.factory, self.app, 0x650000, hashlib.sha256(backup).hexdigest())
        backup = self.backup(0x650000, application("2.4.3", 0x40))
        digest = hashlib.sha256(backup).hexdigest()
        with self.assertRaises(ValueError):
            ws.migration_parts(backup, self.factory, self.app, 0x10000, digest)
        with self.assertRaises(ValueError):
            ws.migration_parts(backup, self.factory, self.app, 0x650000, "0" * 64)
        for pos in (0, 0x7fff, 0x8000, 0x8fff, 0x650020, 0x1000000):
            backup[pos] ^= 1
            with self.assertRaises(ValueError):
                ws.migration_parts(backup, self.factory, self.app, 0x650000, hashlib.sha256(backup).hexdigest())
            backup[pos] ^= 1
        for pos in (0, 0x8000, 0x9000, 0xe000, 0x10000):
            bad = bytearray(self.factory)
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                ws.migration_parts(backup, bad, self.app, 0x650000, digest)
        for app in (application("2.5.0", 0x40), application("2.5.0", 0x50, ws.STOPWATCH)):
            with self.assertRaises(ValueError):
                ws.migration_parts(backup, self.factory[:0x10000] + app, app, 0x650000, digest)

    def test_both_slots_including_ota_updated_legacy_layout_preserve_all_other_sectors(self):
        for slot, old in ((0x10000, application("2.3.0", 0x40)),
                          (0x650000, application("2.4.3", 0x40)),
                          (0x650000, self.app)):
            with self.subTest(slot=slot):
                backup = self.backup(slot, old)
                parts = ws.migration_parts(backup, self.factory, self.app, slot, hashlib.sha256(backup).hexdigest())
                self.assertEqual(parts, {0: self.factory[:0x9000], slot: self.app.ljust(4096, b"\xff")})

    def test_offline_prepare_and_full_readback_only(self):
        self.enterContext(contextlib.chdir(self.enterContext(tempfile.TemporaryDirectory())))
        output = self.enterContext(contextlib.redirect_stdout(io.StringIO()))
        backup = self.backup(0x650000, application("2.4.3", 0x40))
        backup[0x10000:0x10000 + len(self.app)] = self.app
        ws.BACKUP.parent.mkdir()
        ws.BACKUP.write_bytes(backup)
        ws.BACKUP.with_suffix(".sha256").write_text(f"{hashlib.sha256(backup).hexdigest()}  {ws.BACKUP}\n")
        Path("factory.bin").write_bytes(self.factory)
        Path("application.bin").write_bytes(self.app)
        files = {"factory.bin": self.factory, "application.bin": self.app,
                 "migrate_waveshare.py": Path(ws.__file__).read_bytes()}
        Path("SHA256SUMS").write_text("")
        with self.assertRaises(ValueError):
            ws.run("check", None)
        Path("SHA256SUMS").write_text("".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n"
                                             for name, data in files.items()))
        ws.run("check", None)
        self.assertFalse(ws.OUTPUT.exists())
        with self.assertRaises(ValueError):
            ws.run("prepare", 0x10000)
        self.assertFalse(ws.OUTPUT.exists())
        ws.run("prepare", 0x650000)
        self.assertIn("verify-flash 0 ws-original/flash.bin &&", output.getvalue())
        self.assertIn("write-flash --flash-size keep 0x0 ws-migrate/0x0.bin 0x650000 ws-migrate/0x650000.bin",
                      output.getvalue())
        with self.assertRaises(FileExistsError):
            ws.run("prepare", 0x650000)
        sums = []
        for offset in (0, 0x650000):
            path = ws.OUTPUT / f"{offset:#x}.bin"
            data = path.read_bytes()
            sums.append(f"{hashlib.sha256(data).hexdigest()}  {path}\n")
            backup[offset:offset + len(data)] = data
        self.assertEqual((ws.OUTPUT / "SHA256SUMS").read_text(), "".join(sums))
        readback = ws.OUTPUT / "readback.bin"
        readback.write_bytes(backup)
        ws.run("verify", 0x650000)
        with readback.open("r+b") as stream:
            stream.seek(0x9000)
            stream.write(b"\0")
        with self.assertRaises(ValueError):
            ws.run("verify", 0x650000)
