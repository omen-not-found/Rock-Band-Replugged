"""ui/movie_screen.png, the scene the credits play in: an old CRT in a
blue-green painted wood (the grain kept under the colour), seen a little
from above and to the side so its top and right side show, standing on a
wooden table against the game's dark damask wallpaper. Silver scrollwork
around the screen, rabbit-ear antennas, and on the table: candles, a pair
of drumsticks, a VHS tape, a stack of record sleeves with a record leaning
on the wall. The screen is cut out (transparent); movie_screen.ini says
where. A stand-in to be redrawn by hand.

    draw_tv_scene.py WALLPAPER.png OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H = 1920, 1088
SS = 2
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
S, TX = 0.8, 960.0
TY = 935 - 1020 * S                      # the TV's feet stand on the table at y=935
XX, YY = (xx - TX) / S + TX, (yy - TY) / S


def G(x, y):
    return (TX + (x - TX) * S, TY + y * S)


def rr(x0, y0, x1, y1, r, X=XX, Y=YY):
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hx, hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    qx, qy = np.abs(X - cx) - hx, np.abs(Y - cy) - hy
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


def cov(d, soft=1.2):
    return np.clip(0.5 - d / soft, 0, 1)


def tv(d):                                # a TV-local distance, covered in screen pixels
    return cov(d * S)


def draw_mask(fn):
    im = Image.new('L', (W * SS, H * SS))
    fn(ImageDraw.Draw(im))
    return np.asarray(im.resize((W, H), Image.BOX), np.float32) / 255


def poly(pts):
    return draw_mask(lambda d: d.polygon([(x * SS, y * SS) for x, y in pts], fill=255))


def lines(segs):                          # [(x0, y0, x1, y1, width)]
    def f(d):
        for x0, y0, x1, y1, w in segs:
            d.line([(x0 * SS, y0 * SS), (x1 * SS, y1 * SS)], fill=255, width=max(1, int(w * SS)))
            r = w * SS / 2
            for x, y in ((x0, y0), (x1, y1)):
                d.ellipse([x * SS - r, y * SS - r, x * SS + r, y * SS + r], fill=255)
    return draw_mask(f)


def blur(m, r):
    return np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(r)), np.float32) / 255


rgb = np.zeros((H, W, 3), np.float32)


def paint(m, col):
    global rgb
    m = m[..., None]
    rgb = rgb * (1 - m) + np.asarray(col, np.float32) * m


def shade(m, k):
    global rgb
    rgb = rgb * (1 - m[..., None] * k)


# ---- The wall: the game's damask, teal, lit from above.
tile = np.asarray(Image.open(sys.argv[1]).convert('RGB').crop((140, 300, 520, 700)), np.float32).mean(axis=2)
tile = np.concatenate([tile, tile[:, ::-1]], 1); tile = np.concatenate([tile, tile[::-1]], 0)   # mirrored, so it tiles
wp = np.tile(tile, (H // tile.shape[0] + 1, W // tile.shape[1] + 1))[:H, :W]
wp = np.clip(wp / max(np.percentile(wp, 99.5), 1), 0, 1)
rgb[:] = np.array([6, 13, 16], np.float32) + wp[..., None] ** 1.4 * np.array([18, 46, 50], np.float32)
lamp = 0.45 + 0.75 * np.exp(-((xx - 960) / 1000) ** 2 - ((yy - 150) / 650) ** 2)
rgb *= lamp[..., None]

# ---- The table.
TB = 905.0
t = np.clip((yy - TB) / (H - TB), 0, 1)
u = 960 + (xx - 960) / (1 + 0.9 * t)
d = np.minimum(u % 150, 150 - u % 150)
grain = np.sin(u * 0.7 + 2.5 * np.sin(yy * 0.03 + u * 0.013)) * 0.5 + 0.5
wood = np.stack([62 + 26 * grain, 34 + 14 * grain, 24 + 8 * grain], -1) * (0.65 + 0.45 * t)[..., None]
wood *= (1 - 0.6 * np.clip(1 - d / 2.2, 0, 1))[..., None]
top = cov(TB - yy)
paint(top, wood)
paint(cov(np.abs(yy - TB - 2) - 2), [96, 66, 48])                     # the table's back edge catches light
shade((yy < TB) * np.exp(-(TB - yy) / 30), 0.55)                       # the wall darkens where it meets it
shade(top * np.exp(-(((xx - 1000) / 640) ** 4) - ((yy - 950) / 38) ** 2), 0.8)   # the TV's shadow

# ---- A framed poster and the leaning record, behind everything.
paint(cov(rr(70, 250, 330, 620, 6, xx, yy)), [18, 14, 12])
paint(cov(rr(88, 268, 312, 602, 3, xx, yy)), [92, 26, 30])
def star_pts(cx, cy, r):
    return [(cx + (r if i % 2 == 0 else r * 0.42) * np.sin(i * np.pi / 5), cy - (r if i % 2 == 0 else r * 0.42) * np.cos(i * np.pi / 5)) for i in range(10)]
paint(poly(star_pts(200, 410, 82)), [200, 202, 206])
for k in range(3):
    paint(cov(rr(110, 520 + k * 22, 290 - k * 50, 530 + k * 22, 4, xx, yy)), [210, 190, 160])
rec = np.hypot(xx - 1760, yy - 815)
paint(cov(rec - 135), [14, 14, 16])
rgb += (cov(rec - 133) * (np.sin(rec * 1.4) * 0.5 + 0.5) * 7 * (rec > 45))[..., None]
rgb += (cov(rec - 133) * np.clip(np.cos(np.arctan2(yy - 815, xx - 1760) * 2 + 0.6), 0, 1) ** 6 * 38)[..., None]
paint(cov(rec - 44), [170, 34, 40]); paint(cov(rec - 5), [10, 10, 10])

# ---- The TV, in its own coordinates (S times smaller on screen).
g = np.sin(YY * 0.09 + 3.0 * np.sin(XX * 0.004 + YY * 0.01)) * 0.5 + 0.5
g = g * 0.6 + 0.4 * (np.sin(YY * 0.31 + XX * 0.002) * 0.5 + 0.5)
teal = np.stack([22 + 20 * g, 82 + 38 * g, 80 + 36 * g], -1)
# The right side, then the top: the box seen a little from above and the right.
DX, DY = 62, -48
paint(poly([G(1612, 150), G(1620 + DX, 120 + DY), G(1620 + DX, 970 + DY), G(1612, 975)]), teal * 0.5)
paint(poly([G(330, 122), G(1610, 122), G(1610 + DX, 122 + DY), G(330 + DX, 122 + DY)]), teal * 1.3)
paint(cov(np.abs(YY - 122 - DY * (XX - 330) / 9e9) * S - 1) * 0, [0, 0, 0])
for fx in (420, 1440):
    paint(tv(rr(fx, 975, fx + 64, 1020, 10)), [16, 18, 18])
body = rr(300, 120, 1620, 990, 46)
paint(tv(body), teal * np.clip(1.12 - (YY - 120) / 1000, 0.7, 1.12)[..., None])
rgb += (tv(body) * np.clip(1 - np.abs(body + 6) / 6, 0, 1) * 34)[..., None]
panel = rr(338, 150, 1342, 770, 40)
paint(tv(panel), [24, 28, 30])
silver_v = np.clip(1.25 - (yy - 200) / 700, 0.6, 1.25)[..., None] * np.array([168, 174, 180], np.float32)
trim = tv(np.abs(panel + 4) - 2.5)
paint(trim, silver_v)
hole = rr(410, 210, 1270, 712, 54)
ring = np.clip(1 - np.abs(hole - 10) / 10, 0, 1) * (1 - tv(hole))
shade(ring, 0.6)


# Silver scrollwork: a curl at each corner of the screen, tails along the bezel.
def curl(cx, cy, R, a0, sgn, tail):
    segs, th, prev = [], 0.0, None
    while th < 2 * np.pi * 1.5:
        r = R * np.exp(-0.28 * th)
        p = G(cx + r * np.cos(a0 + sgn * th), cy + r * np.sin(a0 + sgn * th))
        w = (12 - 7 * th / (3 * np.pi)) * S
        if prev: segs.append((*prev, *p, w))
        prev, th = p, th + 0.08
    sx, sy = G(cx + R * np.cos(a0), cy + R * np.sin(a0))
    ex, ey = G(*tail)
    segs.append((sx, sy, ex, ey, 10 * S))
    return segs


segs = []
for sxn, syn in ((1, 1), (-1, 1), (1, -1), (-1, -1)):
    cx = 840 - sxn * 466; cy = 461 - syn * 283                    # near each corner of the bezel
    segs += curl(cx, cy, 27, np.pi / 2 * (1 + syn) + (0 if sxn > 0 else 0), sxn * syn, (cx, cy + syn * 150))
    segs += curl(cx + sxn * 40, cy - syn * 2, 21, np.pi * (1 - sxn) / 2 + np.pi, -sxn * syn, (cx + sxn * 220, cy - syn * 22))
m = lines(segs) * (1 - tv(hole - 4))
paint(blur(np.clip(m * 3, 0, 1), 1.6) * (1 - tv(hole - 4)), [6, 8, 9])
paint(m, silver_v)
# A silver star badge under the screen.
paint(poly(star_pts(*G(840, 742), 16)), silver_v * 1.1)
paint(tv(rr(870, 736, 1040, 748, 5)), silver_v * 0.8)
# The side panel: chrome knobs and a grille.
paint(tv(rr(1370, 170, 1585, 945, 22)), [20, 24, 25])
paint(tv(np.abs(rr(1370, 170, 1585, 945, 22) + 3) - 2), silver_v * 0.8)
for ky in (300, 480):
    k = np.hypot(XX - 1477, YY - ky)
    paint(tv(k - 60), [10, 12, 12])
    ridges = np.sin(np.arctan2(YY - ky, XX - 1477) * 24) * 0.5 + 0.5
    paint(tv(k - 50), (np.stack([120 + 70 * ridges] * 3, -1) * np.clip(1.3 - (YY - ky + 50) / 100, 0.55, 1.3)[..., None]))
    paint(tv(np.hypot(XX - 1477, YY - (ky - 32)) - 6), [30, 30, 30])
for gy in range(620, 900, 22):
    paint(tv(rr(1400, gy, 1555, gy + 9, 4)), [6, 8, 8])
grille = rr(395, 790, 1290, 945, 14)
for gx in range(420, 1270, 26):
    paint(tv(rr(gx, 805, gx + 12, 930, 5)) * tv(grille), [8, 9, 9])
paint(tv(np.abs(grille) - 2.5), silver_v * 0.85)
# Rabbit ears.
bx, by = G(1010, 100)
paint(lines([(bx, by, 700, 16, 6), (bx, by, 1370, 34, 6)]), [190, 196, 202])
rgb += (lines([(bx - 2, by - 2, 700 - 2, 16 - 2, 2), (bx - 2, by - 2, 1370 - 2, 34 - 2, 2)]) * 50)[..., None]
for px, py in ((700, 16), (1370, 34)):
    b = np.hypot(xx - px, yy - py)
    paint(cov(b - 9), [200, 205, 210]); rgb += (cov(np.hypot(xx - px + 3, yy - py + 3) - 3) * 50)[..., None]
dome = np.hypot((xx - bx) / 50, (yy - by) / 22) - 1
paint(cov(dome * 22) * (yy < by + 6), [22, 24, 25])
rgb += (cov(np.hypot((xx - bx + 14) / 16, (yy - by + 10) / 6) - 1) * 40)[..., None]

# ---- On the table: drumsticks, a VHS tape, record sleeves, candles.
for (x0, y0, x1, y1) in ((440, 1062, 880, 1006), (470, 1082, 905, 1040)):
    sh = blur(lines([(x0 + 6, y0 + 10, x1 + 6, y1 + 10, 16)]), 5); shade(sh, 0.55)
    paint(lines([(x0, y0, x1, y1, 15)]), [196, 152, 98])
    paint(lines([(x0, y0 - 4, x1, y1 - 4, 4)]), [236, 204, 158])
    paint(cov(np.hypot((xx - x1) / 11, (yy - y1) / 8) - 1), [222, 186, 136])
for k, col in enumerate(([40, 96, 92], [150, 30, 34], [22, 22, 24], [214, 200, 170])):
    o = -k * 10
    paint(poly([(1568, 978 + o), (1888, 978 + o), (1888, 987 + o), (1568, 987 + o)]), np.array(col) * 0.55)
    paint(poly([(1590, 940 + o), (1862, 940 + o), (1888, 978 + o), (1568, 978 + o)]), col)
paint(cov(np.hypot((xx - 1728) / 92, (yy - 919) / 13) - 1), [12, 12, 14])
paint(cov(np.hypot((xx - 1728) / 28, (yy - 919) / 4) - 1), [190, 160, 60])
shade(blur(poly([(1268, 1032), (1560, 1020), (1590, 1078), (1278, 1088)]), 6), 0.6)
paint(poly([(1262, 1022), (1550, 1010), (1572, 1062), (1272, 1077)]), [20, 20, 22])
paint(poly([(1272, 1077), (1572, 1062), (1572, 1078), (1272, 1088)]), [10, 10, 11])
paint(poly([(1300, 1026), (1520, 1017), (1532, 1046), (1308, 1056)]), [226, 220, 204])
for k in range(3):
    paint(lines([(1325, 1034 + k * 7.5, 1480 - k * 40, 1028 + k * 7.5, 2.2)]), [150, 30, 34] if k == 0 else [70, 70, 74])
flames = []
for cx, base, h, w in sorted(((112, 990, 240, 58), (300, 1000, 100, 54), (210, 1018, 158, 62)), key=lambda c: c[1]):
    shade(blur(cov(np.hypot((xx - cx - 14) / (w * 0.9), (yy - base - 4) / 10) - 1), 5), 0.6)
    paint(cov(np.hypot((xx - cx) / (w * 0.85), (yy - base - 2) / 11) - 1), [30, 26, 24])
    tp = base - h
    cyl = np.clip(np.cos((xx - cx) / (w / 2) * 1.25), 0, 1)
    wax = np.stack([150 + 85 * cyl, 128 + 80 * cyl, 100 + 72 * cyl], -1)
    side = cov(np.abs(xx - cx) - w / 2) * (yy >= tp) * np.maximum((yy <= base), cov((np.hypot((xx - cx) / (w / 2), (yy - base) / 8) - 1) * 8))
    paint(side, wax)
    paint(cov(np.hypot((xx - cx) / (w / 2), (yy - tp) / 8) - 1), [236, 222, 196])
    for dxk, dl in ((-0.25, 0.35), (0.18, 0.2), (0.38, 0.5)):
        paint(lines([(cx + dxk * w, tp, cx + dxk * w, tp + dl * h * 0.6, 7)]) * side, [238, 226, 200])
    paint(lines([(cx, tp - 2, cx + 1, tp - 14, 2.5)]), [20, 18, 16])
    fy = tp - 34
    fl = np.hypot((xx - cx) / 10, (yy - fy) / np.where(yy < fy, 24, 11)) - 1
    paint(cov(fl * 10), [255, 160, 50]); paint(cov((fl + 0.45) * 10), [255, 236, 170])
    flames.append((cx, fy))
glow = sum(np.exp(-((xx - fx) ** 2 + (yy - fy) ** 2) / (2 * 230 ** 2)) for fx, fy in flames)
rgb += glow[..., None] * np.array([70, 38, 12], np.float32)

# ---- The grade, then the screen.
v = ((xx - 960) / 1150) ** 2 + ((yy - 520) / 820) ** 2
rgb *= np.clip(1.05 - 0.55 * v, 0.35, 1.05)[..., None]
alpha = np.ones((H, W), np.float32)
hm = tv(hole)
alpha *= 1 - hm
inner = np.clip(1 + hole / 22, 0, 1) * hm
glare = np.clip(1 - np.hypot((XX - 640) / 520, (YY - 300) / 230), 0, 1) ** 2 * 0.10 * hm
sh = inner ** 1.5 * 0.85
alpha = np.maximum(alpha, np.maximum(sh, glare))
rgb = np.where(hm[..., None] > 0, np.where((glare > sh)[..., None], [235, 240, 245], [0, 0, 0]), rgb)
out = sys.argv[2]
os.makedirs(out, exist_ok=True)
Image.fromarray(np.dstack([np.clip(rgb, 0, 255), alpha * 255]).astype(np.uint8), 'RGBA').save(os.path.join(out, 'movie_screen.png'))
x0, y0 = G(404, 204); x1, y1 = G(1276, 718)
with open(os.path.join(out, 'movie_screen.ini'), 'w', newline='\n') as f:
    f.write('; where the movie goes on movie_screen.png, in its pixels: left, top, right, bottom\n')
    f.write(f'screen = {round(x0)}, {round(y0)}, {round(x1)}, {round(y1)}\n')
print('wrote', out, round(x0), round(y0), round(x1), round(y1))
