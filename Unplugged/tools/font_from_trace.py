"""Which character each glyph box of the game's font sheets holds, read from
the game itself: a frame traced with <PREFIX>_TRACE_FRAME_DRAWS draws its text
glyph by glyph in reading order (spaces as tiny blank quads), and the disc's
locale file has every string the game shows. A run of glyph draws that fits
exactly one string (same length, the same box always the same letter) names
its boxes.

    font_from_trace.py LOCALE_TXT OUT_JSON LOG:FRAME[,FRAME...] [...]

Reads texture_sort/fonts/atlas<N>.csv and texture_sort/categories.csv (the
sheet's size) from the port's folder; OUT_JSON gathers every box found, kept
across runs: {atlas: {box: char}}.
"""
import csv, json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding='utf-8')
DRAW = re.compile(r'\[draw\] f(\d+) .* v=6 .*tex=0x([0-9a-f]+):\d+:(\d+)x(\d+) .* uv=([-\d.e]+)\.\.([-\d.e]+),([-\d.e]+)\.\.([-\d.e]+) ')

def atlases():
    cat = {int(r['N']): r for r in csv.DictReader(open(os.path.join(ROOT, 'texture_sort/categories.csv'), encoding='utf-8-sig'))}
    out = {}
    for name in os.listdir(os.path.join(ROOT, 'texture_sort/fonts')):
        m = re.fullmatch(r'atlas(\d+)\.csv', name)
        if not m: continue
        n = int(m.group(1))
        from PIL import Image
        w, h = Image.open(os.path.join(ROOT, 'texture_dump', cat[n]['Key'] + '.png')).size
        boxes = [(int(b['I']), int(b['X']), int(b['Y']), int(b['W']), int(b['H']))
                 for b in csv.DictReader(open(os.path.join(ROOT, 'texture_sort/fonts', name), encoding='utf-8-sig'))]
        out[n] = (w, h, boxes)
    return out

def box_of(rect, boxes):
    """The glyph box inside a glyph cell (cells carry padding round the ink)."""
    u0, v0, u1, v1 = rect
    best, bi = 0.0, -1
    for i, x, y, w, h in boxes:
        ov = max(0, min(u1, x + w) - max(u0, x)) * max(0, min(v1, y + h) - max(v0, y))
        if ov > best: best, bi = ov, i
    if bi < 0: return -1
    _, x, y, w, h = next(b for b in boxes if b[0] == bi)
    return bi if best >= 0.6 * w * h and best >= 0.25 * (u1 - u0) * (v1 - v0) else -1

def runs_of(log, frames, sheets):
    draws = {f: [] for f in frames}
    for line in open(log, encoding='utf-8', errors='replace'):
        m = DRAW.match(line)
        if not m or int(m.group(1)) not in draws: continue
        f, tex, tw, th = int(m.group(1)), m.group(2), int(m.group(3)), int(m.group(4))
        u0, u1, v0, v1 = (float(m.group(k)) for k in (5, 6, 7, 8))
        draws[f].append((tex, tw, th, (u0 * tw, v0 * th, u1 * tw, v1 * th)))
    for f, ds in draws.items():
        # Which sheet each texture is: most of its draws land on that sheet's boxes.
        sheet_of = {}
        for tex in {d[0] for d in ds}:
            mine = [d for d in ds if d[0] == tex and (d[3][2] - d[3][0]) >= 3]
            best = (0, None)
            for n, (w, h, boxes) in sheets.items():
                if (w, h) != (mine[0][1], mine[0][2]) if mine else True: continue
                hit = sum(box_of(d[3], boxes) >= 0 for d in mine)
                if hit > best[0]: best = (hit, n)
            if mine and best[1] is not None and best[0] >= 0.8 * len(mine) and len(mine) >= 3: sheet_of[tex] = best[1]
        run, rects, cur = [], [], None
        for tex, tw, th, r in ds + [(None, 0, 0, None)]:
            if tex != cur or tex is None:
                if cur in sheet_of and run: yield f, sheet_of[cur], run, rects
                run, rects, cur = [], [], tex
            if tex is None or tex not in sheet_of: continue
            if (r[2] - r[0]) < 4 and (r[3] - r[1]) < 4: run.append(' ')
            else:
                b = box_of(r, sheets[sheet_of[tex]][2])
                run.append(b)
                if b >= 0: rects.append((b, r))

def fit(tokens, text, known):
    """The box->char pairs if TEXT reads as TOKENS, else None."""
    pairs, i = {}, 0
    for c in text:
        if c == ' ':
            if i < len(tokens) and tokens[i] == ' ': i += 1
            continue
        if i >= len(tokens) or tokens[i] == ' ': return None
        b = tokens[i]; i += 1
        if b < 0: continue  # a cell with no box of its own (tiny punctuation)
        if pairs.get(b, c) != c or known.get(b, c) != c: return None
        pairs[b] = c
    if i != len(tokens): return None
    chars = {}
    for b, c in pairs.items():
        if chars.setdefault(c, b) != b and c.isalnum(): return None  # one letter, one box (per run)
    return pairs

def main():
    locale, out = sys.argv[1], sys.argv[2]
    strings = sorted({s.strip() for s in open(locale, encoding='utf-8').read().split('\n') if len(s.strip()) >= 2})
    # The game's own placeholders, as the screen shows them.
    strings = [s.replace('$PSPSystem', 'PSP\u00ae system') for s in strings]
    forms = set()
    for s in strings:
        forms.add(s); forms.add(s.upper())
    forms = sorted(forms)
    by_len = {}
    for s in forms: by_len.setdefault(len(s.replace(' ', '')), []).append(s)
    sheets = atlases()
    found = json.load(open(out, encoding='utf-8')) if os.path.exists(out) else {}
    cells_path = os.path.join(os.path.dirname(out), 'cells.json')
    cells = json.load(open(cells_path, encoding='utf-8')) if os.path.exists(cells_path) else {}
    for arg in sys.argv[3:]:
        log, frames = arg.rsplit(':', 1)
        for f, n, tokens, rects in runs_of(log, [int(x) for x in frames.split(',')], sheets):
            known = {int(k): v for k, v in found.get(str(n), {}).items()}
            glyphs = sum(t != ' ' for t in tokens)
            if glyphs < 2: continue
            fits = []
            for s in by_len.get(glyphs, []):
                p = fit(tokens, s, known)
                if p is not None: fits.append((s, p))
            maps = {tuple(sorted(p.items())) for _, p in fits}
            if len(maps) == 1:
                s, p = fits[0]
                new = {b: c for b, c in p.items() if b not in known}
                found.setdefault(str(n), {}).update({str(b): c for b, c in p.items()})
                # The cell the game shows round each named box.
                for b, r in rects:
                    if b in p: cells.setdefault(str(n), {})[str(b)] = [round(v, 2) for v in r]
                print(f'f{f} atlas{n}: "{s}"' + (f'  new: {"".join(sorted(new.values()))}' if new else ''))
            else:
                print(f'f{f} atlas{n}: {glyphs} glyphs, {len(maps)} readings' + (f' e.g. "{fits[0][0]}"' if fits else ''))
    json.dump(found, open(out, 'w', encoding='utf-8'), ensure_ascii=False, indent=1, sort_keys=True)
    json.dump(cells, open(cells_path, 'w', encoding='utf-8'), indent=0, sort_keys=True)
    for n in sorted(found, key=int):
        print(f'atlas{n}: {len(found[n])} boxes: ' + ''.join(sorted(set(found[n].values()))))

if __name__ == "__main__":
    main()
