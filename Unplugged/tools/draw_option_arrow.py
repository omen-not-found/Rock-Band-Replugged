"""The yellow arrows beside a choice on the options screens (Controls'
preset name and the like): texture 000000007552af12fe4a03e7, a 32x16 grey
spike the game tints yellow, pointing left from a flared back edge (the
game mirrors it for the right arrow). Redrawn at 8x with clean concave
flanks and a soft light ridge down its middle.

    draw_option_arrow.py OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image

out = sys.argv[1]; S, SS = 8, 3
H, W = 16 * S * SS, 32 * S * SS
yy, xx = (np.mgrid[0:H, 0:W].astype(np.float32) + 0.5) / (S * SS)
tip, back, cy = 6.6, 32.0, 7.9
t = np.clip((xx - tip) / (back - tip), 0, 1)
half = 0.2 + 5.6 * t ** 1.7                      # the concave flanks
d = np.abs(yy - cy) - half                        # outside > 0
a = np.clip(0.5 - d * S / 1.2, 0, 1) * (xx >= tip)
a *= np.clip((xx - tip) * S / 1.2, 0, 1)
v = 150 + 22 * np.clip(1 - np.abs(yy - cy) / np.maximum(half, 0.5), 0, 1)   # light ridge
v = np.where(xx > 30.6, 175, v)                   # the lit back edge
img = np.dstack([v, v, v, a * 255])
img = img.reshape(16 * S, SS, 32 * S, SS, 4).mean(axis=(1, 3))
os.makedirs(out, exist_ok=True)
Image.fromarray(img.clip(0, 255).astype(np.uint8), 'RGBA').save(os.path.join(out, '000000007552af12fe4a03e7.png'))
print('wrote', out)
