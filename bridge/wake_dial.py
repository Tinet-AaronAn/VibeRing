"""Convert a user font and icon to the fixed-size VWD1 wake dial masks."""
import base64
from pathlib import Path
import zlib

from PIL import Image, ImageDraw, ImageFont, ImageOps

from . import pairing


def prepare(font_path, icon_path):
    if Path(font_path).stat().st_size > 32 * 1024 * 1024 or Path(icon_path).stat().st_size > 8 * 1024 * 1024:
        raise ValueError("字体不能超过 32 MiB，图标不能超过 8 MiB")
    font = ImageFont.truetype(str(font_path), 28)
    pixels = bytearray()
    for char in "0123456789:":
        cell = Image.new("L", (20, 32))
        left, top, right, bottom = font.getbbox(char)
        if right - left > 20 or bottom - top > 32:
            raise ValueError("数字过宽或过高，请选择较窄的字体")
        # Keep digits on a shared baseline, including the colon.
        ImageDraw.Draw(cell).text(((20 - left - right) // 2, 26), char, font=font, anchor="ls", fill=255)
        if not cell.getbbox():
            raise ValueError(f"无法渲染 {char}")
        pixels.extend(cell.tobytes())
    with Image.open(icon_path, formats=["PNG"]) as image:
        if image.is_animated or not 16 <= min(image.size) <= max(image.size) <= 2048:
            raise ValueError("图标须为边长 16–2048 像素的静态 PNG")
        icon = ImageOps.pad(image.convert("RGBA"), (32, 32), Image.Resampling.LANCZOS)
        mask = Image.new("L", (32, 32))
        mask.paste(icon.convert("L"), mask=icon.getchannel("A"))
        if mask.getextrema()[1] < 64:
            raise ValueError("图标过暗，请提供浅色图标")
        pixels.extend(mask.tobytes())
    result = bytearray(len(pixels) // 4)
    for i, value in enumerate(pixels):
        result[i // 4] |= (value >> 6) << (2 * (i % 4))
    return bytes(result)


def manage(port, files):
    data = prepare(*files) if files else None
    with pairing._serial(port) as device:
        status = pairing._status(device)
        if not status.get("extendedStorage") or not (status["configured"] or status.get("local")):
            raise ValueError("自定义唤醒表盘需要已初始化并启用 32 MiB 布局的微雪")
        if data is None:
            pairing.exchange(device, {"type": "photoDialClear"}, "photoDialCleared", 8)
            print("已移除唤醒时钟，照片保留。")
            return
        if not status.get("photo"):
            raise ValueError("请先设置唤醒照片")
        crc = zlib.crc32(data)
        request = dict(type="photoDial", data=base64.b64encode(data).decode("ascii"), crc32=crc)
        reply = pairing.exchange(device, request, "photoDialSaved", 8)
        if reply.get("crc32") != crc:
            raise ValueError("唤醒表盘校验失败")
        print("已设置唤醒时钟，校时后随照片显示北京时间。")
