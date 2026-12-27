"""Redraws the multiplier badges (2x, 3x, 4x, 5x, 8x, 11x) and the two plain
discs at 8x: the badge's shading comes from the clean-line ML upscale, the
numbers are set again in type at exactly the original's place and size.

    redraw_badges.py VARIANTS_DIR OUT_DIR
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
DUMPS = [ROOT / d for d in ('texture_dump_play', 'texture_dump', 'texture_dump3')]
FONT = 'C:/Windows/Fonts/arialbd.ttf'
S = 8
BADGES = ['000000001947bc7b7c35eab9', '0000000020da1645b3a5eaef', '000000002a49bd53943be43a',
          '0000000082756611b40b4896', '000000009d42144a77fa35f9', '00000000ffc6deb4362ccd84']
TEXT = {'1947bc7b7c35eab9': ('2', 'x'), '20da1645b3a5eaef': ('5', 'x'), '2a49bd53943be43a': ('11', 'x'),
        '82756611b40b4896': ('8', 'x'), '9d42144a77fa35f9': ('4', 'x'), 'ffc6deb4362ccd84': ('3', 'x')}
DISCS = ['000000007188459d4dc4c087', '00000000d408df1cc189b587']


def original(key):
    for d in DUMPS:
        p = d / f'{key}.png'
        if p.exists():
            return Image.open(p).convert('RGBA')
    raise FileNotFoundError(key)


def fill(img, mask, radius):
    a = np.asarray(img).astype(np.float32)
    valid = (~mask).astype(np.float32)
    w = np.asarray(Image.fromarray((valid * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(radius))).astype(np.float32) / 255
    for c in range(3):
        ch = np.asarray(Image.fromarray(np.clip(a[..., c] * valid, 0, 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(radius))).astype(np.float32)
        a[..., c][mask] = (ch / np.maximum(w, 1e-3))[mask]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def glyph(text, box):
    """`text` in white, stretched to fill box (x0, y0, x1, y1) exactly."""
    font = ImageFont.truetype(FONT, 400)
    l, t, r, b = font.getbbox(text)
    img = Image.new('L', (r - l + 20, b - t + 20), 0)
    ImageDraw.Draw(img).text((10 - l, 10 - t), text, font=font, fill=255)
    img = img.crop(img.getbbox())
    w, h = box[2] - box[0], box[3] - box[1]
    return img.resize((max(1, w), max(1, h)), Image.LANCZOS)


def badge(key, variants, out):
    o = original(key)
    a = np.asarray(o.convert('L')).astype(int)
    h, w = a.shape
    yy, xx = np.mgrid[0:h, 0:w]
    inside = (xx - 31.5) ** 2 + (yy - 32) ** 2 < 22 ** 2
    white = (a > 200) & inside
    # the numbers' boxes: columns split where no white is found
    cols = np.where(white.any(0))[0]
    groups, cur = [], [cols[0]]
    for c in cols[1:]:
        if c == cur[-1] + 1: cur.append(c)
        else: groups.append(cur); cur = [c]
    groups.append(cur)
    boxes = []
    for g in groups:
        m = white[:, g[0]:g[-1] + 1]
        ys = np.where(m.any(1))[0]
        boxes.append((g[0], ys[0], g[-1] + 1, ys[-1] + 1))
    number, x = TEXT[key[-16:]]
    # the last group is the x; the others are the number's digits
    nb = (boxes[0][0], min(b[1] for b in boxes[:-1]), boxes[-2][2], max(b[3] for b in boxes[:-1]))
    xb = boxes[-1]
    base = Image.open(variants / key / 'b.png').convert('RGB')
    big_white = np.asarray(Image.fromarray((white * 255).astype(np.uint8)).resize((w * S, h * S), Image.NEAREST)) > 0
    big_white = np.asarray(Image.fromarray((big_white * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(13))) > 0
    clean = fill(base, big_white, 18)
    canvas = clean.convert('RGBA')
    for text, b in ((number, nb), (x, xb)):
        box = tuple(v * S for v in b)
        g = glyph(text, box)
        white_layer = Image.new('RGBA', g.size, (255, 255, 255, 255))
        white_layer.putalpha(g)
        canvas.alpha_composite(white_layer, (box[0], box[1]))
    # the strip along the top is flat colour: keep it exact
    strip = o.crop((0, 0, w, 3)).resize((w * S, 3 * S), Image.NEAREST)
    canvas.paste(strip, (0, 0))
    canvas.convert('RGBA').save(out / f'{key}.png')


def disc(key, out):
    """A round soft disc: its colour and alpha as functions of the distance
    from its centre, measured on the original and drawn smooth at 8x."""
    o = np.asarray(original(key)).astype(np.float32)
    h, w = o.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    al = o[..., 3]
    cx, cy = (xx * al).sum() / al.sum(), (yy * al).sum() / al.sum()
    r = np.hypot(xx - cx, yy - cy)
    # mean colour and alpha per 1-pixel ring, empty rings skipped, then
    # interpolated: the centre takes the innermost ring's value
    centres, prof = [], []
    for b0 in np.arange(0, max(h, w), 1.0):
        m = (r >= b0) & (r < b0 + 1.0)
        if m.sum() >= 3:
            centres.append(r[m].mean()); prof.append(o[m].mean(0))
    centres, prof = np.array(centres), np.array(prof)
    Y, X = (np.mgrid[0:h * S, 0:w * S] + 0.5) / S
    R = np.hypot(X - cx, Y - cy)
    out_img = np.stack([np.interp(R, centres, prof[:, c]) for c in range(4)], -1)
    Image.fromarray(np.clip(out_img, 0, 255).astype(np.uint8), 'RGBA').save(out / f'{key}.png')


def main():
    variants, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    for k in BADGES: badge(k, variants, out); print('badge', k[-8:])
    for k in DISCS: disc(k, out); print('disc', k[-8:])


if __name__ == '__main__':
    main()
