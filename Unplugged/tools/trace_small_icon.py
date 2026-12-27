"""Makes a small pixel-art icon sharp without inventing detail: the original
is enlarged smoothly (bicubic), then its outline and its tone areas are cut
at fixed levels, so each shape keeps the original's place and size but gets
a clean, anti-aliased edge. Used for the drums rating hand
(000000008cb9d7dbe75a700e, 32x32, tinted red by the game).

    trace_small_icon.py ORIGINAL.png OUT.png [scale=8] [levels=95,185]
"""
import sys
import numpy as np
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
S = int(sys.argv[3]) if len(sys.argv) > 3 else 8
levels = [float(v) for v in (sys.argv[4] if len(sys.argv) > 4 else '95,185').split(',')]
SS = 4
im = Image.open(src).convert('RGBA')
w, h = im.size
big = im.resize((w * S * SS, h * S * SS), Image.BICUBIC)
a = np.asarray(big).astype(np.float32)
# Tones taken where the original is opaque only, so the outline's dark rim stays.
premul = Image.fromarray(np.dstack([a[..., :3] * (a[..., 3:] / 255), a[..., 3:]]).clip(0, 255).astype(np.uint8))
alpha = a[..., 3] / 255
lum = a[..., :3].mean(axis=2)
mask = (alpha > 0.5).astype(np.float32)
tones = [50.0] + [0.0] * len(levels)
values = [55.0, 150.0, 240.0]
tone = np.full(lum.shape, values[0], np.float32)
for lv, val in zip(levels, values[1:]):
    tone = np.where(lum > lv, val, tone)
out = np.dstack([tone, tone, tone, mask * 255])
out = out.reshape(h * S, SS, w * S, SS, 4).mean(axis=(1, 3))
# Colour from the supersampled premultiplied values back to straight alpha.
a2 = out[..., 3:4]
rgb = np.where(a2 > 0, out[..., :3] * 255 / np.maximum(a2, 1e-3), 0)
img = np.dstack([rgb, a2]).clip(0, 255).astype(np.uint8)
Image.fromarray(img, 'RGBA').save(dst)
print('wrote', dst, img.shape[1], 'x', img.shape[0])
