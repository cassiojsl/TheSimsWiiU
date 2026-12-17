"""A PC icon in the style of the game's Buy Mode sub-sort icons (cpanel/Catalog/SubSortIcons/
Electronics: 36x36, four states across: normal, lit, pressed, disabled). Drawn once as a grey
drawing with a dark outline, at 8x, then shrunk; the states are the original icons' own colour
transforms, measured from the TV/phone icons.

usage: python pc_icon.py <work folder>
(the folder holds the game's electronics_buysubsortone..four.bmp.png; the results are written there)"""
import os, sys
from PIL import Image, ImageDraw, ImageFilter
D = os.path.join(sys.argv[1], '')
K = 8
N = 36
OUT = (50, 50, 82)        # the dark outline the originals keep in every state but disabled
FILL = 206                # their light fill's grey


def draw_pc():
    # two layers at 8x: the outline (dark), and the grey shading (L); alpha from both
    lum = Image.new('L', (N * K, N * K), 0)
    a_fill = Image.new('L', (N * K, N * K), 0)
    a_line = Image.new('L', (N * K, N * K), 0)
    a_shine = Image.new('L', (N * K, N * K), 0)
    dl, df, dfl = ImageDraw.Draw(lum), ImageDraw.Draw(a_fill), ImageDraw.Draw(a_line)
    shine_mask = ImageDraw.Draw(a_shine)
    lw = int(1.15 * K)   # outline width

    def P(pts):
        return [(x * K, y * K) for x, y in pts]

    def shape(pts, grey, line=True):
        dl.polygon(P(pts), fill=grey)
        df.polygon(P(pts), fill=255)
        if line:
            dfl.line(P(pts + pts[:1]), fill=255, width=lw, joint='curve')

    def line(pts, width=1.0):
        dfl.line(P(pts), fill=255, width=int(width * K), joint='curve')

    # the desktop case: front face and top, a little 3/4 (depth up and to the right, as the TV)
    shape([(5, 25), (28, 25), (31, 22), (8, 22)], 194)               # its top
    shape([(5, 25), (28, 25), (28, 30), (5, 30)], FILL)              # its front
    shape([(28, 25), (31, 22), (31, 27), (28, 30)], 176)             # its side
    line([(16.5, 27.3), (24.5, 27.3)], 0.9)                          # the floppy slot
    shape([(7.5, 26.6), (9.5, 26.6), (9.5, 28.4), (7.5, 28.4)], 120, line=False)   # the power button
    # the monitor: a CRT box on the case
    shape([(9, 21), (25, 21), (28, 18), (28, 6), (25, 4), (9, 4), (8, 5)], 194)    # its back and top seen
    shape([(8, 6), (24, 6), (24, 21), (8, 21)], FILL)                # the bezel, front
    shape([(24, 6), (28, 3.5), (28, 18), (24, 21)], 178)             # its side
    dfl.polygon(P([(10.6, 8.3), (21.4, 8.3), (21.4, 18.2), (10.6, 18.2)]), fill=255)   # the screen, dark
    shine = [(12.2, 9.8), (15.6, 9.8), (12.2, 13.2)]
    dl.polygon(P(shine), fill=FILL)                                  # the glass's shine, light on it
    df.polygon(P(shine), fill=255)
    shine_mask.polygon(P(shine), fill=255)
    # its stand
    shape([(13, 21), (19, 21), (20, 22.4), (12, 22.4)], 160)
    lum = lum.resize((N, N), Image.LANCZOS)
    a_fill = a_fill.resize((N, N), Image.LANCZOS)
    a_line = a_line.resize((N, N), Image.LANCZOS)
    a_shine = a_shine.resize((N, N), Image.LANCZOS)
    # the light shine sits on the dark screen: there the outline layer gives way
    a_line = Image.fromarray(__import__('numpy').clip(__import__('numpy').array(a_line, dtype=float) - __import__('numpy').array(a_shine, dtype=float), 0, 255).astype('uint8'))
    return lum, a_fill, a_line


