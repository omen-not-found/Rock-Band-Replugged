"""Gives each redrawn font the spacing of the font it was redrawn in: every
letter's own advance and offset (kerned letters too), and a new kerning
table from that font's pair kerning, in place of the game's (which is
almost all -1 pixel pairs, tuned for the old letter shapes).

Writes the pack's font .metrics files: the letter lines as before, then
  @table <anchor: character x y width height> <pair list, bytes from the anchor's record> <slots>
  @rec <character x y width height> <first pair> <flags>     every letter of the table
  @pair <first> <second> <pixels>                            in the game's order
which host/font_metrics.cpp writes over the game's table when it loads it.

The game's table (UI/UI_*.STR): one 16-byte record a letter, then the pair
list, 6 bytes a pair (u16 first, u16 second, s16 pixels), grouped by first
letter and sorted by both. A record's u16 at +6 is where its letter's pairs
start, and its byte 15 has bit 1 when the letter has pairs and bit 0 when it
is the second letter of some pair. The list keeps its size: if the new font
has more pairs than it holds, the smallest and rarest are left out.

usage: kerning_tables.py <disc.iso> <pack dir (textures/ULUS10418)> <dir of font-spacing .metrics>
"""
import glob
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from font_kerning import Font  # noqa: E402

# FONT_DIRS: folders of font files, separated like PATH.
FONT_DIRS = os.environ.get('FONT_DIRS', 'fonts').split(os.pathsep)
SLICES = ((0x9e3bd, 0x213800), (0x9f19f, 0x24800))  # the UI archives
COMMON = set('etaoinshrdlucmfwypvbgkjqxz')


def find_font(name):
    for d in FONT_DIRS:
        p = os.path.join(d, name)
        if os.path.exists(p):
            return p
    raise FileNotFoundError(name)


def main():
    iso, pack, spacing_dir = sys.argv[1:4]
    with open(iso, 'rb') as f:
        data = []
        for lbn, size in SLICES:
            f.seek(lbn * 2048)
            data.append(f.read(size))
    d = data[0]
    for out_path in sorted(glob.glob(os.path.join(pack, 'fonts', '*.metrics'))):
        name = os.path.basename(out_path)
        src = open(os.path.join(spacing_dir, name), encoding='utf-8').read().split('\n')
        header = src[0]
        font_file = header.split(' retyped in ')[1].split(':')[0]
        letters = {}
        lines = []
        for line in src[1:]:
            if not line.strip() or line.startswith('#') or line.startswith('@'):
                continue
            f = line.split('#')[0].split()
            letters[tuple(map(int, f[:5]))] = (int(f[5]), int(f[6]))
            lines.append(line)
        # The letters' records, and the table around them.
        pos = {}
        for i in range(0, len(d) - 16, 2):
            k = struct.unpack_from('<HHH', d, i) + (d[i + 12], d[i + 13])
            if k in letters and k not in pos:
                pos[k] = i
        anchor_key = min(pos, key=pos.get)
        anchor = pos[anchor_key]
        lh = d[anchor + 9]

        def is_record(k):
            return 0 <= k and k + 16 <= len(d) and d[k + 9] == lh and d[k + 14] == 0 and \
                d[k + 15] < 4 and 0x20 <= struct.unpack_from('<H', d, k)[0]
        start = anchor
        while is_record(start - 16):
            start -= 16
        end = max(pos.values()) + 16
        while is_record(end):
            end += 16
        records = [(k, struct.unpack_from('<HHH', d, k) + (d[k + 12], d[k + 13])) for k in range(start, end, 16)]
        old = []
        if any(d[k + 15] & 2 for k, _ in records):
            n = 0
            while True:
                a, b, v = struct.unpack_from('<HHh', d, end + 6 * n)
                if a == 0 or not (0x20 <= a < 0x10000 and 0x20 <= b) or not -64 < v < 64:
                    break
                old.append((a, b, v))
                n += 1
            # The list ends where the last letter's pairs end; reading on may
            # have taken in bytes after it that only look like pairs.
            last = 0
            for k, key in records:
                if d[k + 15] & 2:
                    at = struct.unpack_from('<H', d, k + 6)[0]
                    while at < len(old) and old[at][0] == key[0]:
                        at += 1
                    last = max(last, at)
            old = old[:last]
        slots = len(old)
        out = [header.split(':')[0] + ' (with its own kerning): character x y width height advance offset']
        out += lines
        if slots:
            font = Font(find_font(font_file))
            retyped = {k[0] for k in letters}
            ratios = []
            for k, (adv, _) in letters.items():
                fa = font.advance(k[0])
                if fa:
                    ratios.append(adv * font.units_per_em / fa)
            ratios.sort()
            ppem = ratios[len(ratios) // 2]
            chars = sorted({r[1][0] for r in records})
            new = {}
            for a in chars:
                for b in chars:
                    if a in retyped and b in retyped:
                        v = round(font.kerning(a, b) * ppem / font.units_per_em)
                        if v:
                            new[(a, b)] = v
            kept = {(a, b): v for a, b, v in old if a not in retyped or b not in retyped}

            def weight(item):
                (a, b), v = item
                ca, cb = chr(a).lower(), chr(b).lower()
                common = (ca in COMMON) + (cb in COMMON) + (chr(a).islower() and chr(b).islower())
                return (abs(v), common)
            room = slots - len(kept)
            chosen = dict(sorted(new.items(), key=weight, reverse=True)[:max(0, room)])
            pairs = sorted({**kept, **chosen}.items())
            first = {}
            for i, ((a, b), v) in enumerate(pairs):
                first.setdefault(a, i)
            seconds = {b for (a, b), v in pairs}
            out.append('@table %d %d %d %d %d %d %d' % (anchor_key + (end - anchor, slots)))
            for k, key in records:
                c = key[0]
                flags = (2 if c in first else 0) | (1 if c in seconds else 0)
                out.append('@rec %d %d %d %d %d %d %d' % (key + (first.get(c, 0), flags)))
            for (a, b), v in pairs:
                out.append('@pair %d %d %d' % (a, b, v))
            print('%s: %s, %.1f px/em, %d letters, pairs %d -> %d (%d new left out)' % (
                name[8:16], font_file, ppem, len(records), slots, len(pairs), len(new) - len(chosen)))
        else:
            print('%s: no kerning table, spacing only' % name[8:16])
        open(out_path, 'w', encoding='utf-8', newline='\n').write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
