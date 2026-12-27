"""The difficulty dots on Choose Difficulty, redrawn: a glossy white ball
(filled, 000000006fe5b8f1a23f42c9) and a clean white ring (empty,
00000000c8a444bb5ac9685d). The game draws each 32x8 texture squashed into a
square dot; the replacements are square (DOTS_WIDE=1 stretches them 4:1 like the original).

    draw_difficulty_dots.py OUT_DIR [height=128]
"""
import sys, os
import numpy as np, cv2
from PIL import Image

out = sys.argv[1]; H = int(sys.argv[2]) if len(sys.argv) > 2 else 128
os.makedirs(out, exist_ok=True)
SS = 4; S = H * SS
yy, xx = (np.mgrid[0:S, 0:S].astype(np.float32) + 0.5) / S - 0.5   # -0.5..0.5
r = np.hypot(xx, yy)

def save(rgb, a, key):
    pm = np.dstack([rgb * a[..., None], a])
    pm = cv2.resize(pm, (H, H), interpolation=cv2.INTER_AREA)            # smooth edge
    if os.environ.get("DOTS_WIDE"): pm = cv2.resize(pm, (H * 4, H), interpolation=cv2.INTER_CUBIC)  # stretched 4:1
    al = np.clip(pm[..., 3:], 0, 1)
    im = np.dstack([np.clip(pm[..., :3] / np.clip(al, 1e-4, 1), 0, 1), al])
    Image.fromarray((im * 255 + 0.5).astype(np.uint8), 'RGBA').save(os.path.join(out, key + '.png'))

# filled: a white ball, lit from above, with a soft grey rim
R = 0.49
a = (r <= R).astype(np.float32)
t = np.clip(r / R, 0, 1)
shade = 0.98 - 0.30 * t ** 3                         # darker toward the rim
shade -= 0.10 * np.clip(yy / R, 0, 1)                 # a little darker below
hi = np.exp(-(((xx + 0.05) / 0.22) ** 2 + ((yy + 0.17) / 0.12) ** 2))   # highlight up top
shade = np.clip(shade + 0.15 * hi, 0, 1)
rim = (r > R - 0.035).astype(np.float32)
shade = shade * (1 - 0.35 * rim)
save(np.repeat(shade[..., None], 3, -1), a, '000000006fe5b8f1a23f42c9')

# empty: a white ring
Ro, Ri = 0.49, 0.30
a = ((r <= Ro) & (r >= Ri)).astype(np.float32)
shade = 0.95 - 0.08 * np.clip(yy / Ro, 0, 1)
save(np.repeat(shade[..., None], 3, -1), a, '00000000c8a444bb5ac9685d')
print('ok')
