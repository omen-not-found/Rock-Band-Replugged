"""Writes texture_browser.html in the Unplugged folder: every dumped texture,
the game's original next to the pack's HD version, to find the ones that still
need work and send their keys back.

    texture_browser.py

Sources (relative to the Unplugged folder): texture_dump/ and texture_dump3/
(originals; dump3 = what a song and the pause menu use), texture_final/ (the
pack), texture_sort/categories.csv (index and category).
"""
import csv
import json
import os
import struct

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))


def png_size(path):
    with open(path, 'rb') as f:
        head = f.read(24)
    return struct.unpack('>II', head[16:24]) if head[:8] == b'\x89PNG\r\n\x1a\n' else (0, 0)


cats = {}
with open(os.path.join(ROOT, 'texture_sort', 'categories.csv'), newline='') as f:
    for r in csv.DictReader(f):
        cats[r['Key']] = (int(r['N']), r['Category'])

song = {n[:-4] for d in ('texture_dump3', 'texture_dump_play') for n in os.listdir(os.path.join(ROOT, d)) if n.endswith('.png')}
items = []
seen = set()
for folder in ('texture_dump3', 'texture_dump_play', 'texture_dump'):
    for name in sorted(os.listdir(os.path.join(ROOT, folder))):
        if not name.endswith('.png') or name[:-4] in seen:
            continue
        key = name[:-4]
        seen.add(key)
        w, h = png_size(os.path.join(ROOT, folder, name))
        hd = os.path.join(ROOT, 'texture_final', name)
        hw, hh = png_size(hd) if os.path.exists(hd) else (0, 0)
        n, cat = cats.get(key, (None, 'unsorted'))
        items.append({'k': key, 'o': f'{folder}/{name}', 'w': w, 'h': h,
                      'hd': f'texture_final/{name}' if hw else None, 'hw': hw, 'hh': hh,
                      'n': n, 'c': cat, 's': key in song})

html = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'texture_browser_template.html'),
            encoding='utf-8').read().replace('/*DATA*/[]', json.dumps(items))
out = os.path.join(ROOT, 'texture_browser.html')
open(out, 'w', encoding='utf-8').write(html)
print(f'wrote {out}: {len(items)} textures, {sum(1 for i in items if i["hd"])} with HD, '
      f'{sum(1 for i in items if i["s"])} used in a song or the pause menu')
