"""微雪 1.75C USB 包离线检查、拆包及回读核验。不会访问串口或运行刷写命令。"""
import argparse
from functools import reduce
from hashlib import md5, sha256
from operator import xor
from pathlib import Path
import re
import struct
import zlib


STOPWATCH = "m5stack-stopwatch"
WAVESHARE = "waveshare-175c"
FLASH_HEADER = {STOPWATCH: 4, WAVESHARE: 5}
MAX_OTA_SIZE = 0x600000
SECTOR = 0x1000
SLOTS = (0x10000, 0x650000)
SLOT_SIZE = 0x640000
BACKUP = Path("ws-original/flash.bin")
OUTPUT = Path("ws-migrate")

# Canonical layout shared by the release gate and this standalone USB tool.
LOW = (
    ("nvs", 1, 2, 0x9000, 0x5000),
    ("otadata", 1, 0, 0xe000, 0x2000),
    ("app0", 0, 0x10, SLOTS[0], SLOT_SIZE),
    ("app1", 0, 0x11, SLOTS[1], SLOT_SIZE),
    ("spiffs", 1, 0x82, 0xc90000, 0x360000),
    ("coredump", 1, 3, 0xff0000, 0x10000),
)
HIGH = (
    ("ota_cache", 1, 0x40, 0x1000000, 0x600000),
    ("voice_cache", 1, 0x41, 0x1600000, 0x400000),
    ("history", 1, 0x42, 0x1a00000, 0x300000),
    ("resources", 1, 0x43, 0x1d00000, 0x200000),
    ("diagnostics", 1, 0x44, 0x1f00000, 0x100000),
)


def partition_table(board):
    rows = {STOPWATCH: LOW, WAVESHARE: LOW + HIGH}[board]
    entries = b"".join(struct.pack("<HBBII16sI", 0x50aa, kind, subtype, addr, size,
                                   label.encode("ascii"), 0)
                       for label, kind, subtype, addr, size in rows)
    trailer = b"\xeb\xeb" + b"\xff" * 14 + md5(entries).digest()
    return (entries + trailer).ljust(0xc00, b"\xff")


def image_bytes(data, flash_sizes, name):
    """Read one ESP image, excluding stale bytes remaining in an OTA slot."""
    if (len(data) < 24 or data[0] != 0xe9 or not 1 <= data[1] <= 16
            or data[3] >> 4 not in flash_sizes or data[12:14] != b"\x09\x00" or data[23] != 1):
        raise ValueError(f"{name}: ESP32-S3 镜像头或 Flash 容量不符")
    pos, checksum = 24, 0xef
    for _ in range(data[1]):
        if pos + 8 > len(data):
            raise ValueError(f"{name}: 镜像段头截断")
        length = struct.unpack_from("<I", data, pos + 4)[0]
        pos += 8
        if length % 4 or pos + length > len(data):
            raise ValueError(f"{name}: 镜像段长度非法")
        checksum = reduce(xor, memoryview(data)[pos:pos + length], checksum)
        pos += length
    end = (pos + 16) & ~15
    if (end + 32 > len(data) or data[end - 1] != checksum
            or sha256(data[:end]).digest() != data[end:end + 32]):
        raise ValueError(f"{name}: 镜像校验失败")
    return data[:end + 32]


def check_identity(app, board, version, *, usb_only=False):
    markers = re.findall(rb'"boardId":"([^"]+)","ota":(true|false)', app)
    paths = re.findall(rb'/api/companions/firmware/([a-z0-9-]+)/latest', app)
    target = f"VIBERING_TARGET:{board}:{version}:END".encode()
    if (board not in FLASH_HEADER or f"VibeRing v{version}\0".encode() not in app
            or markers != [(board.encode(), b"false" if usb_only else b"true")]
            or b"/api/companions/firmware/latest" in app
            or paths != ([] if usb_only else [board.encode()])
            or app.count(b"VIBERING_TARGET:") != (0 if usb_only else 1)
            or (not usb_only and target not in app)):
        raise ValueError(f"{board}: 版本、板型或 OTA 标识不符")


def image_version(app):
    versions = re.findall(rb"VibeRing v(\d+\.\d+\.\d+)\0", app)
    if len(versions) != 1:
        raise ValueError("无法确认唯一的 VibeRing 版本")
    return versions[0].decode("ascii")


# Arduino's boot_app0.bin has a zero sequence in sector 2, NOT an erased sector.
INITIAL_OTA = ((b"\x01\0\0\0" + b"\xff" * 24 + bytes.fromhex("9a984347")).ljust(SECTOR, b"\xff")
               + b"\0" * 4 + b"\xff" * (SECTOR - 4))


def selected_offset(otadata):
    if len(otadata) != 2 * SECTOR:
        raise ValueError("otadata 长度错误")
    if otadata == INITIAL_OTA:
        return SLOTS[0]
    sequences = []
    for start in (0, SECTOR):
        sector = otadata[start:start + SECTOR]
        if sector == b"\xff" * SECTOR:
            continue
        seq, state, crc = struct.unpack_from("<I20xII", sector)
        # ESP-IDF bootloader_common_ota_select_crc covers only ota_seq.
        if (seq in (0, 0xffffffff) or crc != zlib.crc32(sector[:4], 0xffffffff)
                or sector[4:24] not in (b"\xff" * 20, b"\0" * 20)
                or state not in (2, 0xffffffff) or sector[32:] != b"\xff" * (SECTOR - 32)):
            raise ValueError(f"otadata {0xe000 + start:#x} 序号、CRC、状态或填充异常")
        sequences.append(seq)
    if not sequences or (len(sequences) == 2 and abs(sequences[0] - sequences[1]) != 1):
        raise ValueError("otadata 为空或序号冲突、不连续")
    return SLOTS[(max(sequences) - 1) % 2]


