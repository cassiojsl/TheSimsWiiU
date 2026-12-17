# Makes the Vita's home screen art from the user's own install, into a folder the VPK
# build packs as sce_sys (build/, git-ignored: it is EA's art):
#   sce_sys/icon0.png                      the bubble: the game's desktop icon (Steam's, given
#                                          with --icon; else Sims.exe's own, 32 x 32)
#   sce_sys/pic0.png                       960 x 544: the background (below), else the start-up picture
#   sce_sys/livearea/contents/bg.png       840 x 500: the picture given with --bg (the blueprint
#                                          one), zoomed on --bg-zoom cx,cy,width; else the start-up picture
#   sce_sys/livearea/contents/startup.png  280 x 158: the start button: the picture given with
#                                          --gate (Steam's banner), else the start-up picture's logo
#   sce_sys/livearea/contents/template.xml
# The Vita wants 8-bit (palette) PNGs. Needs Pillow.
# usage: python make_livearea.py <game dir> <out dir> [--icon <file.ico or picture>] [--gate <picture>]
#                               [--bg <picture> [--bg-zoom cx,cy,width]] [--logo <png>]
#                               [--gate-from-bg [x,y]]
#   --logo: a picture with transparency (Steam's logo.png) put in the background's top left:
#   --logo-at x,y and --logo-width w place its solid part (below y 163 it must end left of the
#   start button, x 280).
#   --gate-from-bg: the start button is the part of the background it covers (x, y its top
#   left on the 840 x 500 background; the middle if not given), so it doesn't show as a picture
#   of its own: the whole background is seen.
#   Steam keeps the Legacy Collection's icon (the plumbob, 256 x 256) in
#   Steam/steam/games/<hash>.ico (f972f7624b8e98135c71fe4b04cd87cf22329ec9.ico here), and
#   its banner in Steam/appcache/librarycache/3314060/<hash>/library_header.jpg.
import io
import os
import struct
import sys

from PIL import Image


def exe_icons(path):
    """Every icon of an exe's resources (RT_GROUP_ICON 14 / RT_ICON 3), as PIL images."""
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    nsec = struct.unpack_from("<H", d, pe + 6)[0]
    opt = struct.unpack_from("<H", d, pe + 20)[0]
    sec = pe + 24 + opt
    rsrc_rva = rsrc_raw = None
    for i in range(nsec):
        s = sec + i * 40
        name = d[s:s + 8].rstrip(b"\0")
        vsize, rva, rsize, raw = struct.unpack_from("<IIII", d, s + 8)
        if name == b".rsrc":
            rsrc_rva, rsrc_raw = rva, raw
    if rsrc_rva is None:
        return []

    def entries(off):
        named, ids = struct.unpack_from("<HH", d, rsrc_raw + off + 12)
        for k in range(named + ids):
            name, target = struct.unpack_from("<II", d, rsrc_raw + off + 16 + k * 8)
            yield name, target

    def leaf(target):   # the first language's data
        while target & 0x80000000:
            target = next(entries(target & 0x7FFFFFFF))[1]
        rva, size = struct.unpack_from("<II", d, rsrc_raw + target)
        return d[rsrc_raw + rva - rsrc_rva:rsrc_raw + rva - rsrc_rva + size]

    types = dict(entries(0))
    if 3 not in types or 14 not in types:
        return []
    icons = {name: leaf(t) for name, t in entries(types[3] & 0x7FFFFFFF)}
    out = []
    for _, t in entries(types[14] & 0x7FFFFFFF):
        group = leaf(t)
        count = struct.unpack_from("<H", group, 4)[0]
        for k in range(count):
            w, h, colours, _, planes, bits, size, ident = struct.unpack_from("<BBBBHHIH", group, 6 + k * 14)
            data = icons.get(ident)
            if not data:
                continue
            ico = struct.pack("<HHH", 0, 1, 1) + struct.pack("<BBBBHHII", w, h, colours, 0, planes, bits, len(data), 22) + data
            try:
                img = Image.open(io.BytesIO(ico))
                img.load()
                out.append(img.convert("RGBA"))
            except Exception:
                pass
    return out


