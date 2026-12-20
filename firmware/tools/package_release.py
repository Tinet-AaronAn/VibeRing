"""Package a PlatformIO StopWatch build without reading or writing a device."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import tomllib
import zipfile


ROOT = Path(__file__).resolve().parents[2]
PIO = ROOT / "firmware/.pio"
BUILD = PIO / "build/m5stack-stopwatch"
BOOT_APP = PIO / "core/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
OUTPUT = ROOT / "firmware/.build/release"
MAX_OTA_SIZE = 6 * 1024 * 1024


def check_version(version, tag):
    if (not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", version)
            or len(version) >= 32 or any(int(n) > 0xffffffff for n in version.split("."))):
        raise ValueError(f"Expected an OTA-compatible X.Y.Z version, got {version!r}")
    if tag is not None and tag != f"v{version}":
        raise ValueError(f"Tag {tag!r} does not match pyproject.toml (v{version})")


def check_image(image, name):
    # ESP image header: magic, 16 MB flash, ESP32-S3 chip ID and appended hash.
    if (len(image) < 56 or image[0] != 0xe9 or image[3] >> 4 != 4
            or image[12:14] != b"\x09\x00" or image[23] != 1
            or sha256(image[:-32]).digest() != image[-32:]):
        raise ValueError(f"Invalid ESP32-S3 16 MB image or checksum: {name}")


def check_layout(table):
    # The merge offsets below are valid only for the shipped default_16MB.csv.
    slots = {}
    for offset in range(0, len(table) - 31, 32):
        magic, kind, subtype, addr, size = struct.unpack_from("<HBBII", table, offset)
        if magic != 0x50aa:
            break
        if kind == 0 or (kind, subtype) == (1, 0):
            slots[kind, subtype] = (addr, size)
    if slots != {(1, 0): (0xe000, 0x2000), (0, 16): (0x10000, 0x640000),
                 (0, 17): (0x650000, 0x640000)}:
        raise ValueError("Unexpected OTA partition layout; review factory merge offsets")


def checksum(name, data):
    return f"{sha256(data).hexdigest()}  {name}\n"


def package(version, tag):
    check_version(version, tag)
    app = (BUILD / "firmware.bin").read_bytes()
    if not 0 < len(app) <= MAX_OTA_SIZE:
        raise ValueError("OTA image must be between 1 byte and 6 MiB")
    check_image(app, "firmware.bin")
    if f"VibeRing v{version}\0".encode() not in app:
        raise ValueError("Application version mismatch; rebuild with make firmware")
    check_image((BUILD / "bootloader.bin").read_bytes(), "bootloader.bin")
    check_layout((BUILD / "partitions.bin").read_bytes())

    prefix = f"VibeRing-v{version}"
    with tempfile.TemporaryDirectory() as tmp:
        merged = Path(tmp) / "factory.bin"
        subprocess.run([
            "uvx", "--from", "esptool==5.7.0", "esptool", "--chip", "esp32s3",
            "merge-bin", "-o", merged, "0x0", BUILD / "bootloader.bin",
            "0x8000", BUILD / "partitions.bin", "0xe000", BOOT_APP,
            "0x10000", BUILD / "firmware.bin",
        ], check=True)
        factory = merged.read_bytes()
    if factory[0x10000:] != app:
        raise ValueError("Factory image does not contain the exact OTA application")

    OUTPUT.mkdir(parents=True, exist_ok=True)
    archive = OUTPUT / f"{prefix}-factory.zip"
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
        bundle.writestr("factory.bin", factory)
        bundle.writestr("SHA256SUMS", checksum("factory.bin", factory))
        bundle.write(ROOT / "docs/first-flash.md", "README.md")

    ota = OUTPUT / f"{prefix}-ota.bin"
    ota.write_bytes(app)
    # Harness provides the same-origin download URL, not GitHub Releases.
    metadata = OUTPUT / "ota.json"
    metadata.write_text(json.dumps({
        "version": version, "file": ota.name, "size": len(app), "sha256": sha256(app).hexdigest(),
    }, indent=2) + "\n", encoding="utf-8")
    sums = "".join(checksum(path.name, path.read_bytes()) for path in (archive, ota, metadata))
    (OUTPUT / "SHA256SUMS").write_text(sums, encoding="ascii")
    print(f"{OUTPUT}\n{sums}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", help="Require a Git release tag matching pyproject.toml")
    args = parser.parse_args()
    project = tomllib.loads((ROOT / "pyproject.toml").read_text(encoding="utf-8"))
    package(project["project"]["version"], args.tag)