def check_backup(backup, digest):
    if len(backup) != 0x2000000 or sha256(backup).hexdigest() != digest:
        raise ValueError("必须使用已回读核对的完整 32 MiB 备份及其 SHA-256")
    if backup.count(b"\xff", 0x1000000) != 0x1000000:
        raise ValueError("高 16 MiB 存有未知数据；请保留备份并停止，不能直接启用新分区")


def check_factory(factory, app):
    if image_bytes(app, (5,), "application.bin") != app or len(app) > MAX_OTA_SIZE:
        raise ValueError("新应用超限或有额外数据")
    version = image_version(app)
    check_identity(app, WAVESHARE, version)
    boot = image_bytes(factory[:0x8000], (5,), "新引导程序")
    header = boot.ljust(0x8000, b"\xff") + partition_table(WAVESHARE).ljust(SECTOR, b"\xff")
    if factory != header + b"\xff" * 0x5000 + INITIAL_OTA + app:
        raise ValueError("factory.bin 分区表、启动记录或应用不匹配")
    return boot, version


def migration_parts(backup, factory, app, running_offset, digest):
    check_backup(backup, digest)
    if backup[0x8000:0x9000] != partition_table(STOPWATCH).ljust(SECTOR, b"\xff"):
        raise ValueError("不是原始 default_16MB 分区表")
    active = selected_offset(backup[0xe000:0x10000])
    if running_offset != active:
        raise ValueError("实际启动地址与 otadata 不符，可能发生过回退")
    old = image_bytes(backup[active:active + SLOT_SIZE], (4, 5), "原活动槽")
    old_version = image_version(old)
    check_identity(old, WAVESHARE, old_version, usb_only=old_version.startswith("2.3."))
    boot, version = check_factory(factory, app)
    if tuple(map(int, version.split("."))) < tuple(map(int, old_version.split("."))):
        raise ValueError("禁止降级迁移")
    original_boot = image_bytes(backup[:0x8000], (4, 5), "原引导程序")
    # Same PlatformIO bootloader, except the flash-size nibble and appended SHA.
    normalized = bytearray(original_boot[:-32])
    normalized[3] = (normalized[3] & 15) | 0x50
    if normalized != boot[:-32] or original_boot.ljust(0x8000, b"\xff") != backup[:0x8000]:
        raise ValueError("非预期的原引导程序，无法确认启动规则")
    padded = app.ljust((len(app) + SECTOR - 1) & -SECTOR, b"\xff")
    return {0: factory[:0x9000], active: padded}


def run(action, running_offset):
    backup = BACKUP.read_bytes()
    digest, filename = BACKUP.with_suffix(".sha256").read_text("ascii").split()
    if filename != str(BACKUP):
        raise ValueError("备份文件名不匹配")
    factory, app = Path("factory.bin").read_bytes(), Path("application.bin").read_bytes()
    files = {"factory.bin": factory, "application.bin": app, "migrate_waveshare.py": Path(__file__).read_bytes()}
    expected_sums = {f"{sha256(data).hexdigest()}  {name}" for name, data in files.items()}
    if set(Path("SHA256SUMS").read_text("ascii").splitlines()) != expected_sums:
        raise ValueError("微雪 USB 包镜像或脚本 SHA-256 不匹配")
    if action == "check":
        check_backup(backup, digest)
        check_factory(factory, app)
        print("备份尺寸、SHA-256 和空白高区检查通过。仍须手动核对板型和原机 verify-flash。")
        return
    parts = migration_parts(backup, factory, app, running_offset, digest)
    if action == "verify":
        expected = bytearray(backup)
        for offset, data in parts.items():
            expected[offset:offset + len(data)] = data
        if (OUTPUT / "readback.bin").read_bytes() != expected:
            raise ValueError("32 MiB 回读不完全匹配，勿启动，请核对备份并恢复")
        print("32 MiB 回读逐字节一致，NVS、otadata、另一应用槽、照片和高区未变。")
        return

    OUTPUT.mkdir(mode=0o700)
    args, sums = [], []
    for offset, data in parts.items():
        path = OUTPUT / f"{offset:#x}.bin"
        with path.open("xb") as stream:
            stream.write(data)
        sums.append(f"{sha256(data).hexdigest()}  {path}\n")
        args.append(f"{offset:#x} {path}")
    (OUTPUT / "SHA256SUMS").write_text("".join(sums), encoding="ascii")
    print(f"已核对 app{SLOTS.index(running_offset)}，仅在确认本机、备份及持续供电后手动执行：")
    print("shasum -a 256 -c ws-migrate/SHA256SUMS &&")
    print(f"  esp --after no-reset verify-flash 0 {BACKUP} &&")
    print("  esp --after no-reset write-flash --flash-size keep", *args)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("check", "prepare", "verify"))
    parser.add_argument("--board", required=True, choices=(WAVESHARE,), help="手动核实的板型")
    parser.add_argument("--running-offset", type=lambda s: int(s, 0), choices=SLOTS,
                        help="从原机启动日志独立确认的实际运行地址")
    args = parser.parse_args()
    if args.action != "check" and args.running_offset is None:
        parser.error("必须先核对实际启动地址 --running-offset")
    try:
        run(args.action, args.running_offset)
    except (ValueError, OSError) as exc:
        parser.exit(1, f"停止：{exc}\n")
