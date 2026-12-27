"""The song list's category banner (WARMUP, READY TO ADD...): texture
0000000081b0a892cda5d410, a 256x16 grey band of wave scales (seigaiha) the
game tints teal and stretches over a list row, so it blurs. Redrawn at 8x:
rows of overlapping scales of four rings each, light ring lines on dark, lit from above, between the
original's light top line and dark bottom line.

    draw_category_banner.py OUT_DIR [scale=8]
"""
import sys, os
import numpy as np
from PIL import Image

out = sys.argv[1]; S = int(sys.argv[2]) if len(sys.argv) > 2 else 8
W, H, SS = 256 * S, 16 * S, 3
yy, xx = (np.mgrid[0:H * SS, 0:W * SS].astype(np.float32) + 0.5) / (S * SS)   # in original pixels
R, P = 15.5, 32.0                      # scale radius, spacing across
rows = [(-1.0, 16.0), (7.0, 0.0), (16.0, 16.0)]   # (centre y, x offset), back to front
dist = np.full(xx.shape, np.inf, np.float32); cyy = np.zeros_like(xx)
for cy, off in rows:
    k = np.round((xx - off - P / 2) / P)
    cx = k * P + off + P / 2
    d = np.hypot(xx - cx, yy - cy)
    inside = d < R
    dist = np.where(inside, d, dist); cyy = np.where(inside, cy, cyy)
r = dist / R                                   # 0 at a scale's centre, 1 at its edge
ring = r * 4.0
frac = ring - np.floor(ring)
edge = np.minimum(frac, 1 - frac)               # 0 on a ring line
line = np.clip(1.6 - edge / 0.16, 0, 1)
up = np.clip((cyy - yy) / R, -1, 1)              # 1 at the top of a scale
fill = 28 + 22 * up                                         # dark scales
light = 120 + 90 * np.clip(up, 0, 1) + 50 * np.clip(up - 0.75, 0, 1) / 0.25 * (r > 0.75)
v = fill * (1 - line) + light * line                         # light ring lines
v = np.where(np.isinf(dist), 40, v)
v = v * np.interp(yy, [0, 8, 16], [1.0, 0.85, 0.55])           # darker towards the bottom
v = np.where(yy < 1.0, 156, v); v = np.where(yy >= 15.0, 81, v)
v = v.reshape(H, SS, W, SS).mean(axis=(1, 3))
img = np.dstack([v, v, v, np.full_like(v, 255)]).clip(0, 255).astype(np.uint8)
os.makedirs(out, exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(out, '0000000081b0a892cda5d410.png'))
print('wrote', out)
