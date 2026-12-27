"""Redraws single letters of the New Rocker sheets (117 headings, 589 small
descriptions) that retype_atlas.ps1 fits badly: it stands each letter on the
bottom of the original's box, so a letter whose original had a hanging leg (K,
M, R, X, f, h) sits below the line, and one with a long tail (L, J) is squeezed
to make room for it. Here every letter gets one size and one baseline.

N's tail is cut to a point. L keeps New Rocker's stem and takes the foot of its E; J is that L mirrored.
All three get their own spacing and kerning in the .metrics file. Run it after
retype_atlas.ps1 and kerning_tables.py.

usage: fit_letters.py <disc.iso> <font.ttf> <pack in> <out dir> <letters for 117> [<letters for 589>]
"""
import mmap, os, struct, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

H, SMALL = '00000000355169899b989b89', '00000000e93d1e699948f5e6'
UP = 23.0 / 789.0    # source pixels a font unit: New Rocker's E as tall as the original's
SMALL_N = (92, 53, 7, 8)  # its box (atlas589.csv 142): not in the .metrics file
LINE = 30.0          # the bottom of the headings' E, from the top of the text line


def records(iso):
    """The headings' letter table on the disc: character -> its records."""
    with open(iso, 'rb') as f:
        m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        at = m.find(struct.pack('<HHH', 76, 428, 97))
        if at < 0:
            raise SystemExit('the headings letter table is not on this disc')
        out = {}
        for step in (16, -16):
            q = at if step > 0 else at - 16
            while True:
                r = struct.unpack('<HHHHBBbBBBH', m[q:q + 16])
                if r[5] != 39:
                    break
                out.setdefault(r[0], []).append(r)
                q += step
        return out


class Glyphs:
    def __init__(self, ttf):
        self.font = ImageFont.truetype(ttf, 1000)

    def raw(self, ch):
        im = Image.new('L', (1500, 1700), 0)
        ImageDraw.Draw(im).text((300, 1100), ch, font=self.font, fill=255, anchor='ls')
        return np.asarray(im).copy()

    def get(self, ch):
        """Picture, left bearing, advance (font units); the E's bottom is y=1143."""
        if ch == 'N':
            # Its long tail cut to a point, as V and H end.
            im = Image.fromarray(self.raw('N'))
            ImageDraw.Draw(im).polygon([(655, 1060), (775, 1060), (895, 1185), (950, 1085), (1100, 1085),
                                        (1499, 1085), (1499, 1699), (655, 1699)], fill=0)
            return np.asarray(im).copy(), -10, 775
        if ch not in 'LJ':
            a = self.raw(ch)
            return a, int(np.where(a.any(0))[0][0]) - 300, self.font.getlength(ch)
        a, e = self.raw('L'), self.raw('E')
        a[760:] = e[760:]
        a[760:846, 557:770] = 0
        for y in range(700, 830):      # the two stems differ by a few units
            r = int(563 - 6 * (y - 700) / 130)
            a[y, 450:r] = 255
            a[y, r + 1:770] = 0
        return (a, 23, 575) if ch == 'L' else (a[:, ::-1], 23, 575)


def narrowed(a, s):
    """A letter at s times its width with strokes as thick as before: only the
    space inside and between them gets narrower, as in a condensed font."""
    ink = a > 110
    edge = np.diff(np.pad(ink.astype(np.int8), ((0, 0), (1, 1))), axis=1)
    runs = np.where(edge < 0)[1] - np.where(edge > 0)[1]
    lost = int(round((1 - s) * np.median(runs)))
    width = int(round(a.shape[1] * s))
    if lost < 2 or width - lost < 8:
        return a
    thin = np.asarray(Image.fromarray(a).resize((width - lost, a.shape[0]), Image.LANCZOS))
    out = np.zeros((a.shape[0], width), np.uint8)
    for i in range(lost + 1):
        np.maximum(out[:, i:i + thin.shape[1]], thin, out=out[:, i:i + thin.shape[1]])
    return out


def draw(sheet, k, x, y, w, h, glyph, left, top, gw, gh):
    """Clears the box and draws the glyph (source pixels), kept inside it."""
    a = Image.fromarray(glyph)
    a = a.crop(a.getbbox())
    s = gw / gh * a.height / a.width
    if s < 0.98:
        a = Image.fromarray(narrowed(np.asarray(a), s))
    big = 8
    pic = Image.new('L', ((w + 2) * k * big, (h + 2) * k * big), 0)
    a = a.resize((round(gw * k * big), round(gh * k * big)), Image.LANCZOS)
    pic.paste(a, (round((left + 1) * k * big), round((top + 1) * k * big)))
    pic = np.asarray(pic.resize(((w + 2) * k, (h + 2) * k), Image.BOX)).copy()
    edge = round(0.5 * k)              # the game reads about half a pixel round the box
    pic[:edge] = pic[-edge:] = 0
    pic[:, :edge] = pic[:, -edge:] = 0
    x0, y0 = (x - 1) * k, (y - 1) * k
    cx, cy = max(0, -x0), max(0, -y0)
    pic = pic[cy:, cx:]
    x0, y0 = x0 + cx, y0 + cy
    part = sheet[y0:y0 + pic.shape[0], x0:x0 + pic.shape[1]]
    pic = pic[:part.shape[0], :part.shape[1]]
    part[..., :3] = 255
    part[..., 3] = pic


