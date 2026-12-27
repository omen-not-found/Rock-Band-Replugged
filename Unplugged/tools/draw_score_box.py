"""The song's score box (texture 00000000fa9c03444f6fd880, 64x32: the box's
left end; the game draws it twice, mirrored, and stretches it), redrawn
crisp at 8x: a rounded dark bar with a light rim, a dark gap and a soft inner
bevel, the same shades as the original.

    draw_score_box.py OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image

out = sys.argv[1]
S = 8
W, H = 64 * S, 32 * S
yy, xx = (np.mgrid[0:H, 0:W].astype(np.float32) + 0.5) / S          # in original pixels
x0, y0, y1, r = 13.0, 13.0, 32.0, 3.2                               # box: x from 13 to past the right edge
# Signed distance to the rounded box (negative inside); open on the right.
cx = np.clip(xx, x0 + r, 1e9); cy = np.clip(yy, y0 + r, y1 - r)
dx, dy = xx - cx, yy - cy
inside_core = (xx >= x0 + r) & (yy >= y0) & (yy <= y1)
d = np.where(inside_core, -np.minimum(yy - y0, y1 - yy), np.hypot(dx, dy) - r)
d = np.where((xx < x0 + r), np.hypot(np.minimum(xx - (x0 + r), 0), np.clip(np.abs(yy - (y0 + y1) / 2) - ((y1 - y0) / 2 - r), 0, None)) - r, d)
t = -d                                                              # depth inside, in pixels
top = np.clip((y0 + 4 - yy) / 4, 0, 1)                              # 1 near the top edge
fill = 25 + 11 * np.clip((21 - yy) / 4, 0, 1)                       # 36 under the bevel, 25 lower down
fill = fill + 20 * np.clip((yy - 28.4) / 1.0, 0, 1) * np.clip((30.2 - yy) / 0.6, 0, 1)   # the bottom bevel line
rim = 95 + 95 * top
bevel = 34 + 86 * top
v = np.where(t < 1.0, rim, np.where(t < 2.0, 45 + 25 * top, np.where(t < 3.0, bevel, fill)))
# Soft steps: blend each band edge over a fraction of a pixel.
def band(lo, hi): return np.clip((t - lo) * S / 1.5 + 0.5, 0, 1) * np.clip((hi - t) * S / 1.5 + 0.5, 0, 1)
v = rim * band(0, 0.9) + (28 + 30 * top) * band(0.9, 1.8) + bevel * band(1.8, 2.7) + fill * np.clip((t - 2.7) * S / 1.5 + 0.5, 0, 1)
a = np.clip(t * S + 0.5, 0, 1)
v = v / np.maximum(band(0, 0.9) + band(0.9, 1.8) + band(1.8, 2.7) + np.clip((t - 2.7) * S / 1.5 + 0.5, 0, 1), 1e-3)
img = np.dstack([v, v, v, a * 255]).clip(0, 255).astype(np.uint8)
os.makedirs(out, exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(out, '00000000fa9c03444f6fd880.png'))
print('wrote', out)
