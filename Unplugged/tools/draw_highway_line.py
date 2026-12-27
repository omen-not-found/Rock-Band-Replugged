"""The note highway's white lines (texture 00000000b4ec0b55a731ceb5, 64x64,
white, its alpha fading from the middle to both edges over almost half its
height; the game tints it grey and stretches it into thin lines). Shown
large, that long fade reads as blur. Redrawn at 64x256 with the same width
where the original is half opaque, the same peak (241), and a short fade,
so the line keeps its place and thickness with a crisp edge.

    draw_highway_line.py ORIGINAL.png OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image

orig = np.asarray(Image.open(sys.argv[1]).convert('RGBA')).astype(np.float32)
col = orig[:, orig.shape[1] // 2, 3]
peak = col.max()
H = 256
# Where the original crosses half its peak, in texture fractions.
half = np.where(col >= peak / 2)[0]
top, bottom = half.min() / 64.0, (half.max() + 1) / 64.0
v = (np.arange(H) + 0.5) / H
edge = 2.5 / H * 4                                   # the fade: a few output pixels
d = np.minimum(v - top, bottom - v)                  # inside > 0
a = peak * np.clip(0.5 + d / edge, 0, 1)
a = a + 0.12 * peak * np.clip(1 + d / (edge * 3), 0, 1) * (d < 0)   # a faint rim outside
img = np.zeros((H, 64, 4), np.uint8)
img[..., :3] = 255
img[..., 3] = np.clip(a, 0, 255)[:, None]
os.makedirs(sys.argv[2], exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(sys.argv[2], '00000000b4ec0b55a731ceb5.png'))
print('half-opaque band', round(top, 3), round(bottom, 3), 'peak', peak)
