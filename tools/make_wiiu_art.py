# Makes the Wii U's home menu art from the user's own install, into a folder the WUHB build
# packs (build/, git-ignored: it is EA's art):
#   icon.png        128 x 128: the start-up picture's logo
#   tv_splash.png   1280 x 720: the start-up picture, covering it
#   drc_splash.png  854 x 480: the same for the GamePad
# The start-up picture is UIGraphics/UIGraphics.far's Other\setup.bmp (800 x 600).
# usage: python make_wiiu_art.py <game dir> <out dir>
# then: cmake -DTS_WIIU_ART=<out dir> ... (engine/CMakeLists.txt)
import io
import os
import struct
import sys

from PIL import Image, ImageFilter


def far_file(path, wanted):
    """A file of a FAR (version 1) archive, by its name (case ignored)."""
    d = open(path, "rb").read()
    if d[:8] != b"FAR!byAZ":
        raise SystemExit(path + ": not a FAR archive")
    version, manifest = struct.unpack_from("<II", d, 8)
    if version != 1:
        raise SystemExit(path + ": FAR version %d" % version)
    count = struct.unpack_from("<I", d, manifest)[0]
    p = manifest + 4
    for _ in range(count):
        size, _size2, offset, name_len = struct.unpack_from("<IIII", d, p)
        p += 16
        name = d[p:p + name_len].decode("latin1")
        p += name_len
        if name.lower() == wanted.lower():
            return d[offset:offset + size]
    raise SystemExit(path + ": no " + wanted)


def splash(picture, w, h):
    """The picture covering w x h, cut evenly top and bottom (the logo, in the middle, stays whole)."""
    s = max(w / picture.width, h / picture.height)
    big = picture.resize((round(picture.width * s), round(picture.height * s)), Image.LANCZOS)
    x, y = (big.width - w) // 2, (big.height - h) // 2
    return big.crop((x, y, x + w, y + h))


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__ or "usage: python make_wiiu_art.py <game dir> <out dir>")
    game, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    setup = Image.open(io.BytesIO(far_file(os.path.join(game, "UIGraphics", "UIGraphics.far"), "Other\\setup.bmp"))).convert("RGB")
    # The icon: the brushed metal inside the picture's bevel, and the whole logo on it.
    icon = setup.crop((20, 500, 240, 585)).resize((128, 128), Image.LANCZOS)   # (a corner with no logo)
    logo = setup.crop((98, 100, 710, 485))
    logo = logo.resize((122, round(122 * logo.height / logo.width)), Image.LANCZOS)
    # Only the logo's own pixels (white, red, its dark shadow), not the metal around it.
    def is_logo(px):
        r, g, b = px
        return r - b > 40 or min(r, g, b) > 205 or max(r, g, b) < 80
    mask = Image.new("L", logo.size)
    px = logo.load()
    mask.putdata([255 if is_logo(px[x, y]) else 0 for y in range(logo.height) for x in range(logo.width)])
    mask = mask.filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(0.8))
    icon.paste(logo, (3, (128 - logo.height) // 2), mask)
    icon.save(os.path.join(out, "icon.png"))
    splash(setup, 1280, 720).save(os.path.join(out, "tv_splash.png"))
    splash(setup, 854, 480).save(os.path.join(out, "drc_splash.png"))
    print("wrote icon.png, tv_splash.png, drc_splash.png in " + out)


main()
