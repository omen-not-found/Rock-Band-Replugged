"""The 128x128 icon sheet (00000000ee45d2846bce2536), cleaned: from a 16x
ML upscale, every round icon gets a perfect ring drawn exactly (black inside,
white band, thin black rim, the same proportions everywhere), the black and
white icons get crisp traced shapes inside, the coloured ones keep the
upscale's colours, and the halo round every icon is cut away.

    clean_icon_sheet.py ML_16X.png OUT.png [size=1024]
"""
import sys
import numpy as np, cv2
from PIL import Image

ml_path, out = sys.argv[1], sys.argv[2]
N = int(sys.argv[3]) if len(sys.argv) > 3 else 1024
m = np.asarray(Image.open(ml_path).convert('RGBA'), np.float32) / 255
S = m.shape[0]; f = S / 128.0
rgb, a = m[..., :3], m[..., 3]
L = rgb.mean(-1)

# ring proportions, measured over the sheet's standard icons
WHITE_IN, WHITE_OUT = 0.815, 0.925
WHITE = 0.97

# (row, col): kind.  ring_mono: ring + crisp black/white inside;
# ring_colour: ring + the upscale's colours inside; disc: the upscale inside
# a clean circle; free: the upscale with a clean edge
KIND = {(0, 0): 'free', (0, 1): 'free', (0, 2): 'free', (0, 5): 'free', (5, 0): 'free',
        (3, 1): 'ring_colour', (3, 2): 'ring_colour', (3, 3): 'ring_colour', (3, 4): 'disc'}

out_rgb = np.zeros_like(rgb); out_a = np.zeros_like(a)
yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
n, lab, st, _ = cv2.connectedComponentsWithStats((a > 0.5).astype(np.uint8), 8)
for i in range(1, n):
    x, y, w, h, ar = st[i]
    if ar < 4000: continue
    blob = lab == i
    cs, _ = cv2.findContours(blob.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
    p = max(cs, key=len)[:, 0, :].astype(np.float64)
    A = np.c_[2 * p, np.ones(len(p))]; b = (p ** 2).sum(1)
    cx, cy, c = np.linalg.lstsq(A, b, rcond=None)[0]; R = np.sqrt(c + cx * cx + cy * cy)
    row, col = int(round((cy / f - 12) / 21)), int(round((cx / f - 11) / 21))
    kind = KIND.get((row, col), 'ring_mono')
    # tidy: the standard icons all share one radius and an exact grid
    if kind == 'ring_mono':
        R = 9.74 * f
    elif kind in ('ring_colour', 'disc'):
        R = 10.0 * f
    near = (np.abs(xx - cx) < R + 3 * f) & (np.abs(yy - cy) < R + 3 * f)
    if kind == 'free':
        # the upscale, with a firm edge instead of the halo
        region = cv2.dilate(blob.astype(np.uint8), np.ones((int(2 * f), int(2 * f)), np.uint8)) > 0
        al = np.clip((cv2.GaussianBlur(a, (0, 0), f * 0.25) - 0.35) / 0.3, 0, 1) * region
        sel = al > out_a
        out_rgb[sel] = rgb[sel]; out_a[sel] = al[sel]
        continue
    r = np.hypot(xx + 0.5 - cx, yy + 0.5 - cy)
    disc = near & (r <= R)
    if kind == 'disc':
        out_rgb[disc] = rgb[disc]; out_a[disc] = 1
        continue
    inner = r < WHITE_IN * R
    ring = (r >= WHITE_IN * R) & (r < WHITE_OUT * R)
    col_ = np.zeros((S, S, 3), np.float32)
    if kind == 'ring_mono':
        sil = cv2.GaussianBlur(L, (0, 0), f * 0.1) > 0.64
        sil = cv2.GaussianBlur(sil.astype(np.float32), (0, 0), f * 0.16) > 0.5
        white = (sil & inner) | ring
        sel = disc
        out_rgb[sel] = np.where(white[sel][:, None], WHITE, 0.0)
    else:
        sel = disc & inner
        out_rgb[sel] = rgb[sel]
        sel2 = disc & ring; out_rgb[sel2] = WHITE
        sel3 = disc & ~inner & ~ring; out_rgb[sel3] = 0
    out_a[disc] = 1

# reduce to the output size: premultiplied area average
pm = np.dstack([out_rgb * out_a[..., None], out_a])
pm = cv2.resize(pm, (N, N), interpolation=cv2.INTER_AREA)
al = pm[..., 3:]
res = np.dstack([pm[..., :3] / np.clip(al, 1e-4, 1), al])
Image.fromarray((np.clip(res, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA').save(out)
print('ok')
