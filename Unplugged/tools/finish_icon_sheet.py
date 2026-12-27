"""Finishes ØMEN's edited icon sheet (00000000ee45d2846bce2536): every round
icon gets a perfect, sharp edge and ring; the three arrows, the three stars and
the yellow icon's sparkle are drawn as clean geometry. Everything else is
ØMEN's. Positions are in the game's 128-pixel sheet units.

    finish_icon_sheet.py ART_SHEET.png OUT.png
"""
import sys
import numpy as np, cv2
from PIL import Image

src, out = sys.argv[1], sys.argv[2]
art = np.asarray(Image.open(src).convert('RGBA'), np.float32) / 255
N = art.shape[0]
Z = 32                       # work scale: 128 units -> 4096 px
W = 128 * Z
up = cv2.resize(art, (W, W), interpolation=cv2.INTER_LINEAR)
rgb = up[..., :3].copy(); al = up[..., 3].copy()
yy, xx = np.mgrid[0:W, 0:W].astype(np.float32)
WHITE = np.array([0.97, 0.97, 0.97]); BLACK = np.zeros(3)

def P(pts): return (np.asarray(pts) * Z * 16).astype(np.int32)  # 4 bits of subpixel
def fill(pts):
    m = np.zeros((W, W), np.uint8)
    cv2.fillPoly(m, [P(pts)], 1, cv2.LINE_8, shift=4)
    return m.astype(bool)
def put(mask, colour, alpha=1.0):
    rgb[mask] = colour; al[mask] = np.maximum(al[mask], alpha)
def radius(cx, cy): return np.hypot(xx + 0.5 - cx * Z, yy + 0.5 - cy * Z) / Z

# --- the round icons: (centre x, centre y, radius, kind)
# ring: black disc, white band 0.815-0.925, black rim; keep: ØMEN's inside
STD = 9.74
round_icons = []
# measured on the sheet: a few sit a fraction of a pixel off the grid
round_icons += [(10.91, 33.77, 9.74, 'ring'), (31.91, 33.77, 9.74, 'ring'), (53.09, 33.81, 9.60, 'ring'),
                (73.93, 33.79, 9.65, 'ring'), (94.91, 33.77, 9.74, 'ring'), (115.91, 33.77, 9.74, 'ring'),
                (10.91, 54.78, 9.74, 'ring'), (31.91, 54.78, 9.74, 'ring'), (53.07, 54.71, 9.64, 'ring'),
                (73.94, 54.72, 9.64, 'ring'), (94.91, 54.78, 9.74, 'ring'), (115.91, 54.78, 9.74, 'ring')]
round_icons += [(76.69, 10.76, STD, 'ring'), (97.91, 10.77, STD, 'ring'),          # locks
                (10.91, 75.78, STD, 'ring'),                                        # plane
                (32.03, 76.02, 10.03, 'record'), (53.08, 76.04, 10.03, 'record'), (74.03, 76.04, 10.03, 'record'),  # records
                (95.07, 76.05, 9.75, 'gold_star'), (115.98, 75.97, STD, 'white_star'),
                (11.09, 96.81, STD, 'arrow_fill'), (32.10, 96.82, STD, 'arrow_line'),
                (34.18, 12.73, 9.65, 'yellow'), (11.96, 12.05, 8.95, 'ball')]

def arrow(cx, cy, R):
    """Points down-right: a square-ended shaft and a right-angled head."""
    d = np.array([1, 1]) / np.sqrt(2); n = np.array([1, -1]) / np.sqrt(2)
    loc = [(-0.70, -0.19), (0.18, -0.19), (0.18, -0.53), (0.71, 0), (0.18, 0.53), (0.18, 0.19), (-0.70, 0.19)]
    return [(cx + R * (t * d[0] + s * n[0]), cy + R * (t * d[1] + s * n[1])) for t, s in loc]
def outline(pts, width):
    m = fill(pts).astype(np.uint8)
    k = int(round(width * Z)) * 2 + 1
    inner = cv2.erode(m, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k, k)))
    return (m > 0) & (inner == 0)
def star(cx, cy, outer, inner_ratio=0.40, rot=0.0):
    pts = []
    for i in range(10):
        a = np.radians(-90 + rot + 36 * i)
        rr = outer if i % 2 == 0 else outer * inner_ratio
        pts.append((cx + rr * np.cos(a), cy + rr * np.sin(a)))
    return pts