def main():
    iso, ttf, pack, out = sys.argv[1:5]
    letters, small = sys.argv[5], sys.argv[6] if len(sys.argv) > 6 else ''
    g = Glyphs(ttf)
    os.makedirs(os.path.join(out, 'fonts'), exist_ok=True)
    recs = records(iso)
    o = g.raw('o'); rows = np.where(o.any(1))[0]
    low, low_line = 15.0 / (rows[-1] + 1 - rows[0]), rows[-1] + 1

    def lines(key):
        with open(os.path.join(pack, 'fonts', key + '.metrics'), encoding='utf-8', newline='') as f:
            return f.read().split('\n')

    def save(key, sheet, text):
        Image.fromarray(sheet, 'RGBA').save(os.path.join(out, key + '.png'))
        with open(os.path.join(out, 'fonts', key + '.metrics'), 'w', encoding='utf-8', newline='') as f:
            f.write('\n'.join(text))

    sheet = np.asarray(Image.open(os.path.join(pack, H + '.png')).convert('RGBA')).copy()
    k, text = sheet.shape[1] // 512, lines(H)
    for ch in letters:
        a, bearing, advance = g.get(ch)
        s, line = (low, low_line) if ch.islower() else (UP, 1143)
        ys, xs = np.where(a.any(1))[0], np.where(a.any(0))[0]
        for r in recs[ord(ch)]:
            x, y, yo, w, h = r[1], r[2], r[7], r[8], r[9]
            gw, gh = (xs[-1] + 1 - xs[0]) * s, (ys[-1] + 1 - ys[0]) * s
            narrow = min(1.0, (w + 1.0) / gw)
            gw *= narrow
            want = bearing * s * narrow
            offset = int(np.floor(want + 0.5 - (w - gw) / 2)) if ch not in 'LJ' else 0
            left = min(max(want - offset, -0.5), w + 0.5 - gw)
            top = LINE - yo - (line - ys[0]) * s
            # A point that would stick out of the box shortens the letter a little instead of being cut.
            bottom = min(top + gh, h + 0.4)
            top = max(top, -0.4)
            gh = bottom - top
            draw(sheet, k, x, y, w, h, a, left, top, gw, gh)
            head = '%d %d %d %d %d ' % (ord(ch), x, y, w, h)
            new = head + '%d %d  # %s' % (round(advance * s * narrow), offset, ch)
            text = [t for t in text if not t.startswith(head)]
            at = next((i for i, t in enumerate(text) if t.startswith('@')), len(text))
            text.insert(at, new)
            print(ch, 'box', (w, h), 'size %.1f x %.1f' % (gw, gh), 'top %.1f' % top, new)
    # The new L and J end like an E, not with New Rocker's tail.
    pairs = {}
    for t in text:
        if t.startswith('@pair '):
            p, q, v = map(int, t.split()[1:4]); pairs[p, q] = v
    for i, t in enumerate(text):
        if t.startswith('@pair '):
            p, q, v = map(int, t.split()[1:4])
            if (p == 76 and 'L' in letters) or (p == 74 and 'J' in letters) or (p == 78 and 'N' in letters):
                n = pairs.get((69, q), 0) if p == 76 else 0
                text[i] = '@pair %d %d %d' % (p, q, n) + ('\r' if t.endswith('\r') else '')
    save(H, sheet, text)

    if small:
        sheet = np.asarray(Image.open(os.path.join(pack, SMALL + '.png')).convert('RGBA')).copy()
        k, text = sheet.shape[1] // 256, lines(SMALL)
        for i, t in enumerate(text):
            f = t.split()
            if len(f) > 8 and f[-1] == 'L' and 'L' in small:
                x, y, w, h = map(int, f[1:5])
                draw(sheet, k, x, y, w, h, g.get('L')[0], 0.1, 0.0, min(w + 0.4, 554 / 789 * h), h)
                text[i] = '76 %d %d %d %d 7 0  # L' % (x, y, w, h) + ('\r' if t.endswith('\r') else '')
                print('small', text[i])
        if 'N' in small:
            x, y, w, h = SMALL_N
            draw(sheet, k, x, y, w, h, g.get('N')[0], -0.2, 0.0, w + 0.4, h)
        save(SMALL, sheet, text)


if __name__ == '__main__':
    main()
