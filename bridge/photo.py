"""Prepare and upload the watch owner's wake photo over the local USB channel."""
from __future__ import annotations

from io import BytesIO
from pathlib import Path
import struct
import zlib

from PIL import Image, ImageDraw, ImageOps

WIDTH = HEIGHT = 466
PIXEL_BYTES = WIDTH * HEIGHT * 2
CHUNK_BYTES = 2304
HEADER = struct.Struct("<IHHHHIII40s")
FORMATS = {"JPEG", "PNG", "WEBP"}
MAX_SOURCE_BYTES = 8 * 1024 * 1024
MIN_SOURCE_SIDE = 256
MAX_SOURCE_SIDE = 4096


def decode(raw: bytes) -> bytes:
    """Validate uploader limits and return a full-screen RGB565LE image."""
    if not raw or len(raw) > MAX_SOURCE_BYTES:
        raise ValueError("照片文件需为 1 字节至 8 MiB")
    try:
        with Image.open(BytesIO(raw)) as source:
            if source.format not in FORMATS:
                raise ValueError("仅支持 JPEG、PNG、WebP 照片")
            if getattr(source, "is_animated", False):
                raise ValueError("不支持动图，请上传单张照片")
            width, height = source.size
            if min(width, height) < MIN_SOURCE_SIDE or max(width, height) > MAX_SOURCE_SIDE:
                raise ValueError(f"照片边长需在 {MIN_SOURCE_SIDE}–{MAX_SOURCE_SIDE} 像素之间")
            image = ImageOps.exif_transpose(source).convert("RGB")
    except ValueError:
        raise
    except Exception as error:
        raise ValueError("无法读取照片，请使用有效的 JPEG、PNG 或 WebP 文件") from error
    # Center-crop to the round screen; never stretch faces.
    side = min(image.size)
    left = (image.width - side) // 2
    top = (image.height - side) // 2
    image = image.crop((left, top, left + side, top + side))
    image = image.resize((WIDTH, HEIGHT), Image.Resampling.LANCZOS)
    mask = Image.new("L", (WIDTH * 4, HEIGHT * 4), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, WIDTH * 4 - 1, HEIGHT * 4 - 1), fill=255)
    mask = mask.resize((WIDTH, HEIGHT), Image.Resampling.LANCZOS)
    image = Image.composite(image, Image.new("RGB", (WIDTH, HEIGHT), 0), mask)
    out = bytearray(PIXEL_BYTES)
    at = 0
    pixels = image.get_flattened_data() if hasattr(image, "get_flattened_data") else image.getdata()
    for r, g, b in pixels:
        value = ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)
        out[at] = value & 0xff
        out[at + 1] = value >> 8
        at += 2
    return bytes(out)


def prepare(path) -> tuple[bytes, int]:
    file = Path(path)
    try:
        raw = file.read_bytes()
    except OSError as error:
        raise ValueError(f"无法读取照片文件：{error}") from error
    data = decode(raw)
    return data, zlib.crc32(data) & 0xffffffff
