"""The yellow arrows beside a preset name (Options > Controls): texture
00000000238fd2a94711da0e, a 32x8 white wedge the game tints and draws into a
square, so it blurs. Redrawn as a crisp square wedge (the game maps it by its
corners, so the shape stays): a point on the left, a straight back edge, and
the original's soft strip along the back.

    draw_menu_arrow.py OUT_DIR [size=128]
"""
import sys, os
import numpy as np
from PIL import Image

out = sys.argv[1]; N = int(sys.argv[2]) if len(sys.argv) > 2 else 128
SS = 4; M = N * SS
yy, xx = (np.mgrid[0:M, 0:M].astype(np.float32) + 0.5) / M
tip, back = 7.0 / 32, 29.5 / 32
# Inside the triangle (tip at the left middle, back edge full height).
half = 0.5 * np.clip((xx - tip) / (back - tip), 0, 1)
tri = ((xx >= tip) & (xx <= back) & (np.abs(yy - 0.5) <= half)).astype(np.float32)
strip = ((xx > back) & (xx <= 1.0)).astype(np.float32) * np.interp(xx, [back, 1.0], [0.85, 0.6])
a = np.maximum(tri, strip)
a = a.reshape(N, SS, N, SS).mean(axis=(1, 3))
img = np.dstack([np.full((N, N, 3), 255, np.float32), a * 255]).astype(np.uint8)
os.makedirs(out, exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(out, '00000000238fd2a94711da0e.png'))
print('wrote', out)
