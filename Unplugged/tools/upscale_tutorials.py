"""HD versions of the textures the tutorials use and the pack did not have.

    upscale_tutorials.py DUMP_DIR PACK_DIR OUT_DIR

DUMP_DIR: what UNPLUGGED_TEXTURE_DUMP wrote while the lessons ran. PACK_DIR:
the pack's folder with textures.ini; what it already covers is left alone.

The TV of the lesson titles is cut into sixteen textures, its picture into
four more (white, and colour bars). Upscaled one by one their edges would not
meet, so the whole is put together first, upscaled once and cut again.
Drawings go through the illustration model, the rest through the photo model.
Plain colours, light effects and all-black buffers are left out.
"""
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from upscale_variants import PAD, ai, padded  # noqa: E402

X = 4
# last 8 digits of the key: left, top, width on the 480x272 screen (measured on a screenshot: two are drawn
# at half their width)
TV = {'a095e9d8': (108, 0, 16), 'be84bfb8': (124, 0, 256), '0acd6ddf': (108, 64, 32), 'cd85dc23': (140, 64, 8),
      'd0967eff': (313, 64, 64), '6fc0c24a': (108, 128, 32), 'ad76d9e3': (140, 128, 8), '0f7f9f66': (313, 128, 64),
      '1b633a2c': (0, 144, 128), 'f9190a0f': (128, 144, 32), 'f83553ef': (313, 160, 64), '300137db': (128, 176, 256),
      '1c62c287': (0, 208, 256), 'fbe52c11': (256, 208, 128), '179c04e3': (384, 208, 64), 'b5c67549': (448, 208, 32)}
WHITE = {'5f7d5f5e': (0, 0, 128), '1df90154': (128, 0, 64), 'c6917dc1': (0, 128, 128), '55922882': (128, 128, 64)}
BARS = {'2549e4fe': (0, 0, 128), '183df759': (128, 0, 64), 'ae7bb7fe': (0, 128, 128), '409d8495': (128, 128, 64)}
DRAWN = {'e8f4c46c', 'd0ea29c2', 'bceb6957', 'c50e1d35', '9baa90a6', '0ef95fdf', '1c8b9db4', 'b73a1479', '3f856b89'}
# light effects and ramps: the model invents shapes in them, and smooth is what they should be
AS_IT_IS = {'be726fa4', '5d59a1da', 'ebefe8de', '148d6725', '70e96541', 'ae98494d', '9b443cd9', 'a319b477'}


def bleed(img):
    """Colour of see-through pixels taken from the nearest seen ones, so the model draws no dark rim."""
    a = np.asarray(img).astype(np.float32)
    rgb, m = a[..., :3].copy(), a[..., 3] > 8
    if m.all() or not m.any():
        return img
    for _ in range(12):
        s, n = np.zeros_like(rgb), np.zeros(m.shape, np.float32)
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            r = np.roll(m, (dy, dx), (0, 1))
            s += np.roll(rgb, (dy, dx), (0, 1)) * r[..., None]
            n += r
        new = ~m & (n > 0)
        rgb[new] = s[new] / n[new][:, None]
        m |= new
    return Image.fromarray(np.dstack([rgb, a[..., 3]]).round().astype(np.uint8), 'RGBA')


def together(size, places, files):
    out = Image.new('RGBA', size)
    for k, (x, y, w) in places.items():
        img = bleed(Image.open(files[k]).convert('RGBA'))
        out.alpha_composite(img if img.width == w else img.resize((w, img.height), Image.BOX), (x, y))
    return out


LCD = {'P': 'e99e888', 'L': '8888887', 'A': '699f999', 'Y': '9996666', '\\': '8844221', 'R': 'e99ea99', 'E': 'f88e88f',
       'W': '99999ff'}  # four dots wide, seven high


