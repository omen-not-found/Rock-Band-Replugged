"""Cleans an ML-upscaled tube or bar texture that is uniform along its length
(meter tubes, rails). The ML upscale keeps the cross-section edges sharp but
turns the soft gloss along the tube into streaks. This keeps the cross-section
from the upscale, smooths everything along the length with a wide blur, and
leaves the caps and any thin notches (lines across the tube) untouched.

    clean_tube.py IN.png OUT.png [axis=x|y] [cap=64] [sigma=24]
"""
import sys
import numpy as np
from PIL import Image


def gaussian_filter1d(x, sigma, axis=-1, mode='nearest'):
    """Gaussian blur along one axis with edge-repeat padding (numpy only)."""
    r = max(1, int(3 * sigma + 0.5))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2); k /= k.sum()
    x = np.moveaxis(np.asarray(x, np.float32), axis, -1)
    pad = [(0, 0)] * (x.ndim - 1) + [(r, r)]
    xp = np.pad(x, pad, mode='edge')
    out = np.zeros_like(x)
    for i, kv in enumerate(k):
        out += kv * xp[..., i:i + x.shape[-1]]
    return np.moveaxis(out, -1, axis)

src, dst = sys.argv[1], sys.argv[2]
axis = sys.argv[3] if len(sys.argv) > 3 else 'x'
cap = int(sys.argv[4]) if len(sys.argv) > 4 else 64
sigma = float(sys.argv[5]) if len(sys.argv) > 5 else 24
a = np.asarray(Image.open(src).convert('RGBA')).astype(np.float32)
if axis == 'y':
    a = a.transpose(1, 0, 2)
h, w, _ = a.shape  # length runs along w
pre = a.copy(); pre[..., :3] *= a[..., 3:] / 255
smooth = gaussian_filter1d(pre, sigma, axis=1, mode='nearest')
# Keep = 1 where the original stays: caps, and notches found as sharp steps
# in the mean along the length.
keep = np.zeros(w, np.float32)
keep[:cap] = 1; keep[w - cap:] = 1
prof = pre[..., :3].mean(axis=(0, 2))
d = np.abs(prof - gaussian_filter1d(prof, 6))
for x in np.nonzero(d > max(6.0, 5 * np.median(d)))[0]:
    if cap <= x < w - cap:
        keep[max(0, x - 5):x + 6] = 1
keep = np.clip(gaussian_filter1d(keep, 6), 0, 1)
keep = np.maximum(keep, (np.arange(w) < cap) | (np.arange(w) >= w - cap))
k = keep[None, :, None]
out = pre * k + smooth * (1 - k)
al = out[..., 3:]
out[..., :3] = np.where(al > 0, out[..., :3] * 255 / np.maximum(al, 1e-3), 0)
out = out.clip(0, 255).astype(np.uint8)
if axis == 'y':
    out = out.transpose(1, 0, 2)
Image.fromarray(out).save(dst)
print('wrote', dst, 'notch columns kept:', int(((keep > .5).sum()) - 2 * cap))