def background():
    """The panel behind the originals: the phone icon's own background where the drawing isn't."""
    src = Image.open(D + 'electronics_buysubsortfour.bmp.png').convert('RGB')
    st = [src.crop((s * 36, 0, s * 36 + 36, 36)) for s in range(4)]
    bg = st[0].copy()
    px = bg.load()
    mask = [[len({s.getpixel((x, y)) for s in st}) > 1 or s_dark(st[0].getpixel((x, y))) for x in range(36)] for y in range(36)]
    for _ in range(40):   # fill the drawing's pixels from their neighbours
        for y in range(36):
            for x in range(36):
                if mask[y][x]:
                    ns = [px[x + dx, y + dy] for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))
                          if 0 <= x + dx < 36 and 0 <= y + dy < 36 and not mask[y + dy][x + dx]]
                    if ns:
                        px[x, y] = tuple(sum(c[i] for c in ns) // len(ns) for i in range(3))
                        mask[y][x] = False
    return bg


def s_dark(c):
    return c[0] < 70 and c[2] < 100 and abs(c[2] - c[0]) < 40


def state_colour(L, state):
    if state == 0:
        return (L, min(255, L + 4), min(255, L + 15))
    if state == 1:
        g = min(255, int(L * 1.235))
        return (max(0, (255 - g) // 20), g, min(255, g + 4))
    if state == 2:
        g = min(255, int(L * 1.235))
        return (g, g, min(255, g + 4))
    return (int(78 + 0.346 * (L - 50)), int(78 + 0.346 * (L - 50)), int(133 + 0.244 * (L - 50)))


def outline_colour(state):
    return OUT if state < 3 else (83, 83, 137)


def make(bg_for_state):
    lum, af, al = draw_pc()
    sheet = Image.new('RGBA', (N * 4, N), (0, 0, 0, 0))
    for s in range(4):
        bg = bg_for_state.copy().convert('RGBA') if bg_for_state else Image.new('RGBA', (N, N), (0, 0, 0, 0))
        px = bg.load()
        sil = [[max(af.getpixel((x, y)), al.getpixel((x, y))) / 255 for x in range(N)] for y in range(N)]
        for y in range(N):
            for x in range(N):
                a = sil[y - 1][x - 1] if x > 0 and y > 0 else 0
                if a > 0 and bg_for_state:
                    b = px[x, y]
                    px[x, y] = (int(b[0] * (1 - 0.45 * a)), int(b[1] * (1 - 0.45 * a)), int(b[2] * (1 - 0.35 * a)), b[3])
        for y in range(N):
            for x in range(N):
                a1, a2 = af.getpixel((x, y)) / 255, al.getpixel((x, y)) / 255
                if a1 <= 0 and a2 <= 0:
                    continue
                base = px[x, y]
                L = lum.getpixel((x, y))
                if a1 > 0:
                    L = int(L / a1) if a1 > 0.05 else L
                c = state_colour(min(255, L), s)
                # fill over the background, then the outline over that
                r = [base[i] * (1 - a1) + c[i] * a1 for i in range(3)]
                alpha = max(base[3] / 255, a1)
                o = outline_colour(s)
                r = [r[i] * (1 - a2) + o[i] * a2 for i in range(3)]
                alpha = max(alpha, a2)
                px[x, y] = (int(r[0]), int(r[1]), int(r[2]), int(alpha * 255))
        sheet.alpha_composite(bg, (s * N, 0))
    return sheet


if __name__ == '__main__':
    bg = background()
    on_panel = make(bg)
    on_panel.save(D + 'pc_subsort.png')
    clear = make(None)
    clear.save(D + 'pc_subsort_clear.png')
    # beside the game's own: phone, pinball(?), speaker, TV
    row = [Image.open(D + 'electronics_buysubsort%s.bmp.png' % n).convert('RGBA') for n in ('one', 'two', 'three', 'four')]
    row.append(on_panel)
    sheet = Image.new('RGBA', (144 + 8, (36 + 6) * 5), (40, 40, 40, 255))
    for i, im in enumerate(row):
        sheet.alpha_composite(im, (0, i * 42))
    sheet.resize((sheet.width * 4, sheet.height * 4), Image.NEAREST).save(D + 'pc_compare.png')
    print('ok')
