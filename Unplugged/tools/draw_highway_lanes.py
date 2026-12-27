"""The note highway's surface (texture 0000000045ccbedf4062d9e8, 128x64:
black lanes, the same in every row, between grey dividers two to four
texels wide whose edges are blended into the black). Stretched over the
highway, those few texels blur. Redrawn 8 times as wide: each divider
becomes a solid bar at its own place, as bright as its brightest texel and
as wide as it takes to hold the same light, so it reads the same, with a
crisp edge (anti-aliased over one output pixel).

    draw_highway_lanes.py ORIGINAL.png OUT_DIR [scale=8]
"""
import sys, os
import numpy as np
from PIL import Image

a = np.asarray(Image.open(sys.argv[1]).convert('RGBA')).astype(np.float32)
S = int(sys.argv[3]) if len(sys.argv) > 3 else 8
H, W = a.shape[:2]
row = np.median(a[..., :3], axis=0)                      # the row every row is (dither taken out)
lum = row.mean(axis=1)
# The dividers: runs of lit texels.
lit = lum > 2
runs, x = [], 0
while x < W:
    if lit[x]:
        s = x
        while x < W and lit[x]: x += 1
        runs.append((s, x))
    else:
        x += 1
SS = 8
xs = (np.arange(W * S * SS) + 0.5) / (S * SS)           # in original texels
out = np.zeros((W * S * SS, 3), np.float32)
for s, e in runs:
    seg = row[s:e]
    peak = seg.max(axis=0)
    weight = lum[s:e]
    centre = s + 0.5 + (weight * np.arange(e - s)).sum() / weight.sum()
    width = (lum[s:e].sum()) / max(lum[s:e].max(), 1)
    inside = (np.abs(xs - centre) <= width / 2)[:, None]
    out = np.where(inside, peak, out)
    print(f'divider at {centre:.2f}, {width:.2f} texels wide, colour {peak.round()}')
out = out.reshape(W * S, SS, 3).mean(axis=1)
img = np.zeros((H, W * S, 4), np.uint8)
img[..., :3] = np.clip(out, 0, 255)[None]
img[..., 3] = 255
os.makedirs(sys.argv[2], exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(sys.argv[2], '0000000045ccbedf4062d9e8.png'))
