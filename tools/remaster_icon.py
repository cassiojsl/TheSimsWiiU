"""Turns an upscaled mode icon (a disc on a plain dark background, e.g. from an image
generator) into the engine's remastered pictures: the background cut away, the blue
put back to the game's navy, and the normal and pressed states as 32-bit BMPs.

usage: python remaster_icon.py <image> <out dir> <base name> [size] [--template <image>]
  base name: the game's file the icon replaces, e.g. "people" (live mode), "objects"
  (buy), "arch" (build), "options". Writes <base>_1.bmp to <base>_4.bmp: normal,
  highlighted (cyan), pressed (white pictogram, cyan rim) and disabled (faded). Copy them to ux0:data/TheSimsVita/ui on the Vita
  (build/engine-pc/ui on PC). They come from your own game's art: never share them.
  --template: take the disc and rim from this icon (a good one) and only the pictogram
  from <image>, scaled so the two blue discs match: every button then has the same rim.
"""
import math
import os
import statistics
import struct
import sys

from PIL import Image

NAVY = (0, 17, 151)
NORMAL_WHITE = (230, 230, 230)
PRESSED_WHITE = (255, 255, 255)
CYAN = (0, 255, 255)
FADED = (96, 107, 190)   # disabled


def write_bmp32(path, img):
    w, h = img.size
    px = img.load()
    rows = []
    for y in range(h - 1, -1, -1):   # bottom-up
        row = bytearray()
        for x in range(w):
            r, g, b, a = px[x, y]
            row += bytes((b, g, r, a))
        rows.append(bytes(row))
    data = b"".join(rows)
    header = struct.pack("<2sIHHI", b"BM", 14 + 40 + len(data), 0, 0, 14 + 40)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 32, 0, len(data), 2835, 2835, 0, 0)
    open(path, "wb").write(header + info + data)


def lum(c):
    return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]


def is_blue(c):
    return c[2] > 90 and c[2] > c[0] * 1.8 and c[2] > c[1] * 1.4 and lum(c) < 110


class Disc:
    """Where an icon's disc is: centre, outer radius, the inner blue disc's radius,
    and the brightness of its blue and its white."""

    def __init__(self, img):
        self.img = img
        self.px = img.load()
        w, h = img.size
        xs, ys = [], []
        for y in range(0, h, 2):
            for x in range(0, w, 2):
                if sum(self.px[x, y]) > 90:
                    xs.append(x)
                    ys.append(y)
        self.cx, self.cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
        self.radius = ((max(xs) - min(xs)) + (max(ys) - min(ys))) / 4 + 1
        # The blue disc's edge: along rays from outside in, the first blue pixel after
        # the light rim (some icons have a thin blue line round the outside too).
        edges = []
        for k in range(72):
            a = 2 * math.pi * k / 72
            seen_rim = False
            for step in range(int(self.radius), 0, -1):
                x, y = int(self.cx + step * math.cos(a)), int(self.cy + step * math.sin(a))
                if not (0 <= x < w and 0 <= y < h):
                    continue
                c = self.px[x, y]
                if lum(c) > 150:
                    seen_rim = True
                elif seen_rim and is_blue(c):
                    edges.append(step)
                    break
        self.inner = statistics.median(edges) if edges else self.radius * 0.86
        lums = sorted(lum(self.px[x, y]) for x, y in zip(xs, ys)
                      if math.hypot(x - self.cx, y - self.cy) < self.inner * 0.95)
        self.dark, self.light = lums[len(lums) // 10], lums[len(lums) * 9 // 10]

    def white(self, x, y):
        """0 (blue) to 1 (white) at image point (x, y)."""
        w, h = self.img.size
        if not (0 <= x < w - 1 and 0 <= y < h - 1):
            return 0.0
        # Bilinear: the pictogram is read at another scale.
        x0, y0 = int(x), int(y)
        fx, fy = x - x0, y - y0
        v = 0.0
        for dx, dy, wt in ((0, 0, (1 - fx) * (1 - fy)), (1, 0, fx * (1 - fy)), (0, 1, (1 - fx) * fy), (1, 1, fx * fy)):
            v += wt * lum(self.px[x0 + dx, y0 + dy])
        return max(0.0, min(1.0, (v - self.dark) / max(1.0, self.light - self.dark)))


def main():
    args = sys.argv[1:]
    template_path = None
    if "--template" in args:
        i = args.index("--template")
        template_path = args[i + 1]
        del args[i:i + 2]
    src, out_dir, base = args[0], args[1], args[2]
    size = int(args[3]) if len(args) > 3 else 256
    art = Disc(Image.open(src).convert("RGB"))
    frame = Disc(Image.open(template_path).convert("RGB")) if template_path else art
    w, h = frame.img.size
    scale = art.inner / frame.inner   # template pixels to source pixels, inside the blue
    if template_path:
        scale *= 1.12   # a borrowed pictogram a little smaller: a margin to the rim, as the game's
    os.makedirs(out_dir, exist_ok=True)
    # The game's four states: normal, highlighted (under the cursor), pressed (the mode in
    # use) and disabled, as (pictogram, rim) colours on the navy.
    looks = {1: (NORMAL_WHITE, NORMAL_WHITE), 2: (CYAN, CYAN), 3: (PRESSED_WHITE, CYAN), 4: (FADED, FADED)}
    for state, (figure, rim) in looks.items():
        out = Image.new("RGBA", (w, h))
        o = out.load()
        for y in range(h):
            for x in range(w):
                d = math.hypot(x - frame.cx, y - frame.cy)
                alpha = max(0.0, min(1.0, frame.radius - d))   # a soft edge one pixel wide
                if alpha <= 0:
                    continue
                sx, sy = art.cx + (x - frame.cx) * scale, art.cy + (y - frame.cy) * scale
                inside_art = math.hypot(sx - art.cx, sy - art.cy) < art.inner * 0.94
                if d > frame.inner - 1:   # the rim, from the template
                    t, hi = frame.white(x, y), rim
                elif template_path and not inside_art:
                    # Beyond the source's own blue disc (its rim would show as a second
                    # ring): plain navy, and the template's own edge of the disc, so every
                    # button's edge matches the template's.
                    t = frame.white(x, y) if d > frame.inner * 0.97 else 0.0
                    hi = rim
                else:                     # the pictogram, from the source's blue disc
                    t, hi = art.white(sx, sy), figure
                c = tuple(int(NAVY[i] + (hi[i] - NAVY[i]) * t + 0.5) for i in range(3))
                o[x, y] = c + (int(alpha * 255 + 0.5),)
        out = out.resize((size, size), Image.LANCZOS)
        path = os.path.join(out_dir, f"{base}_{state}.bmp")
        write_bmp32(path, out)
        out.save(os.path.join(out_dir, f"{base}_{state}_preview.png"))
        print("wrote", path)


if __name__ == "__main__":
    main()