def palette_png(img, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    img.convert("RGB").quantize(256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG).save(path, optimize=True)


def cover(img, w, h):
    """Scaled to fill w x h, centred, the overflow cut."""
    s = max(w / img.width, h / img.height)
    big = img.resize((round(img.width * s), round(img.height * s)), Image.LANCZOS)
    x, y = (big.width - w) // 2, (big.height - h) // 2
    return big.crop((x, y, x + w, y + h))


def main():
    game, out = sys.argv[1], sys.argv[2]
    icon_file = sys.argv[sys.argv.index("--icon") + 1] if "--icon" in sys.argv else None
    gate_file = sys.argv[sys.argv.index("--gate") + 1] if "--gate" in sys.argv else None
    bg_file = sys.argv[sys.argv.index("--bg") + 1] if "--bg" in sys.argv else None
    bg_zoom = sys.argv[sys.argv.index("--bg-zoom") + 1] if "--bg-zoom" in sys.argv else None
    logo_file = sys.argv[sys.argv.index("--logo") + 1] if "--logo" in sys.argv else None
    logo_at = tuple(int(v) for v in sys.argv[sys.argv.index("--logo-at") + 1].split(",")) if "--logo-at" in sys.argv else (18, 14)
    logo_width = int(sys.argv[sys.argv.index("--logo-width") + 1]) if "--logo-width" in sys.argv else 230
    gate_at = None
    if "--gate-from-bg" in sys.argv:
        i = sys.argv.index("--gate-from-bg") + 1
        gate_at = (280, 171)   # the middle
        if i < len(sys.argv) and not sys.argv[i].startswith("--"):
            gate_at = tuple(int(v) for v in sys.argv[i].split(","))
    sce = os.path.join(out, "sce_sys")
    # The bubble (the Vita shows it in a circle): the icon given, at its biggest, else the exe's.
    icon = None
    if icon_file and icon_file.lower().endswith(".ico"):
        ico = Image.open(icon_file)
        ico.size = max(ico.info.get("sizes", [ico.size]))
        icon = ico.convert("RGBA")
    elif icon_file:   # a picture (the plumbob from the LiveArea's background)
        icon = Image.open(icon_file).convert("RGBA")
    else:
        icons = sorted(exe_icons(os.path.join(game, "Sims.exe")), key=lambda i: i.width)
        icon = icons[-1] if icons else None
    if icon:
        print("icon", icon.size)
        canvas = Image.new("RGBA", (128, 128), (255, 255, 255, 255))
        inner = icon.resize((128, 128), Image.LANCZOS if icon.width > 32 else Image.NEAREST)
        canvas.alpha_composite(inner, (0, 0))
        palette_png(canvas, os.path.join(sce, "icon0.png"))
    setup = Image.open(os.path.join(game, "UIGraphics", "Logos", "setup.bmp")).convert("RGB")
    bg = setup
    if bg_file:
        bg = Image.open(bg_file).convert("RGB")
        if bg_zoom:   # the part around (cx, cy), `width` wide, the LiveArea's shape
            cx, cy, w = (int(v) for v in bg_zoom.split(","))
            h = round(w * 500 / 840)
            bg = bg.crop((cx - w // 2, cy - h // 2, cx + w // 2, cy + h // 2))
    page = cover(bg, 840, 500)
    if logo_file:   # top left, a quarter of the width
        logo = Image.open(logo_file).convert("RGBA")
        # Placed and sized by what's solid: the file's faint glow reaches well past it, and would
        # count towards the gaps (the left one looked larger than the top).
        solid = logo.getchannel("A").point(lambda v: 255 if v > 128 else 0).getbbox()
        k = logo_width / (solid[2] - solid[0])
        logo = logo.resize((round(logo.width * k), round(logo.height * k)), Image.LANCZOS)
        page = page.convert("RGBA")
        spot = (logo_at[0] - round(solid[0] * k), logo_at[1] - round(solid[1] * k))
        page.paste(logo, spot, logo)
        page = page.convert("RGB")
    palette_png(cover(page, 960, 544), os.path.join(sce, "pic0.png"))
    live = os.path.join(sce, "livearea", "contents")
    palette_png(page, os.path.join(live, "bg.png"))
    # The start button: the logo's part of the start-up picture.
    if gate_at:
        gate = page.crop((gate_at[0], gate_at[1], gate_at[0] + 280, gate_at[1] + 158))
    else:
        gate = cover(Image.open(gate_file).convert("RGB") if gate_file else setup.crop((60, 90, 740, 500)), 280, 158)
    palette_png(gate, os.path.join(live, "startup.png"))
    open(os.path.join(live, "template.xml"), "w", newline="\n").write(
        """<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="11">
  <livearea-background>
    <image>bg.png</image>
  </livearea-background>
  <gate>
    <startup-image>startup.png</startup-image>
  </gate>
</livearea>
""")
    print("written to", sce)


main()
