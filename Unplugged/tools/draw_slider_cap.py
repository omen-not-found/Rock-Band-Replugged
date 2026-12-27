"""The end of an audio-settings slider (texture 00000000006088eb76f622f98,
32x16: a silver knob with the bar leaving it to the right; the game mirrors it
for the other end), redrawn crisp at 8x: a pointed silver oval with a dark
rim and a bright diamond in its middle, and the bar with its top light and
lower shade.

    draw_slider_cap.py OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image

out = sys.argv[1]
S = 8; W, H = 32 * S, 16 * S
yy, xx = (np.mgrid[0:H, 0:W].astype(np.float32) + 0.5) / S
cx, cy = 8.6, 7.9
# The knob.
u, v = (xx - cx) / 8.4, (yy - cy) / 6.6
# An oval, drawn a little to a point at the outer end.
r = np.sqrt((u * (1 + 0.18 * np.clip(-u, 0, 1))) ** 2 + v * v)
knob_d = (r - 1.0) * 6.6                                     # about pixels, negative inside
bar_top, bar_bot = 5.3, 10.7
bar_d = np.maximum(bar_top - yy, yy - bar_bot)            # negative inside the bar
bar_d = np.where(xx < cx, 9.0, bar_d)
d = np.minimum(knob_d, bar_d)
a = np.clip(0.5 - d * S / 1.2, 0, 1)
in_knob = knob_d < bar_d
t = -d                                                   # depth inside
# Knob shading: light from above, a bright diamond in the middle.
shade_k = 150 + 70 * np.clip((cy - yy) / 6.0, -1, 1)
diamond = np.abs(xx - cx) / 3.6 + np.abs(yy - cy) / 2.6
shade_k = np.where(diamond < 1.0, 235 - 60 * diamond, shade_k)
shade_k = np.where(np.abs(diamond - 1.0) < 0.12, 60, shade_k)
# Bar shading: a light top half, a darker lower half.
fy = (yy - bar_top) / (bar_bot - bar_top)
shade_b = np.interp(fy, [0, 0.15, 0.35, 0.6, 0.85, 1], [90, 200, 175, 150, 110, 80])
v_ = np.where(in_knob, shade_k, shade_b)
v_ = np.where(t < 0.9, 18, v_)                           # the dark rim
v_ = np.where((t >= 0.9) & (t < 1.7) & in_knob, 245 - 40 * np.clip((yy - cy) / 5, 0, 1), v_)   # a light ring inside the rim
img = np.dstack([v_, v_, v_, a * 255]).clip(0, 255).astype(np.uint8)
os.makedirs(out, exist_ok=True)
Image.fromarray(img, 'RGBA').save(os.path.join(out, '0000000006088eb76f622f98.png'))
print('wrote', out)
