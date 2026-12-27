"""The public release's own icon: ØMEN's hand-drawn lightning bolt with a rough
silver line round it, breaking out of a black tile with the same rough line.
Nothing in it comes from the game.

    draw_emblem.py ASSETS_DIR

Reads ASSETS_DIR/drawn/bolt.png. Writes unplugged_256.png,
unplugged.ico (256 to 16), switch_icon.jpg (256, square) and the pictures of android/res (the bolt inside the launcher's shape).
"""
import io
import os
import struct
import sys

import cv2
import numpy as np
from PIL import Image

out = sys.argv[1]
N = 1024
INK, YELLOW = (0.016, 0.024, 0.030), (1.0, 0.84, 0.10)
yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
bolt = Image.open(os.path.join(out, 'drawn', 'bolt.png')).convert('RGBA')


def noise(scale, seed):
    r = np.random.default_rng(seed).normal(0, 1, (max(3, int(N / scale)),) * 2).astype(np.float32)
    v = cv2.resize(r, (N, N), interpolation=cv2.INTER_CUBIC)
    return v / np.abs(v).max()


def step(d, soft=1.6):
    return np.clip(0.5 - d / soft, 0, 1)


def tile_distance(inset, r):
    q = lambda a: np.maximum(np.abs(a - N / 2) - (N / 2 - inset - r), 0)
    return np.hypot(q(xx), q(yy)) - r


def over(im, colour, a):
    a = np.clip(a, 0, 1)[..., None]
    under = im[..., 3:].copy()
    total = a + under * (1 - a)
    colour = np.asarray(colour, np.float32)
    im[..., :3] = (colour * a + im[..., :3] * under * (1 - a)) / np.maximum(total, 1e-6)
    im[..., 3:] = total


# Silver, from white to grey and back.
t = np.clip((xx + yy) / (2 * N) + 0.18 * noise(420, 3), 0, 1)
silver = (0.50 + 0.48 * (0.5 + 0.5 * np.cos(t * 2 * np.pi * 1.15)))[..., None] * np.array([0.98, 0.99, 1.0], np.float32)


def rough_line(d, half, wander, grain):
    """A stroke along d = 0: it wanders, its width changes, its edge is torn
    and it runs dry in places."""
    d = d + wander * noise(210, 5) + wander * 0.45 * noise(70, 6)
    w = half * (1 + 0.38 * noise(150, 7) + 0.18 * noise(45, 8)) + grain * noise(9, 9)
    dry = noise(5, 10) * 0.6 + noise(120, 12)
    return step(np.abs(d) - w, 2.2) * np.where(dry > 0.62, 0.25, 1)


def place(art, w, h, cy=0.5):
    k = min(w * N / art.width, h * N / art.height)
    a = art.resize((int(art.width * k), int(art.height * k)), Image.LANCZOS)
    c = Image.new('RGBA', (N, N))
    c.paste(a, (int(N / 2 - a.width / 2), int(cy * N - a.height / 2)))
    return np.asarray(c, np.float32) / 255


def sticker(im, w, h, cy=0.5, solid=False):
    b = place(bolt, w, h, cy)
    shape = (b[..., 3] > 0.5).astype(np.uint8)
    d = cv2.distanceTransform(1 - shape, cv2.DIST_L2, 5)
    if solid:   # small: the outlines would be too thin
        over(im, INK, step(d - 70))
        over(im, YELLOW, np.maximum(b[..., 3], step(d - 14)))
        return
    k = h / 0.82
    over(im, INK, step(d - 80 * k + 4 * noise(60, 14)))
    over(im, (1, 0.75, 0), cv2.GaussianBlur(b[..., 3], (0, 0), 16) * 0.55 * step(d - 31 * k))
    over(im, silver, rough_line(d - 46 * k, 15 * k, 7 * k, 3))
    over(im, b[..., :3], b[..., 3])


def picture(im, size):
    return Image.fromarray((im.clip(0, 1) * 255).astype(np.uint8)).resize((size, size), Image.LANCZOS)


def blank():
    return np.zeros((N, N, 4), np.float32)


def icon(small):
    im = blank()
    d = tile_distance(70, 190)
    if small:
        d = tile_distance(20, 200)
        over(im, INK, step(d))
        over(im, (0.86, 0.87, 0.88), step(np.abs(tile_distance(62, 160)) - 24))
        sticker(im, 0.70, 0.70, solid=True)
        return im
    over(im, INK, step(d))
    over(im, silver, rough_line(tile_distance(112, 152), 15, 9, 3) * step(d))
    sticker(im, 0.84, 0.82)
    return im


