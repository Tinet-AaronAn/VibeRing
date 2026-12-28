"""Package both VibeRing boards; only StopWatch may enter the legacy OTA feed."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import tempfile
import tomllib
import zipfile

if __package__:
    from . import migrate_waveshare as migration
else:
    import migrate_waveshare as migration


ROOT = Path(__file__).resolve().parents[2]
PIO = ROOT / "firmware/.pio"
STOPWATCH = migration.STOPWATCH
WAVESHARE = migration.WAVESHARE
MIGRATION_TOOL = Path(migration.__file__)
BOOT_APP = PIO / "core/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
OUTPUT = ROOT / "firmware/.build/release"
MAX_OTA_SIZE = migration.MAX_OTA_SIZE


def check_version(version, tag):
    if (not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", version)
            or len(version) >= 32 or any(int(n) > 0xffffffff for n in version.split("."))):
        raise ValueError(f"Expected an OTA-compatible X.Y.Z version, got {version!r}")
    if tag is not None and tag != f"v{version}":
        raise ValueError(f"Tag {tag!r} does not match pyproject.toml (v{version})")


def check_image(image, board):
    if (board not in migration.FLASH_HEADER or
            migration.image_bytes(image, (migration.FLASH_HEADER[board],), board) != image):
        raise ValueError(f"{board}: unexpected board or trailing image data")


def check_layout(table, board):
    # Exact match includes every label, offset, size, flag, MD5 and padding byte.
    if board not in migration.FLASH_HEADER or table != migration.partition_table(board):
        raise ValueError(f"{board}: unexpected partition layout")


def checksum(name, data):
    return f"{sha256(data).hexdigest()}  {name}\n"


def check_application(app, board, version):
    if not 0 < len(app) <= MAX_OTA_SIZE:
        raise ValueError(f"{board}: application must be between 1 byte and 6 MiB")
    check_image(app, board)
    if migration.image_version(app) != version:
        raise ValueError(f"{board}: version mismatch; rebuild with make firmware")
    migration.check_identity(app, board, version)


def images(board, version):
    build = PIO / "build" / board
    parts = {0: build / "bootloader.bin", 0x8000: build / "partitions.bin",
             0xe000: BOOT_APP, 0x10000: build / "firmware.bin"}
    app = parts[0x10000].read_bytes()
    check_application(app, board, version)
    boot = parts[0].read_bytes()
    check_image(boot, board)
    table = parts[0x8000].read_bytes()
    check_layout(table, board)
    if len(boot) > 0x8000 or BOOT_APP.read_bytes() != migration.INITIAL_OTA:
        raise ValueError(f"{board}: bootloader overlap or unexpected boot_app0.bin")
    with tempfile.TemporaryDirectory() as tmp:
        merged = Path(tmp) / "factory.bin"
        subprocess.run([
            "uvx", "--from", "esptool==5.7.0", "esptool", "--chip", "esp32s3",
            "merge-bin", "-o", merged,
            *(arg for offset, path in parts.items() for arg in (hex(offset), path)),
        ], check=True)
        factory = merged.read_bytes()
    expected = boot.ljust(0x8000, b"\xff") + table.ljust(0x6000, b"\xff") + migration.INITIAL_OTA + app
    if factory != expected:
        raise ValueError(f"{board}: unexpected factory image, offsets or padding")
    return factory, app


def write_bundle(path, guide, files):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as bundle:
        for name, data in files.items():
            bundle.writestr(name, data)
        bundle.writestr("SHA256SUMS", "".join(checksum(k, v) for k, v in files.items()))
        bundle.write(guide, "README.md")


def package(version, tag):
    check_version(version, tag)
    factory, app = images(STOPWATCH, version)
    ws_factory, ws_app = images(WAVESHARE, version)
    prefix = f"VibeRing-v{version}"
    OUTPUT.mkdir(parents=True, exist_ok=True)
    archive = OUTPUT / f"{prefix}-factory.zip"
    write_bundle(archive, ROOT / "docs/first-flash.md", {"factory.bin": factory})
    usb = OUTPUT / f"{prefix}-{WAVESHARE}-usb.zip"
    write_bundle(usb, ROOT / "firmware/waveshare-175c.md",
                 {"factory.bin": ws_factory, "application.bin": ws_app,
                  MIGRATION_TOOL.name: MIGRATION_TOOL.read_bytes()})

    assets = [archive, usb]
    boards = []
    for board, image in ((STOPWATCH, app), (WAVESHARE, ws_app)):
        ota = OUTPUT / f"{prefix}-{board}-ota.bin"
        ota.write_bytes(image)
        boards.append(dict(boardId=board, version=version, file=ota.name,
                           size=len(image), sha256=sha256(image).hexdigest()))
        assets.append(ota)
    index = OUTPUT / "ota-boards.json"
    index.write_text(json.dumps({"schemaVersion": 1, "boards": boards}, indent=2) + "\n", encoding="ascii")
    # Pre-2.4 sync jobs only understand this exact pair. Never alias Waveshare.
    legacy = OUTPUT / f"{prefix}-ota.bin"
    legacy.write_bytes(app)
    metadata = OUTPUT / "ota.json"
    metadata.write_text(json.dumps({
        "version": version, "file": legacy.name, "size": len(app), "sha256": sha256(app).hexdigest(),
    }, indent=2) + "\n", encoding="utf-8")
    assets.extend([index, legacy, metadata])
    sums = "".join(checksum(path.name, path.read_bytes()) for path in assets)
    (OUTPUT / "SHA256SUMS").write_text(sums, encoding="ascii")
    print(f"{OUTPUT}\n{sums}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", help="Require a Git release tag matching pyproject.toml")
    args = parser.parse_args()
    project = tomllib.loads((ROOT / "pyproject.toml").read_text(encoding="utf-8"))
    package(project["project"]["version"], args.tag)
