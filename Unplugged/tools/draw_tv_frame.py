"""A placeholder for ui/movie_screen.png, the old TV the credits play on:
1920x1088, a wooden CRT set on black, its screen cut out (transparent) with
a soft inner shadow and a faint glass glare, two knobs and a speaker grille.
Writes movie_screen.png and movie_screen.ini (where the movie goes).
Meant to be redrawn by hand; keep the screen's cut-out where the ini says.

    draw_tv_frame.py OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image, ImageFilter

out = sys.argv[1]
W, H = 1920, 1088
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)


def rrect(x0, y0, x1, y1, r):
    """Signed distance to a rounded rectangle (negative inside)."""
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hx, hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    qx, qy = np.abs(xx - cx) - hx, np.abs(yy - cy) - hy
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


def cover(d, soft=1.2):
    return np.clip(0.5 - d / soft, 0, 1)


rgb = np.zeros((H, W, 3), np.float32)
alpha = np.zeros((H, W), np.float32)


def paint(mask, color):
    global rgb, alpha
    m = mask[..., None]
    rgb = rgb * (1 - m) + np.asarray(color, np.float32) * m
    alpha = alpha * (1 - mask) + mask


# The cabinet: walnut, grain running across, a lighter top edge.
body = rrect(300, 120, 1620, 990, 46)
grain = (np.sin(yy * 0.09 + 3.0 * np.sin(xx * 0.004 + yy * 0.01)) * 0.5 + 0.5)
grain = grain * 0.6 + 0.4 * (np.sin(yy * 0.31 + xx * 0.002) * 0.5 + 0.5)
wood = np.stack([92 + 38 * grain, 56 + 22 * grain, 32 + 12 * grain], -1)
light = np.clip(1.15 - (yy - 120) / 900, 0.75, 1.15)[..., None]
wood = wood * light
paint(cover(body), [0, 0, 0]); rgb += 0  # (placeholder for clarity)
m = cover(body)[..., None]
rgb = rgb * (1 - m) + wood * m
rim = cover(body) * np.clip(1 - np.abs(body + 6) / 6, 0, 1)
rgb += (rim * 40)[..., None]
# Feet.
for fx in (420, 1440):
    paint(cover(rrect(fx, 980, fx + 60, 1020, 8)), [24, 20, 18])
# The front panel: dark plastic around the screen.
panel = rrect(350, 165, 1330, 760, 38)
pm = cover(panel)
paint(pm, [36, 36, 38])
rgb += (np.clip(1 - np.abs(panel + 5) / 5, 0, 1) * pm * 30)[..., None]
# The screen: slightly bulging corners, cut out.
hole = rrect(410, 210, 1270, 712, 54)
hm = cover(hole)
# Inner shadow and bevel just outside the cut-out.
ring = np.clip(1 - np.abs(hole - 9) / 9, 0, 1) * (1 - hm)
rgb = rgb * (1 - 0.6 * ring[..., None])
alpha = alpha * (1 - hm)
# Inside the screen: a shadow at the edge and a faint glare (semi-transparent).
inner = np.clip(1 + hole / 22, 0, 1) * hm                  # 1 at the edge, 0 deeper in
glare = np.clip(1 - np.hypot((xx - 640) / 520, (yy - 300) / 230), 0, 1) ** 2 * 0.10 * hm
shade = inner ** 1.5 * 0.85
alpha = np.maximum(alpha, np.maximum(shade, glare))
rgb = np.where(hm[..., None] > 0, np.where((glare > shade)[..., None], [235, 240, 245], [0, 0, 0]), rgb)
# Below the screen: a strip with a little badge.
paint(cover(rrect(760, 726, 920, 746, 6)), [150, 140, 110])
# The side panel: two knobs and a grille.
paint(cover(rrect(1360, 175, 1590, 940, 22)), [30, 28, 27])
for ky in (300, 480):
    k = np.hypot(xx - 1475, yy - ky)
    paint(cover(k - 62), [20, 20, 20])
    ridges = (np.sin(np.arctan2(yy - ky, xx - 1475) * 24) * 0.5 + 0.5)
    paint(cover(k - 52), [0, 0, 0])
    km = cover(k - 52)[..., None]
    rgb = rgb * (1 - km) + (np.stack([70 + 40 * ridges] * 3, -1) * np.clip(1.3 - (yy - ky + 52) / 104, 0.6, 1.3)[..., None]) * km
    paint(cover(np.hypot(xx - 1475, yy - (ky - 34)) - 6), [210, 210, 200])
for gy in range(620, 900, 22):
    paint(cover(rrect(1395, gy, 1555, gy + 9, 4)), [10, 10, 10])
# The panel under the screen: the other speaker.
for gx in range(420, 1270, 26):
    paint(cover(rrect(gx, 790, gx + 12, 930, 5)) * cover(rrect(400, 780, 1290, 940, 12)), [14, 13, 12])
img = np.dstack([np.clip(rgb, 0, 255), alpha * 255]).astype(np.uint8)
os.makedirs(out, exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(out, 'movie_screen.png'))
with open(os.path.join(out, 'movie_screen.ini'), 'w', newline='\n') as f:
    f.write('; where the movie goes on movie_screen.png, in its pixels: left, top, right, bottom\n')
    f.write('screen = 404, 204, 1276, 718\n')
print('wrote', out)
