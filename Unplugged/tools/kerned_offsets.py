"""Set the x offset of kerned letters in a pack's font .metrics files.

The port patches only the offset of letters that have kerning pairs (their
advance stays the game's, so lines laid out in pieces keep their widths).
This sets that offset so each high-resolution letter's ink sits where the
original letter's ink sat: offset = game offset - round(ink shift).

usage: kerned_offsets.py <disc.iso> <pack dir (textures/ULUS10418)> <dir of original font sheets>
"""
import glob, os, struct, sys
import numpy as np
from PIL import Image

iso, pack, originals = sys.argv[1:4]
slices = ((0x9e3bd, 0x213800), (0x9f19f, 0x24800))  # the UI archives' letter tables
with open(iso, 'rb') as f:
    data = []
    for lbn, size in slices:
        f.seek(lbn * 2048)
        data.append(f.read(size))

for path in sorted(glob.glob(os.path.join(pack, 'fonts', '*.metrics'))):
    sheet = os.path.basename(path)[:-len('.metrics')]
    found = glob.glob(os.path.join(originals, sheet + '.png'))
    if not found:
        print(sheet, 'no original sheet, skipped'); continue
    low = np.asarray(Image.open(found[0]).convert('RGBA')).astype(float)[..., 3]
    high = np.asarray(Image.open(os.path.join(pack, sheet + '.png')).convert('RGBA')).astype(float)[..., 3]
    scale = high.shape[1] / low.shape[1]
    lines = open(path, encoding='utf-8').read().split('\n')
    keys = {}
    for n, line in enumerate(lines):
        if not line.strip() or line.startswith('#'): continue
        keys[tuple(map(int, line.split('#')[0].split()[:5]))] = n
    game = {}
    for d in data:
        for i in range(0, len(d) - 16, 2):
            c, x, y = struct.unpack_from('<HHH', d, i)
            k = (c, x, y, d[i + 12], d[i + 13])
            if k in keys and k not in game:
                kerned = d[i + 6] | d[i + 7] | d[i + 14] | d[i + 15]
                game[k] = (struct.unpack_from('b', d, i + 10)[0], bool(kerned))
    changed = 0
    for k, n in keys.items():
        if k not in game or not game[k][1]: continue
        c, x, y, w, h = k
        a = low[y:y + h, x:x + w]
        b = high[int(y * scale):int((y + h) * scale), int(x * scale):int((x + w) * scale)]
        if a.sum() < 1 or b.sum() < 1: continue
        shift = ((b.sum(0) * np.arange(b.shape[1])).sum() / b.sum() + 0.5) / scale - \
                ((a.sum(0) * np.arange(w)).sum() / a.sum() + 0.5)
        offset = game[k][0] - int(round(shift))
        body, _, comment = lines[n].partition('#')
        fields = body.split()
        if int(fields[6]) != offset:
            fields[6] = str(offset)
            lines[n] = ' '.join(fields) + ('  #' + comment if comment else '')
            changed += 1
    open(path, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
    print(sheet, changed, 'kerned letters moved')