large, small = icon(False), icon(True)
sizes = [256, 128, 64, 48, 32, 16]
images = [picture(large if s > 32 else small, s) for s in sizes]
images[0].save(os.path.join(out, 'unplugged_256.png'))
blobs = []
for im in images:
    b = io.BytesIO()
    im.save(b, 'PNG')
    blobs.append(b.getvalue())
with open(os.path.join(out, 'unplugged.ico'), 'wb') as f:
    f.write(struct.pack('<HHH', 0, 1, len(blobs)))
    at = 6 + 16 * len(blobs)
    for s, b in zip(sizes, blobs):
        f.write(struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(b), at))
        at += len(b)
    for b in blobs:
        f.write(b)

# The Switch: a full square.
im = blank()
over(im, INK, np.ones((N, N), np.float32))
over(im, silver, rough_line(tile_distance(58, 95), 17, 9, 3))
sticker(im, 0.86, 0.86)
picture(im, 256).convert('RGB').save(os.path.join(out, 'switch_icon.jpg'), quality=94)

# Android: the launcher cuts the tile's shape, whichever it likes, so there is
# no line to be cut off: the bolt, inside the middle 66 of 108, on a blue glow
# with a grain.
BLUE = np.array([0.10, 0.36, 0.72], np.float32)
glow = np.clip(1 - np.hypot(xx - N / 2, yy - N / 2) / (0.46 * N), 0, 1)
glow = (glow * glow * (3 - 2 * glow))[..., None]
grain = np.random.default_rng(4).normal(0, 1, (N // 3 + 1,) * 2).astype(np.float32)
grain = cv2.GaussianBlur(cv2.resize(grain, (N, N), interpolation=cv2.INTER_NEAREST), (0, 0), 1.0)[..., None]
back = np.array([0.004, 0.008, 0.016], np.float32) + BLUE * 1.15 * glow
back = np.clip(back * (1 + 0.24 * grain) + 0.006 * grain, 0, 1)
back = np.dstack([back, np.ones((N, N), np.float32)])
front = blank()
sticker(front, 0.50, 0.50)
single = blank()
over(single, (1, 1, 1), place(bolt, 0.50, 0.50)[..., 3])


def cut(round_share):
    """What a launcher without shapes of its own shows."""
    im = back.copy()
    over(im, front[..., :3] , front[..., 3])
    e = N // 6
    im = cv2.resize(im[e:N - e, e:N - e], (N, N), interpolation=cv2.INTER_CUBIC)
    im[..., 3] *= step(tile_distance(24, round_share * N))
    return im


res = os.path.join(out, 'android', 'res')
for density, scale in (('mdpi', 1), ('hdpi', 1.5), ('xhdpi', 2), ('xxhdpi', 3), ('xxxhdpi', 4)):
    folder = os.path.join(res, 'mipmap-' + density)
    os.makedirs(folder, exist_ok=True)
    for name, im, size in (('background', back, 108), ('foreground', front, 108), ('monochrome', single, 108)):
        im = picture(im, round(size * scale))
        (im.convert('RGB') if name == 'background' else im).save(os.path.join(folder, 'ic_launcher_%s.png' % name))
    picture(cut(0.22), round(48 * scale)).save(os.path.join(folder, 'ic_launcher.png'))
    picture(cut(0.476), round(48 * scale)).save(os.path.join(folder, 'ic_launcher_round.png'))
xml = '<?xml version="1.0" encoding="utf-8"?>\n'
os.makedirs(os.path.join(res, 'mipmap-anydpi-v26'), exist_ok=True)
for name in ('ic_launcher.xml', 'ic_launcher_round.xml'):
    with open(os.path.join(res, 'mipmap-anydpi-v26', name), 'w', encoding='utf-8', newline='\n') as f:
        f.write(xml + '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
                '    <background android:drawable="@mipmap/ic_launcher_background" />\n'
                '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
                '    <monochrome android:drawable="@mipmap/ic_launcher_monochrome" />\n'
                '</adaptive-icon>\n')
os.makedirs(os.path.join(res, 'values'), exist_ok=True)
with open(os.path.join(res, 'values', 'ic_launcher_background.xml'), 'w', encoding='utf-8', newline='\n') as f:
    f.write(xml + '<resources>\n    <color name="ic_launcher_background">#040608</color>\n</resources>\n')
print('wrote', out)
