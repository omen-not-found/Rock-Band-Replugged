"""Puts the letters of the font sheets on one line at one size, and
redraws the ones retype_atlas.ps1 left as upscaled originals.

retype_atlas.ps1 stands each letter on the bottom of the original's box, but
in these sheets the boxes of some letters reach a pixel lower than others, and
round letters stick out of theirs and lose their edge. A letter that was already
retyped keeps its spacing; a new one gets
its font's. Run after retype_atlas.ps1, kerning_tables.py and fit_letters.py.

usage: align_letters.py <disc.iso> <pack in> <out dir>
"""
import os, sys
import numpy as np
from PIL import Image, ImageFont
from audit_letters import alpha, archives, load
from fit_letters import LINE, UP, Glyphs, draw
import struct

UPPER, LOWER = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ', 'abcdefghijklmnopqrstuvwxyz'
DIGITS = '0123456789&?'
# sheet: its letters to align (digits only where the original's are all one height)
SHEETS = {'00000000f3a66ba54d925cab': UPPER + LOWER + '&!',
          '00000000e93d1e699948f5e6': UPPER + LOWER + '!',
          '00000000e43772c34140a8b0': UPPER + LOWER + DIGITS,
          '0000000002eb72ee8c63a1ac': UPPER + LOWER + DIGITS,
          '00000000355169892cd30d0d': UPPER + LOWER + DIGITS,
          '0000000035516688691bb326': DIGITS,
          '000000009695a8e979ba2607': DIGITS,
          '00000000355169899b989b89': '',
          }
# Drawn from the font where the original's stood, with the original's spacing.
SYMBOLS = '()@#%/+:;,.\'"-*'
MIDDLE = '+-*\'"#@%'                # centred on the original's height, not on the line
FITTED = {'00000000e93d1e699948f5e6': '0123456789$&?'}   # as tall as the original's (old-style digits)
DUMP = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'texture_dump')


def table(ui, first, size):
    """The game's letter table round one letter: character -> record."""
    best, at = {}, -1
    while (at := ui.find(struct.pack('<HHH', *first[:3]), at + 1)) >= 0:
        out = {}
        for step in (16, -16):
            q = at
            while 0 <= q < len(ui) - 16:
                r = struct.unpack('<HHHHBBbBBBH', ui[q:q + 16])
                if not (32 <= r[0] < 65500 and r[1] + r[8] <= size[0] and r[2] + r[9] <= size[1] and r[8] <= 45
                        and r[9] <= 45 and r[7] <= 45 and abs(r[6]) < 12 and r[4] < 60 and 0 < r[5] < 60):
                    break
                out.setdefault(r[0], r)
                q += step
        if len(out) > len(best): best = out
    return best