for cx, cy, R, kind in round_icons:
    r = radius(cx, cy)
    disc = r <= R
    keep_in = r < (0.785 if kind == 'record' else 0.80) * R
    region = r <= R + (1.6 if kind == 'ball' else 0.9)   # this icon's area, its old soft edge included
    # clear the old edge, then lay the icon back with a sharp one
    old_rgb, old_al = rgb.copy(), al.copy()
    sel = region & ~keep_in
    rgb[sel] = 0; al[sel] = 0
    if kind in ('ball',):
        put(disc, BLACK)
        rgb[disc] = old_rgb[disc]
        continue
    put(disc, BLACK)
    if kind == 'yellow':
        Y = np.array([1.0, 0.92, 0.0])
        rgb[keep_in] = 0
        put(disc & (r >= 0.80 * R) & (r < 0.95 * R), Y)
        put(outline(arrow(cx, cy, R * 0.92), 0.85) & (r < 0.80 * R), Y)
        continue
    if kind == 'gold_star':
        # the old disc, blurred to a soft gold ground under the new star
        dm = disc.astype(np.float32)
        sig = 1.3 * Z
        soft = cv2.GaussianBlur(old_rgb * dm[..., None], (0, 0), sig) / np.clip(cv2.GaussianBlur(dm, (0, 0), sig), 1e-4, None)[..., None]
        rgb[disc] = soft[disc]
        rgb[disc & (r >= 0.93 * R)] = 0      # a thin black outline round the disc
        continue
    rgb[keep_in] = old_rgb[keep_in]           # ØMEN's drawing inside the ring
    put(disc & (r >= 0.815 * R) & (r < 0.925 * R), WHITE)
    if kind in ('white_star', 'arrow_fill', 'arrow_line'):
        rgb[keep_in] = 0
    if kind == 'white_star':
        put(fill(star(cx, cy - 0.35, 7.45, 0.39)), WHITE)
    if kind == 'arrow_fill':
        put(fill(arrow(cx, cy, R)) & (r < 0.86 * R), WHITE)
    if kind == 'arrow_line':
        put(outline(arrow(cx, cy, R), 0.85) & (r < 0.86 * R), WHITE)

# --- the gold star: faceted, each arm a light and a dark half, dark outline
cx, cy, R = 95.07, 76.05, 9.75
pts = star(cx, cy + 0.3, 9.55, 0.42, rot=0)
LIGHT, DARK, EDGE = np.array([1.0, 0.86, 0.32]), np.array([0.86, 0.55, 0.06]), np.array([0.06, 0.04, 0.01])
starmask = fill(pts)
ol = outline(pts, 0.55) | (starmask & ~fill(pts))
put(starmask & (radius(cx, cy) < 0.93 * R), EDGE)
inset = cv2.erode(starmask.astype(np.uint8), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (int(0.55 * Z) * 2 + 1,) * 2)) > 0
c0 = (cx, cy + 0.25)
for i in range(10):
    tri = [c0, pts[i], pts[(i + 1) % 10]]
    lit = (i % 2 == 0)       # the half of each arm on its clockwise side catches the light
    put(fill(tri) & inset & (radius(cx, cy) < 0.93 * R), LIGHT if lit else DARK)

# --- the star on the star-and-bars icon
sx, sy, sr = 115.85, 8.3, 5.6
rs = radius(sx, sy)
put(rs < sr, BLACK)                                  # its black disc, ØMEN's star off it
put((rs >= sr) & (rs < sr + 1.05), WHITE)            # its own full white ring
put(fill(star(sx, sy + 0.15, 4.55, 0.40)), WHITE)

# --- the yellow icon's sparkle, top right, over the ring
cx, cy, R = 34.18, 12.73, 9.65
spx, spy = cx + 0.70 * R, cy - 0.70 * R
rr = radius(spx, spy)
ang = np.arctan2(yy + 0.5 - spy * Z, xx + 0.5 - spx * Z)
rays = np.zeros((W, W), np.float32)
for k, (length, width) in enumerate(((4.6, 0.55), (2.6, 0.38))):   # long cross, short diagonals
    for j in range(4):
        a = np.radians(90 * j + 45 * k)
        along = (xx + 0.5 - spx * Z) * np.cos(a) + (yy + 0.5 - spy * Z) * np.sin(a)
        across = np.abs(-(xx + 0.5 - spx * Z) * np.sin(a) + (yy + 0.5 - spy * Z) * np.cos(a))
        t = along / (length * Z)
        rays = np.maximum(rays, ((t > 0) & (t < 1) & (across < width * Z * (1 - t))).astype(np.float32))
core = (rr < 0.9).astype(np.float32)
spark = np.maximum(rays, core)
glow = np.clip(cv2.GaussianBlur(spark, (0, 0), 0.9 * Z) * 1.4, 0, 1) * 0.55
col = np.array([1.0, 0.95, 0.35]); hot = np.array([1.0, 1.0, 0.88])
ga = np.maximum(glow, spark)
new_rgb = (col * glow[..., None] * (1 - spark[..., None]) + hot * spark[..., None])
mix = ga[..., None]
rgb = rgb * al[..., None] * (1 - mix) + new_rgb       # premultiplied over
al = al * (1 - ga) + ga
rgb = rgb / np.clip(al[..., None], 1e-4, 1)

# --- reduce to ØMEN's size, premultiplied
pm = np.dstack([rgb * al[..., None], al])
pm = cv2.resize(pm, (N, N), interpolation=cv2.INTER_AREA)
a = pm[..., 3:]
res = np.dstack([pm[..., :3] / np.clip(a, 1e-4, 1), a])
Image.fromarray((np.clip(res, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA').save(out)
print('ok')
