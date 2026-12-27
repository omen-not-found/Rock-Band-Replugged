"""Measures every retyped letter of every font sheet against the text line.

For each sheet with a .metrics file: where each letter's ink starts and ends
from the baseline, in source pixels, beside where its font puts it at the
sheet's common size. Lists the letters that are off by more than half a pixel.
Its font line is a rough guess for New Rocker, whose letters end in points: judge
those sheets by eye.

usage: audit_letters.py <disc.iso> <pack dir>
"""
import glob, os, re, struct, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

PORT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FONTS = os.path.join(PORT, '..', 'tools', 'fonts')          # beside the port's folder
DIRS = [os.path.join(FONTS, 'texgyre', 'x', 'qag2_501otf'), os.path.join(FONTS, 'google')]
SLICES = ((0x9e3bd, 0x213800), (0x9f19f, 0x24800))   # the UI archives (sector, size)


def archives(iso):
    with open(iso, 'rb') as f:
        out = b''
        for lbn, size in SLICES:
            f.seek(lbn * 2048); out += f.read(size)
        return out


def load(pack, key):
    lines = open(os.path.join(pack, 'fonts', key + '.metrics'), encoding='utf-8').read().split('\n')
    n, ttf = re.match(r'# Sheet (\d+) \(\w+\) retyped in (\S+?\.(?:ttf|otf))', lines[0]).groups()
    rows = [tuple(map(int, t.split('#')[0].split())) for t in lines if t[:1].isdigit()]
    pairs = {}
    for t in lines:
        if t.startswith('@pair '):
            a, b, v = map(int, t.split()[1:4]); pairs[a, b] = v
    return int(n), next(os.path.join(d, ttf) for d in DIRS if os.path.exists(os.path.join(d, ttf))), rows, pairs


def record(ui, c, x, y, w, h):
    at = -1
    while True:
        at = ui.find(struct.pack('<HHH', c, x, y), at + 1)
        if at < 0: return None
        r = struct.unpack('<HHHHBBbBBBH', ui[at:at + 16])
        if r[8] == w and r[9] == h: return r


def alpha(path):
    a = np.asarray(Image.open(path).convert('RGBA')).astype(float)
    return a[..., 3] * a[..., :3].mean(2) / 255


def ink(a, k, x, y, w, h):
    q = a[max(0, y * k - k // 2):(y + h) * k + k // 2, x * k:(x + w) * k]
    r = np.where((q > 110).any(1))[0]
    return None if not len(r) else (r[0] / k - (.5 if y else 0), (r[-1] + 1) / k - (.5 if y else 0))


def shape(font, ch):
    im = Image.new('L', (1700, 1900), 0)
    ImageDraw.Draw(im).text((300, 1200), ch, font=font, fill=255, anchor='ls')
    r = np.where((np.asarray(im) > 110).any(1))[0]
    return (1200 - r[0], r[-1] + 1 - 1200)           # above and below the font's baseline


def main():
    iso, pack = sys.argv[1:3]
    ui = archives(iso)
    for f in sorted(glob.glob(os.path.join(pack, 'fonts', '*.metrics'))):
        key = os.path.basename(f)[:-8]
        n, ttf, rows, _ = load(pack, key)
        a = alpha(os.path.join(pack, key + '.png'))
        font = ImageFont.truetype(ttf, 1000)
        src = Image.open(os.path.join(PORT, 'texture_dump', key + '.png')).size
        k = a.shape[1] // src[0]                     # the sheet's scale: 2 or 4
        L = {}
        for c, x, y, w, h, adv, off in rows:
            r = record(ui, c, x, y, w, h); i = ink(a, k, x, y, w, h)
            if r and i: L.setdefault(chr(c), (r[7] + i[0], r[7] + i[1], w, h, r))
        caps = [c for c in 'EHITFLNZ' if c in L]; low = [c for c in 'xzvwuneamr' if c in L]
        if not caps: caps = [c for c in L if c.isdigit()]
        base = float(np.median([L[c][1] - shape(font, c)[1] * .02 for c in caps]))
        def scale(cs): return float(np.median([(L[c][1] - L[c][0]) / sum(shape(font, c)) for c in cs])) if cs else None
        su, sl = scale(caps), scale(low)
        bad = []
        for c, (t, b, w, h, r) in sorted(L.items()):
            s = sl if c.islower() and sl else su; up, dn = shape(font, c)
            dt, db = t - (base - up * s), b - (base + dn * s)
            if max(abs(dt), abs(db)) > .55: bad.append((c, round(dt, 1), round(db, 1)))
        print('\n%d %s x%d %s: %d letters, line %.1f, cap %.4f low %s, %d off (letter, top, bottom; + is lower)' % (n, key[-6:], k, os.path.basename(ttf), len(L), base, su, sl and round(sl, 4), len(bad)))
        print('  ' + '  '.join('%s %+.1f %+.1f' % x for x in bad))


if __name__ == '__main__':
    main()
