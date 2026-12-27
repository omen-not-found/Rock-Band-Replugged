"""Rewrites texture_sort/fonts/map.ps1 for the sheets font_from_trace.py has
read: every box the game itself named (from_trace.json) gets its character,
and the by-eye entries stay only where no traced box says otherwise (a box
the trace gives to another character, or a character the trace puts in
another box). Flags (^ ! < > _) of kept boxes are kept."""
import json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding='utf-8')
MAP = os.path.join(ROOT, 'texture_sort/fonts/map.ps1')
traced = json.load(open(os.path.join(ROOT, 'texture_sort/fonts/from_trace.json'), encoding='utf-8'))
src = open(MAP, encoding='utf-8-sig').read()
# Characters the retyping draws fresh; the rest of a sheet keeps its shapes.
DRAWN = set('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789?!&%$#@\u2122\u00ae()')

def entry_re(n):
    return re.compile(r'(\n[ \t]*' + n + r" = )('[^']*'(?:\s*\+\s*'[^']*')*)")

for n, boxes in traced.items():
    m = entry_re(n).search(src)
    old = []
    if m:
        for tok in ''.join(re.findall(r"'([^']*)'", m.group(2))).split():
            i = tok.rindex('=')
            num = tok[i + 1:]
            old.append((tok[:i], int(num.rstrip('^!<>_')), num[len(num.rstrip('^!<>_')):]))
    box_char = {int(b): c for b, c in boxes.items() if c in DRAWN}
    char_boxes = {}
    for b, c in box_char.items(): char_boxes.setdefault(c, set()).add(b)
    out, dropped = [], []
    for c, b, flags in old:
        if b in box_char and box_char[b] != c: dropped.append(f'{c}={b}'); continue
        if c in char_boxes and b not in char_boxes[c]: dropped.append(f'{c}={b}'); continue
        out.append((c, b, flags))
    have = {(c, b) for c, b, _ in out}
    added = [(c, b, '') for b, c in sorted(box_char.items()) if (c, b) not in have]
    out += added
    order = lambda e: (0 if e[0].isupper() else 1 if e[0].islower() else 2 if e[0].isdigit() else 3, e[0], e[1])
    out.sort(key=order)
    text = ' '.join(f'{c}={b}{f}' for c, b, f in out)
    lines = [text[i:i + 150] for i in range(0, len(text), 150)]
    # Break only at spaces.
    chunks, cur = [], ''
    for tok in text.split(' '):
        if len(cur) + len(tok) > 140: chunks.append(cur); cur = ''
        cur += tok + ' '
    chunks.append(cur.rstrip())
    body = (" +\n" + ' ' * (len(n) + 7)).join(f"'{c}'" for c in chunks)
    if m: src = src[:m.start(2)] + body + src[m.end(2):]
    else: src = src.replace('\n}', f'\n    {n} = {body}\n}}', 1)
    print(f'atlas{n}: {len(out)} glyphs; dropped {" ".join(dropped) or "none"}; added {" ".join(f"{c}={b}" for c, b, _ in added) or "none"}')
    missing = sorted(set('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789') - {c for c, _, _ in out})
    print('   still unknown:', ''.join(missing))
open(MAP, 'w', encoding='utf-8-sig').write(src)
