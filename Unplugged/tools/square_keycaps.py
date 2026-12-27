"""Every single key of the keyboard prompts on one square: the game's button
sheet gives each PSP button its own box (the D-pad's are tall or wide, the
face buttons square), so keys drawn to fill them came out in different
shapes (D wide, F tall). This puts ØMEN's square key (the cross box's),
scaled to the smallest box's side, in the middle of every box that is not
a long key (START, L, R), and writes those squares as keycaps.ini's boxes,
so the port draws the names on them. Long keys are left as they are.

    square_keycaps.py PACK_DIR      (the folder with keycaps.ini and keycaps/base.png)
"""
import sys, os, re
from PIL import Image

pack = sys.argv[1]
ini_path = os.path.join(pack, 'keycaps.ini')
text = open(ini_path, encoding='ascii').read()
scale = int(re.search(r'^scale\s*=\s*(\d+)', text, re.M).group(1))
boxes = {m.group(1): [float(v) for v in m.group(2).split(',')]
         for m in re.finditer(r'^(\w+)\s*=\s*([\d.]+,[\d.]+,[\d.]+,[\d.]+)\s*$', text, re.M)}
single = {n: b for n, b in boxes.items() if max(b[2], b[3]) / min(b[2], b[3]) < 1.6}
side = min(min(b[2], b[3]) for b in single.values())
if all(b[2] == b[3] == side for b in single.values()):
    sys.exit('already square')

base_path = os.path.join(pack, 'keycaps', 'base.png')
base = Image.open(base_path).convert('RGBA')
margin = 0.75  # the outline reaches past a box by about half a pixel
cx, cy, cw, ch = single['cross']
key = base.crop([round(v * scale) for v in (cx - margin, cy - margin, cx + cw + margin, cy + ch + margin)])
out_side = side + 2 * margin * side / cw
key = key.resize((round(out_side * scale),) * 2, Image.LANCZOS)
clear = Image.new('RGBA', base.size, (0, 0, 0, 0))
for name, (x, y, w, h) in single.items():
    region = [round(v * scale) for v in (x - margin, y - margin, x + w + margin, y + h + margin)]
    base.paste(clear.crop((0, 0, region[2] - region[0], region[3] - region[1])), region[:2])
    nx, ny = x + (w - side) / 2, y + (h - side) / 2
    base.alpha_composite(key, (round((nx + side / 2 - out_side / 2) * scale), round((ny + side / 2 - out_side / 2) * scale)))
    text = re.sub(rf'^{name}\s*=.*$', f'{name} = {nx:g},{ny:g},{side:g},{side:g}', text, flags=re.M)
base.save(base_path)
open(ini_path, 'w', encoding='ascii', newline='\r\n').write(text.replace('\r\n', '\n'))
print('squared', ', '.join(single), 'at', side)
