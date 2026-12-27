"""The four instrument icons, cleaned up: one shared ring drawn exactly (black
rim, white ring, black disc), and each silhouette traced from the original
64x64 art as smooth contours, white on black.

    redraw_instrument_icons.py DUMP_DIR OUT_DIR [size=512]
"""
import sys, os
import numpy as np, cv2
from PIL import Image

dump, out = sys.argv[1], sys.argv[2]
N = int(sys.argv[3]) if len(sys.argv) > 3 else 512
os.makedirs(out, exist_ok=True)
KEYS = ['00000000545ec3198d9003cd', '000000005ce36bebb40ebacb', '000000005e8e53caf1fc2449', '00000000e557f34b4887871d']
THIN = [('00000000545ec3198d9003cd', 35.2, 16.5, 23.0, 0.9)]  # the drum's cymbal stand
SS = 4                    # drawn at 4x, then reduced: smooth edges
W = N * SS
f = W / 64.0              # original pixels to drawing pixels
C = 32.0 * f              # the centre
R_EDGE, R_WHITE_OUT, R_WHITE_IN = 31.7 * f, 29.6 * f, 25.9 * f

yy, xx = np.mgrid[0:W, 0:W].astype(np.float32)
r = np.hypot(xx + 0.5 - C, yy + 0.5 - C)
ring = (r <= R_WHITE_OUT) & (r >= R_WHITE_IN)
inside = r < R_WHITE_IN
alpha = (r <= R_EDGE).astype(np.float32)

for k in KEYS:
    src = np.asarray(Image.open(os.path.join(dump, k + '.png')).convert('RGBA'), np.float32) / 255
    lum = src[..., :3].mean(-1)
    # the silhouette, smoothly traced: cubic up, a soft blur the size of an
    # original pixel to round off the steps, then cut at half grey
    up = cv2.resize(cv2.resize(lum, (512, 512), interpolation=cv2.INTER_LANCZOS4), (W, W), interpolation=cv2.INTER_LINEAR)
    up = cv2.GaussianBlur(up, (0, 0), f * float(os.environ.get("ICON_BLUR", "0.25")))
    sil = up > float(os.environ.get("ICON_CUT", "0.62"))
    # specks smaller than an original pixel are noise
    n, lab, stats, _ = cv2.connectedComponentsWithStats(sil.astype(np.uint8), 8)
    keep = np.zeros(n, bool); keep[1:] = stats[1:, cv2.CC_STAT_AREA] > (f * f * 1.5)
    sil = keep[lab]
    # even out the wobble along the edges: blur the shape and cut at half
    sil = cv2.GaussianBlur(sil.astype(np.float32), (0, 0), f * 0.4) > 0.5
    # lines too thin for the trace, drawn in: (key, x, y0, y1, width) in original pixels
    for key, x, y0, y1, wd in THIN:
        if key == k:
            sil |= (np.abs(xx + 0.5 - x * f) <= wd * f / 2) & (yy + 0.5 >= y0 * f) & (yy + 0.5 <= y1 * f)
    sil &= inside
    # the silhouette alone, white on clear, for the icons drawn without a ring
    # (without the sliver hugging the ring's inside edge, which only the ring hides)
    alone = sil & (r < R_WHITE_IN - 1.3 * f)
    alone = cv2.morphologyEx(alone.astype(np.uint8), cv2.MORPH_OPEN, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (int(f * 0.8) | 1,) * 2)) > 0
    sa = cv2.resize(alone.astype(np.float32), (N, N), interpolation=cv2.INTER_AREA)
    Image.fromarray((np.dstack([np.full((N, N, 3), 0.97), sa]) * 255 + 0.5).astype(np.uint8), 'RGBA').save(os.path.join(out, 'sil_' + k + '.png'))
    white = (ring | sil).astype(np.float32)
    rgb = np.repeat(white[..., None], 3, -1) * 0.97
    im = np.dstack([rgb, alpha])
    # reduce: premultiplied area average
    pm = np.dstack([im[..., :3] * im[..., 3:], im[..., 3:]])
    pm = cv2.resize(pm, (N, N), interpolation=cv2.INTER_AREA)
    a = pm[..., 3:]
    o = np.dstack([pm[..., :3] / np.clip(a, 1e-4, 1), a])
    Image.fromarray((np.clip(o, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA').save(os.path.join(out, k + '.png'))
print('ok')
