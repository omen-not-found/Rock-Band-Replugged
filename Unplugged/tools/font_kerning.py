"""Reads a font's advance widths and pair kerning (in font units) straight
from its tables, with no font library: cmap (formats 4 and 12), hmtx, and
pair kerning from GPOS (lookup type 2, formats 1 and 2, also behind
extension lookups) or the older 'kern' table. Used by kerning_tables.py.

    font_kerning.py FONT [CHARS]   prints units per em, then each pair found
"""
import struct
import sys


class Font:
    def __init__(self, path):
        self.data = open(path, 'rb').read()
        d = self.data
        tag = d[:4]
        if tag == b'ttcf':
            raise ValueError('font collections are not handled')
        count = struct.unpack_from('>H', d, 4)[0]
        self.tables = {}
        for i in range(count):
            t, _, off, length = struct.unpack_from('>4sIII', d, 12 + 16 * i)
            self.tables[t.decode('latin-1')] = (off, length)
        self.units_per_em = struct.unpack_from('>H', d, self.tables['head'][0] + 18)[0]
        self.cmap = self._cmap()
        self.advances = self._hmtx()
        self.pairs = {}  # (glyph, glyph) -> x advance adjustment
        if 'GPOS' in self.tables:
            self._gpos()
        if not self.pairs and 'kern' in self.tables:
            self._kern()

    # character -> glyph id
    def _cmap(self):
        d = self.data
        base = self.tables['cmap'][0]
        n = struct.unpack_from('>H', d, base + 2)[0]
        best = None
        for i in range(n):
            pid, eid, off = struct.unpack_from('>HHI', d, base + 4 + 8 * i)
            fmt = struct.unpack_from('>H', d, base + off)[0]
            if (pid, eid) in ((3, 10), (0, 4), (0, 6)) and fmt == 12:
                best = (base + off, 12)
                break
            if (pid, eid) in ((3, 1), (0, 3), (0, 1), (0, 2)) and fmt == 4 and best is None:
                best = (base + off, 4)
        out = {}
        at, fmt = best
        if fmt == 4:
            segs = struct.unpack_from('>H', d, at + 6)[0] // 2
            ends = at + 14
            starts = ends + 2 * segs + 2
            deltas = starts + 2 * segs
            ranges = deltas + 2 * segs
            for s in range(segs):
                end = struct.unpack_from('>H', d, ends + 2 * s)[0]
                start = struct.unpack_from('>H', d, starts + 2 * s)[0]
                delta = struct.unpack_from('>h', d, deltas + 2 * s)[0]
                ro = struct.unpack_from('>H', d, ranges + 2 * s)[0]
                for c in range(start, end + 1):
                    if c == 0xFFFF:
                        continue
                    if ro == 0:
                        g = (c + delta) & 0xFFFF
                    else:
                        g = struct.unpack_from('>H', d, ranges + 2 * s + ro + 2 * (c - start))[0]
                        if g:
                            g = (g + delta) & 0xFFFF
                    if g:
                        out[c] = g
        else:
            groups = struct.unpack_from('>I', d, at + 12)[0]
            for i in range(groups):
                start, end, g = struct.unpack_from('>III', d, at + 16 + 12 * i)
                for c in range(start, end + 1):
                    out[c] = g + c - start
        return out

    def _hmtx(self):
        d = self.data
        n = struct.unpack_from('>H', d, self.tables['hhea'][0] + 34)[0]
        base = self.tables['hmtx'][0]
        glyphs = struct.unpack_from('>H', d, self.tables['maxp'][0] + 4)[0]
        adv = [struct.unpack_from('>H', d, base + 4 * i)[0] for i in range(n)]
        return adv + [adv[-1]] * (glyphs - n)

    def _coverage(self, at):
        d = self.data
        fmt = struct.unpack_from('>H', d, at)[0]
        out = []
        if fmt == 1:
            n = struct.unpack_from('>H', d, at + 2)[0]
            out = list(struct.unpack_from('>%dH' % n, d, at + 4))
        else:
            n = struct.unpack_from('>H', d, at + 2)[0]
            for i in range(n):
                s, e, _ = struct.unpack_from('>HHH', d, at + 4 + 6 * i)
                out.extend(range(s, e + 1))
        return out

    def _classes(self, at):
        d = self.data
        fmt = struct.unpack_from('>H', d, at)[0]
        out = {}
        if fmt == 1:
            first, n = struct.unpack_from('>HH', d, at + 2)
            for i, c in enumerate(struct.unpack_from('>%dH' % n, d, at + 6)):
                out[first + i] = c
        else:
            n = struct.unpack_from('>H', d, at + 2)[0]
            for i in range(n):
                s, e, c = struct.unpack_from('>HHH', d, at + 4 + 6 * i)
                for g in range(s, e + 1):
                    out[g] = c
        return out

    @staticmethod
    def _value_size(fmt):
        return 2 * bin(fmt).count('1')

    def _x_advance(self, at, fmt):
        # XAdvance is the third field (bit 2) after XPlacement and YPlacement.
        if not fmt & 4:
            return 0
        skip = 2 * bin(fmt & 3).count('1')
        return struct.unpack_from('>h', self.data, at + skip)[0]

    def _pair_subtable(self, at):
        d = self.data
        fmt, cov, vf1, vf2 = struct.unpack_from('>HHHH', d, at)
        first_glyphs = self._coverage(at + cov)
        s1, s2 = self._value_size(vf1), self._value_size(vf2)
        if fmt == 1:
            n = struct.unpack_from('>H', d, at + 8)[0]
            for i in range(min(n, len(first_glyphs))):
                ps = at + struct.unpack_from('>H', d, at + 10 + 2 * i)[0]
                count = struct.unpack_from('>H', d, ps)[0]
                rec = ps + 2
                for _ in range(count):
                    second = struct.unpack_from('>H', d, rec)[0]
                    value = self._x_advance(rec + 2, vf1)
                    key = (first_glyphs[i], second)
                    if value and key not in self.pairs:
                        self.pairs[key] = value
                    rec += 2 + s1 + s2
        elif fmt == 2:
            cd1, cd2, n1, n2 = struct.unpack_from('>HHHH', d, at + 8)
            c1 = self._classes(at + cd1)
            c2 = self._classes(at + cd2)
            by2 = {}
            for g, c in c2.items():
                by2.setdefault(c, []).append(g)
            rec = at + 16
            size = s1 + s2
            for g1 in first_glyphs:
                k1 = c1.get(g1, 0)
                for k2 in range(n2):
                    value = self._x_advance(rec + (k1 * n2 + k2) * size, vf1)
                    if not value:
                        continue
                    for g2 in by2.get(k2, []):
                        if (g1, g2) not in self.pairs:
                            self.pairs[(g1, g2)] = value

    def _gpos(self):
        d = self.data
        base = self.tables['GPOS'][0]
        _, _, script_off, feature_off, lookup_off = struct.unpack_from('>HHHHH', d, base)
        features = base + feature_off
        lookups = base + lookup_off
        wanted = set()
        n = struct.unpack_from('>H', d, features)[0]
        for i in range(n):
            tag, off = struct.unpack_from('>4sH', d, features + 2 + 6 * i)
            if tag == b'kern':
                f = features + off
                count = struct.unpack_from('>H', d, f + 2)[0]
                wanted.update(struct.unpack_from('>%dH' % count, d, f + 4))
        for index in sorted(wanted):
            lk = lookups + struct.unpack_from('>H', d, lookups + 2 + 2 * index)[0]
            kind, _, subs = struct.unpack_from('>HHH', d, lk)
            for s in range(subs):
                st = lk + struct.unpack_from('>H', d, lk + 6 + 2 * s)[0]
                k = kind
                if k == 9:
                    _, k, ext = struct.unpack_from('>HHI', d, st)
                    st += ext
                if k == 2:
                    self._pair_subtable(st)

    def _kern(self):
        d = self.data
        at = self.tables['kern'][0]
        n = struct.unpack_from('>H', d, at + 2)[0]
        p = at + 4
        for _ in range(n):
            _, length, coverage = struct.unpack_from('>HHH', d, p)
            if coverage >> 8 == 0:
                count = struct.unpack_from('>H', d, p + 6)[0]
                for i in range(count):
                    l, r, v = struct.unpack_from('>HHh', d, p + 14 + 6 * i)
                    self.pairs.setdefault((l, r), v)
            p += length

    def advance(self, ch):
        g = self.cmap.get(ord(ch) if isinstance(ch, str) else ch)
        return None if g is None else self.advances[g]

    def kerning(self, a, b):
        ga = self.cmap.get(a if isinstance(a, int) else ord(a))
        gb = self.cmap.get(b if isinstance(b, int) else ord(b))
        if ga is None or gb is None:
            return 0
        return self.pairs.get((ga, gb), 0)


if __name__ == '__main__':
    f = Font(sys.argv[1])
    chars = sys.argv[2] if len(sys.argv) > 2 else 'AVTYWLPFo.,'
    print('units per em', f.units_per_em, 'pairs', len(f.pairs))
    for a in chars:
        for b in chars:
            k = f.kerning(a, b)
            if k:
                print(a + b, k)
