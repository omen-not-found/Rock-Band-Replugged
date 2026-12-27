"""The port menu's art: a navy panel and a teal strip of waves (seigaiha, the
traditional pattern of overlapping circles), both drawn here from nothing.

Usage: make_menu_art.py OUT_DIR
"""
import os
import sys

import numpy as np
from PIL import Image

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
rng = np.random.default_rng(7)

# Panel: navy at the top to near black, a faint teal light top-left, grain.
W, H = 1600, 1100
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
t = yy / (H - 1)
top, bottom = np.array([16, 27, 34]), np.array([6, 9, 12])
img = top * (1 - t[..., None]) + bottom * t[..., None]
glow = np.exp(-(((xx - W * 0.2) / (W * 0.45)) ** 2 + ((yy - H * 0.05) / (H * 0.4)) ** 2))
img += glow[..., None] * np.array([0, 16, 18])
img += rng.normal(0, 1.6, (H, W, 1))
Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(os.path.join(out, 'menu_panel.png'))

# Header: rows of discs, each row half over the one above, five rings a disc.
WW, HH, SS, R = 2400, 160, 3, 120
yy, xx = (np.mgrid[0:HH * SS, 0:WW * SS].astype(np.float32) + 0.5) / SS
L = np.zeros_like(xx)
for row in range(-1, 6):
    cy, shift = row * R / 2 + R * 0.6, R * (row % 2)
    dx = (xx - shift + R) % (2 * R) - R
    d = np.hypot(dx, yy - cy) / R
    ring = np.abs((d * 5) % 1 - 0.5) * 2          # 0 mid-gap, 1 on a line
    line = np.clip((ring - 0.45) / 0.3, 0, 1) * (1 - 0.45 * d)
    L = np.where(d < 1, line, L)
L = L.reshape(HH, SS, WW, SS).mean((1, 3))
dark, light = np.array([3, 30, 33]), np.array([10, 112, 114])
col = dark * (1 - L[..., None]) + light * L[..., None]
# Darker toward the bottom, where the tabs start, and a thin light rule.
col = col * np.linspace(1.0, 0.55, HH)[:, None, None]
col[-3:] = np.array([120, 140, 146])
Image.fromarray(np.clip(col, 0, 255).astype(np.uint8)).save(os.path.join(out, 'menu_header.png'))
print('wrote', out)