def redraw_player(img):
    """The writing on the video player under the TV: too small for the model, so set again by hand. In pixels of the
    1920 wide picture."""
    a = np.asarray(img).astype(np.float32).copy()

    def clean(x0, y0, x1, y1):
        x0, x1, y0, y1 = x0 + PAD * X, x1 + PAD * X, y0 + PAD * X, y1 + PAD * X
        left, right = a[y0:y1, x0 - 3:x0].mean(1), a[y0:y1, x1:x1 + 3].mean(1)
        t = np.linspace(0, 1, x1 - x0)[None, :, None]
        a[y0:y1, x0:x1] = left[:, None] * (1 - t) + right[:, None] * t

    a[927 + PAD * X:956 + PAD * X, 465 + PAD * X:628 + PAD * X, :3] = 1, 2, 3
    icons = {3: 'dot', 63: 'stop', 119: 'back', 168: 'play', 228: 'on', 279: 'out'}
    for x in icons:
        y = round(994.5 - x * 0.02)  # the player stands a little askew
        clean(max(x - 17, 0), y - 8, x + 17, y + 9)
    n = 4
    big = Image.fromarray(a.round().astype(np.uint8), 'RGBA').resize((img.width * n, img.height * n), Image.LANCZOS)
    d = ImageDraw.Draw(big)
    p = lambda *q: [((x + PAD * X) * n, (y + PAD * X) * n) for x, y in q]
    for i, c in enumerate('PLAY\\REW'):
        for r, row in enumerate(LCD[c]):
            for b in range(4):
                if int(row, 16) >> (3 - b) & 1:
                    x, y = 468 + i * 19.6 + b * 3.9, 928.5 + r * 3.5 - i * 0.2
                    d.rectangle(p((x, y), (x + 3.5, y + 3.1)), fill=(8, 134, 146, 255))
    ink = (4, 5, 6, 255)
    tri = lambda x, s: d.polygon(p((x - 5 * s, y - 5.5), (x + 5 * s, y), (x - 5 * s, y + 5.5)), fill=ink)
    for x, what in icons.items():
        y = 994.5 - x * 0.02
        if what == 'dot':
            d.ellipse(p((x - 5.5, y - 5.5), (x + 5.5, y + 5.5)), fill=ink)
        elif what == 'stop':
            d.rectangle(p((x - 5.5, y - 5.5), (x + 5.5, y + 5.5)), fill=ink)
        elif what == 'play':
            tri(x, 1.2)
        elif what == 'out':
            d.polygon(p((x - 6.5, y + 2), (x, y - 5.5), (x + 6.5, y + 2)), fill=ink)
            d.rectangle(p((x - 6.5, y + 3.5), (x + 6.5, y + 5.5)), fill=ink)
        else:
            s = 1 if what == 'on' else -1
            tri(x - 5, s)
            tri(x + 5, s)
    return big.resize(img.size, Image.LANCZOS)


def main():
    dump, pack, out = map(Path, sys.argv[1:4])
    out.mkdir(parents=True, exist_ok=True)
    have = {p.stem.lower() for p in pack.rglob('*') if p.is_file()}
    have |= set(re.findall(r'\b[0-9a-f]{24}\b', (pack / 'textures.ini').read_text(encoding='utf-8').lower()))
    files, twins = {}, {}
    for p in sorted(dump.glob('*.png')):
        if p.stem.lower() not in have:
            files.setdefault(p.stem[-8:], p)
            twins.setdefault(p.stem[-8:], []).append(p.stem)
    photo, drawn, cut = {}, {}, {}
    for name, size, places in (('tv', (480, 272), TV), ('white', (192, 160), WHITE), ('bars', (192, 160), BARS)):
        if all(k in files for k in places):
            photo[name] = padded(bleed(together(size, places, files)))
            cut[name] = places
        else:
            print(name, 'not complete:', [k for k in places if k not in files])
    done = {k for places in (TV, WHITE, BARS) for k in places}
    left = []
    for k, p in files.items():
        if k in done:
            continue
        img = Image.open(p).convert('RGBA')
        a = np.asarray(img).astype(int)
        seen = a[a[..., 3] > 8]
        if k in AS_IT_IS or not len(seen) or (np.ptp(seen[:, :3], axis=0).max() < 6 and np.ptp(a[..., 3]) < 6) or min(img.size) < 8:
            left.append(k)
            continue
        # The wall with vines: a grain of dither the photo model turns into a knitted pattern.
        r, g, b = seen[:, :3].mean(axis=0)
        wall = img.size == (64, 64) and 90 < g < 150 and abs(r - g) < 14 and 4 < g - b < 40
        (drawn if k in DRAWN or wall else photo)[k] = padded(bleed(img))
    big = {**ai(photo, 'realesrgan-x4plus', 1), **ai(drawn, 'realesrgan-x4plus-anime', 1)}

    if 'tv' in big:
        big['tv'] = redraw_player(big['tv'])

    def save(k, img):
        for full in twins[k]:
            img.save(out / f'{full}.png')

    n = 0
    for name, img in big.items():
        if name in cut:
            for k, (x, y, w) in cut[name].items():
                full, h = Image.open(files[k]).size
                x, y = (x + PAD) * X, (y + PAD) * X
                piece = img.crop((x, y, x + w * X, y + h * X))
                save(k, piece if w == full else piece.resize((full * X, h * X), Image.LANCZOS))
                n += 1
        else:
            w, h = img.size
            save(name, img.crop((PAD * X, PAD * X, w - PAD * X, h - PAD * X)))
            n += 1
    print(n, 'made; left as they are:', ' '.join(left))


if __name__ == '__main__':
    main()
