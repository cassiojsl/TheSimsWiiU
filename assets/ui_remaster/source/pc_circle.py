"""The Export button: the internet button's ring (nghui/inetbtn.bmp, 4 states of 39x52, the ring
x 5-34, y 5-34: centre 19.5, 19.5) with the PC icon (pc_icon.py) centred in it, and a mockup on
the Vita's own neighbourhood screen beside the Ad hoc Share button.

usage: python pc_circle.py <work folder> <Vita screenshot of the neighbourhood screen>
(the work folder holds nghui_inetbtn.bmp.png from the game and pc_icon.py's pc_subsort_clear.png)"""
import os, sys
from PIL import Image, ImageDraw
D = os.path.join(sys.argv[1], '')
SHOT = sys.argv[2]
inet = Image.open(D + 'nghui_inetbtn.bmp.png').convert('RGBA')
icon = Image.open(D + 'pc_subsort_clear.png').convert('RGBA')
CX, CY, R_IN = 19.5, 19.5, 13.1   # the ring's centre and the inside of its line


def key(im):
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]
            if r > 240 and g < 20 and b > 240:
                px[x, y] = (0, 0, 0, 0)
    return im


inet = key(inet)
W = inet.width // 4
K = 8
export = Image.new('RGBA', inet.size)
for s in range(4):
    st = inet.crop((s * W, 0, (s + 1) * W, inet.height))
    # the inside of the ring cleared to its own blue (sampled from inside, clear of the cable), smooth-edged
    inside = st.getpixel((27, 14))
    big = Image.new('L', (W * K, st.height * K), 0)
    ImageDraw.Draw(big).ellipse(((CX - R_IN) * K, (CY - R_IN) * K, (CX + R_IN) * K, (CY + R_IN) * K), fill=255)
    disc = Image.new('RGBA', st.size, inside[:3] + (255,))
    disc.putalpha(big.resize(st.size, Image.LANCZOS))
    st.alpha_composite(disc)
    src = (2, 1, 2, 3)[s]   # the neighbourhood buttons' icons: white, cyan lit, white pressed, dim
    ic = icon.crop((src * 36, 0, src * 36 + 36, 36))
    ic = ic.crop(ic.getbbox())
    # fit in the ring with the margin the cable icon keeps, centred on the ring's centre (sub-pixel)
    scale = 22.0 / max(ic.size)   # (the user: bigger, there's room)
    big_ic = ic.resize((ic.width * K, ic.height * K), Image.LANCZOS)
    w2, h2 = ic.width * scale, ic.height * scale
    layer = Image.new('RGBA', (W * K, st.height * K), (0, 0, 0, 0))
    big_ic = big_ic.resize((round(w2 * K), round(h2 * K)), Image.LANCZOS)
    layer.alpha_composite(big_ic, (round((CX + 0.5 - w2 / 2) * K), round((CY - h2 / 2) * K)))   # (+0.5: its light parts' middle on the ring's)
    st.alpha_composite(layer.resize(st.size, Image.LANCZOS))
    export.alpha_composite(st, (s * W, 0))
export.save(D + 'export_btn_pc.png')

# On the Vita's screen: where the internet button is drawn (found by its ring), the Export button
# just to its left at the same size and height.
shot = Image.open(SHOT).convert('RGBA')
ring = [(x, y) for y in range(0, 38) for x in range(900, 960) if min(shot.getpixel((x, y))[:3]) > 170]
rx0, rx1 = min(p[0] for p in ring), max(p[0] for p in ring)
ry0, ry1 = min(p[1] for p in ring), max(p[1] for p in ring)
scale = (rx1 - rx0 + 1) / 30.0
print('internet ring on screen', rx0, rx1, ry0, ry1, 'scale', round(scale, 3))
# the button exactly as the Vita draws the internet button (its pixels off the screen, ring and
# edge and all), only the inside of its ring replaced: the same size by construction
ccx_s, ccy_s = (rx0 + rx1) / 2 + 0.5, (ry0 + ry1) / 2 + 0.5
R_OUT = 17.5 * scale
box = (round(ccx_s - R_OUT), round(ccy_s - R_OUT), round(ccx_s + R_OUT), round(ccy_s + R_OUT))
piece = shot.crop(box)
pc_ = piece.size
inside_col = shot.getpixel((round(ccx_s + 7 * scale), round(ccy_s - 6 * scale)))
big = Image.new('L', (pc_[0] * K, pc_[1] * K), 0)
cxl, cyl = ccx_s - box[0], ccy_s - box[1]
ri = R_IN * scale
ImageDraw.Draw(big).ellipse(((cxl - ri) * K, (cyl - ri) * K, (cxl + ri) * K, (cyl + ri) * K), fill=255)
disc = Image.new('RGBA', pc_, inside_col[:3] + (255,))
disc.putalpha(big.resize(pc_, Image.LANCZOS))
piece.alpha_composite(disc)
ic = icon.crop((2 * 36, 0, 3 * 36, 36))
ic = ic.crop(ic.getbbox())
sc = 22.0 * scale / max(ic.size)
w2, h2 = ic.width * sc, ic.height * sc
layer = Image.new('RGBA', (pc_[0] * K, pc_[1] * K), (0, 0, 0, 0))
layer.alpha_composite(ic.resize((round(w2 * K), round(h2 * K)), Image.LANCZOS), (round((cxl + 0.5 * scale - w2 / 2) * K), round((cyl - h2 / 2) * K)))
piece.alpha_composite(layer.resize(pc_, Image.LANCZOS))
mask = Image.new('L', pc_, 0)
ImageDraw.Draw(mask).ellipse((cxl - R_OUT, cyl - R_OUT, cxl + R_OUT, cyl + R_OUT), fill=255)
gap = 8
dx = -(rx1 - rx0 + 1) - gap
out = shot.copy()
clip = Image.new('RGBA', pc_, (0, 0, 0, 0))
clip.paste(piece, (0, 0), mask)
out.alpha_composite(clip, (box[0] + dx, box[1]))
out.save(D + 'export_on_bar.png')
out.crop((700, 0, 960, 60)).resize((1040, 240), Image.NEAREST).save(D + 'export_on_bar_zoom.png')

# the bar of states for the page: the original's two neighbours and the four states
bar = Image.new('RGBA', (300, 60), (0, 0, 0, 0))
x = 0
for s in range(4):
    bar.alpha_composite(export.crop((s * W, 0, (s + 1) * W, 42)), (x, 4))
    x += W + 8
bar.save(D + 'export_states.png')
print('ok')