def extent(a, k, r, limit=110):
    """Ink of a record's box: top and bottom on the text line, left, right."""
    x0 = max(0, r[1] * k - k); y0 = max(0, r[2] * k - k // 2)
    q = a[y0:(r[2] + r[9]) * k + k // 2, r[1] * k:(r[1] + r[8]) * k] > limit
    ys, xs = np.where(q.any(1))[0], np.where(q.any(0))[0]
    if not len(ys): return None
    top = r[7] - r[2] + (y0 + ys[0]) / k
    return top, r[7] - r[2] + (y0 + ys[-1] + 1) / k, xs[0] / k, (xs[-1] + 1) / k


def main():
    iso, pack, out = sys.argv[1:4]
    ui = archives(iso)
    os.makedirs(os.path.join(out, 'fonts'), exist_ok=True)
    for key, letters in SHEETS.items():
        n, ttf, rows, _ = load(pack, key)
        dump = os.path.join(DUMP, key + '.png')
        size = Image.open(dump).size
        T = max((table(ui, r, size) for r in rows[:6]), key=len)
        old, sheet = alpha(dump), np.asarray(Image.open(os.path.join(pack, key + '.png')).convert('RGBA')).copy()
        now = alpha(os.path.join(pack, key + '.png'))
        k = sheet.shape[1] // size[0]
        done = {r[0]: r for r in rows}
        g = Glyphs(ttf)

        def box(ch):
            a, bearing, advance = g.get(ch) if 'Rocker' in ttf else (g.raw(ch), None, g.font.getlength(ch))
            ys, xs = np.where((a > 110).any(1))[0], np.where((a > 110).any(0))[0]
            return a, 1100 - ys[0], ys[-1] + 1 - 1100, xs[0] - 300 if bearing is None else bearing, xs[-1] + 1 - xs[0], advance
        tall = 'HTNIFZX' if ord('H') in T else '147'
        flat = [extent(old, 1, T[ord(c)]) for c in tall]
        base = float(np.median([e[1] for e in flat]))
        # The font's own baseline: where most of its flat capitals end.
        foot = float(np.median([box(c)[2] for c in tall]))
        cap = float(np.median([e[1] - e[0] for e in flat])) / float(np.median([box(c)[1] + foot for c in tall]))
        xs_ = [extent(old, 1, T[ord(c)]) for c in 'xzvwun' if ord(c) in T]
        lfoot = float(np.median([box(c)[2] for c in 'xzvwua'])) if 'Rocker' in ttf else 0.0
        low = cap if not xs_ else float(np.median([e[1] - e[0] for e in xs_])) / float(np.median([box(c)[1] + lfoot for c in 'xzvwun']))
        if not letters: base, cap = LINE, UP       # already placed by fit_letters.py
        print(n, 'line %.1f capitals %.4f small %.4f' % (base, cap, low))
        text = open(os.path.join(pack, 'fonts', key + '.metrics'), encoding='utf-8', newline='').read().split('\n')
        report = []
        for ch in letters:
            r = T.get(ord(ch))
            if not r: continue
            x, y, yo, w, h = r[1], r[2], r[7], r[8], r[9]
            a, up, down, bearing, wide, advance = box(ch)
            s, f = (low, lfoot) if ch.islower() else (cap, foot)
            top = max(base - f * s - up * s - yo, -0.4)
            bottom = min(base - f * s + down * s - yo, h + 0.4)
            row = done.get(ord(ch))
            if row and not ('Rocker' in ttf and ch in 'LJN'):
                # The game shows half a pixel round the box: the letter's own
                # width, kept inside that, on the middle of where it stood.
                m = k // 2
                x0 = max(0, x * k - m)
                cut = now[max(0, y * k - m):(y + h) * k + m, x0:(x + w) * k + m] > 60
                xs = np.where(cut.any(0))[0]
                l, rr = (x0 + xs[0]) / k - x, (x0 + xs[-1] + 1) / k - x
                full = wide * s
                gw = min(full, w + 1.0)
                if l <= -0.4 and rr < w + 0.4: left = rr - gw          # cut on the left
                elif rr >= w + 0.4 and l > -0.4: left = l              # cut on the right
                else: left = (l + rr - gw) / 2
                left = min(max(left, -0.5), w + 0.5 - gw)
            else:
                gw = min(wide * s, w + 1.0)
                want = bearing * s * gw / (wide * s)
                offset = int(np.floor(want + 0.5 - (w - gw) / 2))
                left = min(max(want - offset, -0.5), w + 0.5 - gw)
                head = '%d %d %d %d %d ' % (ord(ch), x, y, w, h)
                text = [t for t in text if not t.startswith(head)]
                at = next((i for i, t in enumerate(text) if t.startswith('@')), len(text))
                text.insert(at, head + '%d %d  # %s' % (round(advance * s * gw / (wide * s)), offset, ch))
                report.append('+' + ch)
            draw(sheet, k, x, y, w, h, a, left, top, gw, bottom - top)
        fitted = FITTED.get(key, '')
        for ch in SYMBOLS + fitted:
            r = T.get(ord(ch))
            if not r: continue
            x, y, yo, w, h = r[1], r[2], r[7], r[8], r[9]
            a = g.raw(ch)
            ys, xs = np.where((a > 110).any(1))[0], np.where((a > 110).any(0))[0]
            if not len(ys): continue
            was = old[y:y + h, x:x + w]
            mid_x = (was.sum(0) * (np.arange(w) + .5)).sum() / was.sum()
            mid_y = (was.sum(1) * (np.arange(h) + .5)).sum() / was.sum()
            ink = a[ys[0]:ys[-1] + 1, xs[0]:xs[-1] + 1].astype(float)
            fx = (ink.sum(0) * np.arange(ink.shape[1])).sum() / ink.sum() / ink.shape[1]
            fy = (ink.sum(1) * np.arange(ink.shape[0])).sum() / ink.sum() / ink.shape[0]
            tall, wide = ink.shape[0] * cap, ink.shape[1] * cap
            if ch in fitted:
                e = extent(old, 1, r, 60)
                top, bottom = e[0] - yo, e[1] - yo
                wide *= (bottom - top) / tall
            elif ch in MIDDLE:
                if tall > h: wide, tall = wide * h / tall, h
                top = min(max(mid_y - fy * tall, 0), h - tall)
                bottom = top + tall
            else:
                top = max(base - foot * cap - (1100 - ys[0]) * cap - yo, -0.4)
                bottom = min(base - foot * cap + (ys[-1] + 1 - 1100) * cap - yo, h + 0.4)
            wide = min(wide, w)
            left = min(max(mid_x - fx * wide, 0), w - wide)
            draw(sheet, k, x, y, w, h, a, left, top, wide, bottom - top)
        print('  newly drawn:', ' '.join(report))
        Image.fromarray(sheet, 'RGBA').save(os.path.join(out, key + '.png'))
        with open(os.path.join(out, 'fonts', key + '.metrics'), 'w', encoding='utf-8', newline='') as f:
            f.write('\n'.join(t for t in text if t.strip()) + '\n')


if __name__ == '__main__':
    main()
