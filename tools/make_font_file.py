"""Makes a font file the engine loads instead of its embedded font (ui/text.h): the
game's own interface font, Comic Sans MS, from your Windows copy. Microsoft's font:
the file is for your own Vita, never commit or share it.

usage: python tools/make_font_file.py <out file> [pixel size, default 15] [font, default
       C:/Windows/Fonts/comic.ttf]
Copy the file to ux0:data/TheSimsVita/ui/font.bin (build/engine-pc/ui/font.bin on PC).
"""
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

out = sys.argv[1]
size = int(sys.argv[2]) if len(sys.argv) > 2 else 15
path = sys.argv[3] if len(sys.argv) > 3 else "C:/Windows/Fonts/comic.ttf"

font = ImageFont.truetype(path, size)
ascent, descent = font.getmetrics()
codes = list(range(32, 127)) + list(range(160, 256))   # ASCII and Latin-1 (Windows-1252)
table, pixels = b"", b""
for code in codes:
    ch = bytes([code]).decode("cp1252", errors="replace")
    left, top, right, bottom = font.getbbox(ch)
    w, h = max(0, right - left), max(0, bottom - top)
    advance = int(round(font.getlength(ch)))
    offset = len(pixels)
    if w and h:
        img = Image.new("L", (w, h), 0)
        ImageDraw.Draw(img).text((-left, -top), ch, font=font, fill=255)
        pixels += img.tobytes()
    table += struct.pack("<BbbBBBI", code, left, top, w, h, min(advance, 255), offset)
data = b"TSFN" + struct.pack("<IiiI", 1, ascent, descent, len(codes)) + table + pixels
open(out, "wb").write(data)
print("wrote %s: %d glyphs, ascent %d, descent %d, %d bytes" % (out, len(codes), ascent, descent, len(data)))
