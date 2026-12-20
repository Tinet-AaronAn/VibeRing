import hashlib
import struct
import unittest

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
