"""Carries ØMEN's shading of the PSP button sheet (0000000090aa250a3cae5523:
a top-to-bottom gradient, brushed streaks and a glossy sheen, all on the
dark grey fill only) over to the other button sheets, which have the same
buttons in the same places, and adds a fine grain to the dark grey only
(never to the white rims, symbols or keycaps).

The shading is measured as the ratio between ØMEN's sheet and the flat
fill colour, per pixel, over the dark fill; under ØMEN's white symbols
(where another sheet has fill, e.g. a letter's surroundings) it is filled
in from the fill around it.

    button_effects.py ART.png FLAT_REFERENCE.png OUT_DIR SHEET.png[=name] ...
      ART            ØMEN's shaded PSP sheet, without grain
      FLAT_REFERENCE a sheet with the same layout and a flat fill (the Xbox one)
      SHEET          each sheet to shade; the PSP sheet itself may be given
                     too (it then only gets the grain)
    env: GRAIN=amount (default 5), LIGHT=strength of the soft gradient on light keycaps (default 0),
         HALO=margin left around the symbols, so their shadow is not copied (default 10, 0 = old)
"""
import sys, os
import numpy as np
from PIL import Image, ImageFilter

GRAIN = float(os.environ.get('GRAIN', 5))
LIGHT = float(os.environ.get('LIGHT', 0))


def load(p):
    return np.asarray(Image.open(p).convert('RGBA')).astype(np.float32)


def lum(a):
    return a[..., :3] @ np.array([0.299, 0.587, 0.114], np.float32)


def gblur(x, r):
    n = int(r * 3) + 1
    k = np.exp(-0.5 * (np.arange(-n, n + 1) / r) ** 2); k /= k.sum()
    x = np.apply_along_axis(lambda v: np.convolve(v, k, 'same'), 0, x.astype(np.float32))
    return np.apply_along_axis(lambda v: np.convolve(v, k, 'same'), 1, x)


art, flat = load(sys.argv[1]), load(sys.argv[2])
def grey(a):
    return (lum(a) < 110) & (a[..., :3].max(2) - a[..., :3].min(2) < 30) & (a[..., 3] > 200)


light_n = ((lum(art) >= 110) & (art[..., 3] > 0)).astype(np.float32)
near_light = gblur(light_n, 2.0) > 0.02                      # ØMEN's symbols and their soft edges
# The symbols (not the rims) carry a shadow band around them and a lighter inside;
# each symbol's whole box (plus a margin) is left out and filled in smoothly from
# around it, so that shape is not carried to buttons with other symbols.
HALO = float(os.environ.get('HALO', 10))                      # margin in px; 0 = the old 2 px margin only
box_w = np.zeros(light_n.shape, np.float32)
if HALO > 0:
    near_edge = gblur((art[..., 3] < 128).astype(np.float32), 4.0) > 0.01   # rims sit next to the transparent outside
    symbol = (light_n > 0) & ~near_edge
    seen = np.zeros_like(symbol); H_, W_ = symbol.shape
    for y, x in zip(*np.nonzero(symbol)):
        if seen[y, x]: continue
        stack = [(y, x)]; seen[y, x] = True; ys = [y]; xs = [x]
        while stack:
            cy, cx = stack.pop()
            for ny, nx in ((cy+1, cx), (cy-1, cx), (cy, cx+1), (cy, cx-1)):
                if 0 <= ny < H_ and 0 <= nx < W_ and symbol[ny, nx] and not seen[ny, nx]:
                    seen[ny, nx] = True; stack.append((ny, nx)); ys.append(ny); xs.append(nx)
        if len(ys) < 30: continue
        m = int(HALO)
        box_w[max(min(ys)-m, 0):max(ys)+m+1, max(min(xs)-m, 0):max(xs)+m+1] = 1
    near_light |= box_w > 0
dark_n = grey(art) & ~near_light
dark_f = (lum(flat) < 110) & (flat[..., 3] > 200)
base = np.median(lum(flat)[dark_f])
ratio = np.where(dark_n, lum(art) / base, 0)
w = dark_n.astype(np.float32)
filled = ratio.copy()
for r in (2, 4, 8, 16, 32):                      # fill the holes from around them
    num, den = gblur(ratio * w, r), gblur(w, r)
    hole = (w == 0) & (den > 1e-3) & (filled == 0)
    filled[hole] = num[hole] / den[hole]
filled[filled == 0] = 1.0
if HALO > 0 and box_w.any():
    num, den = gblur(ratio * w, 24), gblur(w, 24)
    broad = np.where(den > 1e-4, num / np.maximum(den, 1e-4), 1.0)
    feather = np.clip(gblur(box_w, 4) * 1.6, 0, 1)
    filled = filled * (1 - feather) + broad * feather
smooth = 1 + (gblur(filled, 10) - 1) * 0.8                    # only the gradient and sheen, for keycaps
rng = np.random.default_rng(7)
noise = gblur(rng.normal(0, 1, ratio.shape).astype(np.float32), 0.6)
noise /= noise.std()
out_dir = sys.argv[3]
os.makedirs(out_dir, exist_ok=True)
for arg in sys.argv[4:]:
    src, name = (arg.split('=', 1) + [None])[:2]
    a = load(src)
    L = lum(a)
    opaque = a[..., 3] > 0
    chroma = a[..., :3].max(2) - a[..., :3].min(2)
    darkness = np.clip((130 - L) / 40, 0, 1) * np.clip((40 - chroma) / 20, 0, 1) * opaque   # the dark grey only
    same = np.abs(a - art).max() < 1                         # ØMEN's own sheet: keep its shading
    if same:
        rgb = a[..., :3]
    else:
        light = np.clip((L - 170) / 40, 0, 1) * opaque
        # Keycaps: the shading, softer, on their faces too.
        rgb = a[..., :3] * (1 + (filled - 1) * darkness + (smooth - 1) * light * LIGHT)[..., None]
    rgb = rgb + (noise * GRAIN * darkness)[..., None]
    res = np.dstack([np.clip(rgb, 0, 255), a[..., 3:]]).astype(np.uint8)
    p = os.path.join(out_dir, name or os.path.basename(os.path.dirname(src)) + '_' + os.path.basename(src))
    Image.fromarray(res, 'RGBA').save(p)
    print('wrote', p)
