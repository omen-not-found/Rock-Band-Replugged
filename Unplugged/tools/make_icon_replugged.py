"""The program's icon for Rock Band Replugged: the clean round guitar icon
(texture 000000005ce36bebb40ebacb, from redraw_instrument_icons.py) on a dark
rounded tile with a faint cyan glow, a neon-yellow edge and a yellow halo round
the badge. Writes ASSETS/unplugged.ico (PNG images at 256, 128, 64, 48, 32, 16)
and ASSETS/unplugged_256.png.

    make_icon_replugged.py GUITAR_ICON.png ASSETS_DIR
"""
import sys, os, io, struct
import numpy as np, cv2
from PIL import Image

badge_path, assets = sys.argv[1], sys.argv[2]
badge = np.asarray(Image.open(badge_path).convert('RGBA'), np.float32) / 255
YELLOW = np.array([1.0, 0.84, 0.10])

def tile(size):
    SS = 4; S = size * SS
    yy, xx = (np.mgrid[0:S, 0:S].astype(np.float32) + 0.5) / S
    # rounded square
    r = 0.2; inset = 0.02
    qx = np.maximum(np.abs(xx - 0.5) - (0.5 - inset - r), 0); qy = np.maximum(np.abs(yy - 0.5) - (0.5 - inset - r), 0)
    dist = np.hypot(qx, qy) - r                       # <0 inside
    inside = (dist < 0).astype(np.float32)
    # dark ground, a cyan glow in the middle
    ground = np.array([0.02, 0.06, 0.09]) * (1 - yy[..., None] * 0.6) + np.array([0.01, 0.02, 0.03]) * yy[..., None]
    glow = np.exp(-((xx - 0.5) ** 2 + (yy - 0.47) ** 2) / 0.09)[..., None]
    rgb = ground + np.array([0.05, 0.32, 0.42]) * glow * 0.8
    # neon edge: a yellow band just inside the edge, with a soft inner glow
    edge_w = max(0.035, 1.6 / size)
    band = ((dist > -edge_w) & (dist < 0)).astype(np.float32)
    inner_glow = np.exp(-np.clip(-dist - edge_w, 0, None) / 0.05)[..., None] * 0.35
    rgb = rgb * (1 - band[..., None]) + YELLOW * band[..., None]
    rgb = rgb + YELLOW * inner_glow * (1 - band[..., None]) * inside[..., None]
    # the badge, big on small icons so it still reads
    frac = 0.80 if size >= 64 else 0.86
    n = int(S * frac); off = (S - n) // 2
    b = cv2.resize(badge, (n, n), interpolation=cv2.INTER_AREA)
    ba = np.zeros((S, S), np.float32); ba[off:off + n, off:off + n] = b[..., 3]
    brgb = np.zeros((S, S, 3), np.float32); brgb[off:off + n, off:off + n] = b[..., :3]
    # yellow halo round the badge
    halo = cv2.GaussianBlur(ba, (0, 0), S * 0.035) * 1.3
    rgb = rgb + YELLOW * np.clip(halo, 0, 1)[..., None] * 0.55 * inside[..., None]
    rgb = rgb * (1 - ba[..., None]) + brgb * ba[..., None]
    out = np.dstack([np.clip(rgb, 0, 1) * inside[..., None], inside])
    out = cv2.resize(out, (size, size), interpolation=cv2.INTER_AREA)
    a = out[..., 3:]
    im = np.dstack([out[..., :3] / np.clip(a, 1e-4, 1), a])
    return Image.fromarray((np.clip(im, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')

sizes = [256, 128, 64, 48, 32, 16]
pngs = []
for s in sizes:
    im = tile(s)
    if s == 256: im.save(os.path.join(assets, 'unplugged_256.png'))
    b = io.BytesIO(); im.save(b, 'PNG'); pngs.append(b.getvalue())
head = struct.pack('<HHH', 0, 1, len(sizes)); off = 6 + 16 * len(sizes); dirs = b''
for s, d in zip(sizes, pngs):
    dirs += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(d), off); off += len(d)
open(os.path.join(assets, 'unplugged.ico'), 'wb').write(head + dirs + b''.join(pngs))
print('icon:', sizes)
