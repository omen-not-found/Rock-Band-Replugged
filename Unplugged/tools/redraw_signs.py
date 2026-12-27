"""Re-letters two venue signs at 8x: the sign itself comes from the soft ML
upscale, the old blurry letters are painted out and each line is set again
in type, stretched to the original line's exact box.

    redraw_signs.py VARIANTS_DIR OUT_DIR
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
DUMPS = [ROOT / d for d in ('texture_dump_play', 'texture_dump', 'texture_dump3')]
S = 8
# key: (lines top to bottom, ink is dark?, ink colour)
SIGNS = {
    '00000000ba558a67b9d3fced': (['AIR WILL BE TAKEN', 'OUT OF TIRES', 'LICENSE PLATES REMOVED', '— FROM —',
                                  'UNAUTHORIZED PARKERS'], True, (38, 30, 18)),
    '000000006b5867c9aa2e53d4': (['HAPPY', 'HOUR'], False, (226, 214, 186)),
}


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


def font():
    f = ImageFont.truetype('C:/Windows/Fonts/bahnschrift.ttf', 300)
    try:
        f.set_variation_by_name('Bold Condensed')
    except Exception:
        pass
    return f


def text_box(text, w, h):
    f = font()
    l, t, r, b = f.getbbox(text)
    img = Image.new('L', (r - l + 20, b - t + 20), 0)
    ImageDraw.Draw(img).text((10 - l, 10 - t), text, font=f, fill=255)
    img = img.crop(img.getbbox())
    return img.resize((max(1, w), max(1, h)), Image.LANCZOS)


def sign(key, variants, out):
    lines, dark, ink = SIGNS[key]
    o = np.asarray(original(key).convert('L')).astype(float)
    h, w = o.shape
    # ink: pixels well away from the local paper tone
    paper = np.asarray(Image.fromarray(o.astype(np.uint8)).filter(ImageFilter.MedianFilter(9))).astype(float)
    m = (paper - o > 28) if dark else (o - paper > 22)
    m[:2, :] = m[-2:, :] = False
    m[:, :2] = m[:, -2:] = False
    rows = np.where(m.sum(1) >= 2)[0]
    bands, cur = [], [rows[0]]
    for y in rows[1:]:
        if y <= cur[-1] + 1: cur.append(y)
        else: bands.append(cur); cur = [y]
    bands.append(cur)
    bands = [b for b in bands if len(b) >= 2]
    # merge to the expected number of lines (closest gaps first)
    while len(bands) > len(lines):
        gaps = [bands[i + 1][0] - bands[i][-1] for i in range(len(bands) - 1)]
        i = int(np.argmin(gaps)); bands[i] = bands[i] + bands[i + 1]; del bands[i + 1]
    base = Image.open(variants / key / 'a.png').convert('RGB')
    if not dark:
        # light letters on a flat panel: paint out each line's whole box
        boxed = np.zeros_like(m)
        for band in bands:
            y0, y1 = band[0], band[-1] + 1
            cols = np.where(m[y0:y1].any(0))[0]
            boxed[max(0, y0 - 1):y1 + 1, max(0, cols[0] - 1):cols[-1] + 2] = True
        m_paint = boxed
    else:
        m_paint = m
    big = np.asarray(Image.fromarray((m_paint * 255).astype(np.uint8)).resize((w * S, h * S), Image.NEAREST)) > 0
    big = np.asarray(Image.fromarray((big * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(11))) > 0
    if dark:
        canvas = fill(base, big, 14).convert('RGBA')
    elif True:
        # light letters on an oval panel: the panel is drawn again, an
        # ellipse fitted to the panel's pixels with its own top-to-bottom
        # colour gradient (letters left out of the colour)
        rgb = np.asarray(original(key).convert('RGB')).astype(float)
        sat = rgb.max(2) - rgb.min(2)
        panel = (sat < 70) & (rgb.mean(2) > 110)
        ys, xs = np.where(panel)
        cy, cx = ys.mean(), xs.mean()
        ry = np.sqrt(4 * ((ys - cy) ** 2).mean()) * 1.02
        rx = np.sqrt(4 * ((xs - cx) ** 2).mean()) * 1.02
        plain = panel & ~m
        top = rgb[plain & (np.arange(h)[:, None] < cy)].mean(0)
        bottom = rgb[plain & (np.arange(h)[:, None] >= cy)].mean(0)
        Y, X = (np.mgrid[0:h * S, 0:w * S] + 0.5) / S
        inside = ((X - cx) / rx) ** 2 + ((Y - cy) / ry) ** 2
        alpha = np.clip((1.0 - inside) * rx * S / 2.0, 0, 1)[..., None]
        t = np.clip((Y - (cy - ry)) / (2 * ry), 0, 1)[..., None]
        col = top * (1 - t) + bottom * t
        arr = np.asarray(base).astype(float) * (1 - alpha) + col * alpha
        canvas = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8)).convert('RGBA')
    else:
        # a flat panel: the painted-out boxes take the panel's own colour,
        # the median of what lies just above and below the text
        # smooth fill in floating point: blur(colour x known) / blur(known),
        # wide enough to reach the middle of the boxes
        arr = np.asarray(base).astype(np.float32)
        known = (~big).astype(np.float32)
        def box(a, r, axis):
            pad = [(0, 0), (0, 0)]; pad[axis] = (r + 1, r)
            c = np.cumsum(np.pad(a, pad, mode='edge'), axis=axis)
            hi = np.take(c, range(2 * r + 1, c.shape[axis]), axis=axis)
            lo = np.take(c, range(0, c.shape[axis] - 2 * r - 1), axis=axis)
            return (hi - lo) / (2 * r + 1)

        def blur(a):  # three box passes: close to a Gaussian
            for _ in range(3):
                a = box(box(a, 24, 0), 24, 1)
            return a
        wk = np.maximum(blur(known), 1e-6)
        for c in range(3):
            arr[..., c][big] = (blur(arr[..., c] * known) / wk)[big]
        canvas = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8)).convert('RGBA')
    for text, band in zip(lines, bands):
        y0, y1 = band[0], band[-1] + 1
        cols = np.where(m[y0:y1].any(0))[0]
        x0, x1 = cols[0], cols[-1] + 1
        g = text_box(text, (x1 - x0) * S, (y1 - y0) * S)
        layer = Image.new('RGBA', g.size, ink + (255,))
        layer.putalpha(g.point(lambda v: int(v * 0.92)))
        canvas.alpha_composite(layer, (x0 * S, y0 * S))
    canvas.save(out / f'{key}.png')
    print(key[-8:], len(bands), 'lines found for', len(lines))


def main():
    variants, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    for k in SIGNS: sign(k, variants, out)


if __name__ == '__main__':
    main()
