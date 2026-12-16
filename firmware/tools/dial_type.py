# /// script
# requires-python = ">=3.11"
# dependencies = ["fonttools[woff]", "pillow==13.0.0"]
# ///
"""Build antialiased M5GFX VLW subsets; normal builds use the checked-in assets."""
import base64
import hashlib
from io import BytesIO
from pathlib import Path
import re
import struct
import tarfile

from fontTools.ttLib import TTFont
from PIL import ImageFont

root = Path(__file__).resolve().parents[1]
assets = root / "assets"
assets.mkdir(exist_ok=True)
bundle = root / ".build/fontsource-noto-sans-sc-5.3.2.tgz"
expected = "xtDKISO6CeW/gY7TlhAl6DGonszf4cxSqUyqeEOev+JjnKyJBVvnGq9ldXCyypcO3np86qI48Y8EYSwQ++sj2w=="
if hashlib.sha512(bundle.read_bytes()).digest() != base64.b64decode(expected):
    raise ValueError("Unexpected font archive")

chars = set(range(32, 127))
for source in ("src/main.cpp", "src/dial.cpp", "src/dictation.cpp", "include/connection.h",
               "../bridge/desk.py", "../bridge/hook.py", "../bridge/server.py", "../bridge/voice.py"):
    chars.update(ord(ch) for ch in (root / source).read_text() if 127 < ord(ch) <= 0xffff)
chars.update(map(ord, "项目拍板就绪正在暂停详情更新最近操作需要成功测试启用关闭中止网络工作异常"
                      "导入系统构建发布前后端服务优化接口设计重构调试修复验证检查参数分析代码部署开发应用数据报表"))


def build(archive, size, weight, name):
    glyphs = {}
    for member in archive.getmembers():
        if not re.fullmatch(rf"package/files/noto-sans-sc-\d+-{weight}-normal.woff2", member.name):
            continue
        tt = TTFont(BytesIO(archive.extractfile(member).read()))
        subset = chars.intersection(tt.getBestCmap()) - glyphs.keys()
        if not subset:
            continue
        tt.flavor = None
        data = BytesIO()
        tt.save(data)
        font = ImageFont.truetype(BytesIO(data.getvalue()), size)
        for code in subset:
            char = chr(code)
            mask, (x, y) = font.getmask2(char, mode="L", anchor="ls")
            w, h = mask.size
            glyphs[code] = (struct.pack(">7i", code, h, w, round(font.getlength(char)), -y, x, 0),
                            bytes(mask))
    if chars - glyphs.keys():
        raise ValueError("Missing: " + "".join(map(chr, chars - glyphs.keys())))
    header = struct.pack(">6i", len(glyphs), 11, size, 0, round(.87*size), round(.17*size))
    payload = b"".join(glyphs[c][part] for part in (0, 1) for c in sorted(glyphs))
    (assets / f"{name}.vlw").write_bytes(header + payload)
    print(name, len(glyphs), "glyphs,", len(payload) + len(header), "bytes")


with tarfile.open(bundle) as archive:
    (assets / "OFL.txt").write_bytes(archive.extractfile("package/LICENSE").read())
    build(archive, 17, 500, "caption")
    build(archive, 24, 500, "body")
    build(archive, 38, 600, "title")
