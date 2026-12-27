"""Cleans the Steam hero made by make_steam_art.py: the title screen darkens its
edges in hard steps, which show as straight lines, and one tentacle's texture has
black dashes along its sides.

    clean_steam_hero.py HERO_3840x1240 OUT_DIR
"""
import sys

import cv2
import numpy as np
from PIL import Image


def ramp(width):
    """1 at the seam, falling smoothly to 0 over `width` pixels."""
    t = np.linspace(0, 1, width)
    return 1 - t * t * (3 - 2 * t)


def step(near, far, usable):
    """The usual brightness ratio across a seam, over pixels lit on both sides."""
    r = near.sum(-1) / np.maximum(far.sum(-1), 1)
    keep = usable & (far.sum(-1) > 20) & (r > 0.4) & (r < 4)
    return float(np.median(r[keep]))


def main():
    source, out = sys.argv[1:3]
    a = np.asarray(Image.open(source).convert('RGB')).astype(np.float32)
    h, w, _ = a.shape

    # The row where the dark band along the top ends; it lies over everything.
    seam = 122
    k = step(a[seam + 3], a[seam - 4], a[seam - 4].sum(-1) > 60)
    print('top band', round(k, 3))
    gain = np.ones((h, 1), np.float32)
    gain[:seam, 0] = 1 + (k - 1) * ramp(seam)[::-1]
    a *= gain[..., None]

    # The columns: only the backdrop and the red coral lie under these bands.
    for x, side, width in ((776, -1, 700), (3056, 1, 700), (576, -1, 420), (3256, 1, 420)):
        r, g, b = a[..., 0], a[..., 1], a[..., 2]
        backdrop = (b > g * 1.2) & (r < 0.18 * b + 3) & (a.sum(-1) < 170)
        coral = (r > 3 * g) & (r > 3 * b)
        if x in (576, 3256):
            # The light tentacles in front, with the dark marks inside them.
            light = ((b > 88) & (r < b)).astype(np.uint8)
            light = cv2.morphologyEx(light, cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
            light = cv2.morphologyEx(light, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (31, 31)))
            light = cv2.dilate(light, np.ones((5, 5), np.uint8)) > 0
            backdrop &= ~light
            coral &= ~light
        m = (backdrop | coral).astype(np.float32)
        m = cv2.GaussianBlur(cv2.morphologyEx(m, cv2.MORPH_OPEN, np.ones((3, 3))), (0, 0), 1.2)
        far, near = (a[:, x - 4], a[:, x + 3]) if side < 0 else (a[:, x + 3], a[:, x - 4])
        k = step(near, far, m[:, x - 4 if side < 0 else x + 3] > 0.8)
        print('column', x, round(k, 3))
        width = min(width, x if side < 0 else w - x)
        gain = np.ones(w, np.float32)
        if side < 0: gain[x - width:x] = 1 + (k - 1) * ramp(width)[::-1]
        else: gain[x:x + width] = 1 + (k - 1) * ramp(width)
        a *= (1 + (gain[None, :] - 1) * m)[..., None]
    a = np.clip(a, 0, 255).astype(np.uint8)

    # The dashes: everything close around the tentacle is painted from the backdrop.
    x0, y0, x1, y1 = 2590, 0, 3420, 480
    part = a[y0:y1, x0:x1].copy()
    r, b = part[..., 0].astype(int), part[..., 2].astype(int)
    body = ((r >= 14) & (b > 50) & (r * 2 < b)).astype(np.uint8)
    body = cv2.morphologyEx(body, cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
    n, label, stat, _ = cv2.connectedComponentsWithStats(body)
    body = (label == 1 + int(np.argmax(stat[1:, cv2.CC_STAT_AREA]))).astype(np.uint8)
    contours, _ = cv2.findContours(body, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
    body = cv2.drawContours(np.zeros_like(body), contours, -1, 1, -1)
    body = (cv2.GaussianBlur(body.astype(np.float32), (0, 0), 7) > 0.5).astype(np.uint8) | \
        cv2.erode(body, np.ones((3, 3), np.uint8)) * (np.arange(x0, x1) < 2800).astype(np.uint8)[None]
    around = cv2.dilate(body, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (57, 57)))
    front = (part[..., 1] > part[..., 2] * 1.1) & (part[..., 1] > 25)
    around[front] = 0
    clean = cv2.inpaint(part, around, 5, cv2.INPAINT_TELEA)
    soft = cv2.GaussianBlur(body.astype(np.float32), (0, 0), 1.0)[..., None]
    a[y0:y1, x0:x1] = np.where(around[..., None] > 0, part * soft + clean * (1 - soft), part).astype(np.uint8)

    big = Image.fromarray(a)
    big.save(f'{out}/hero_3840x1240.png')
    big.resize((1920, 620), Image.LANCZOS).save(f'{out}/hero_1920x620.png')


if __name__ == '__main__':
    main()
