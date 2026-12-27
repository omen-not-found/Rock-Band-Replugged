"""All the drawings to redraw on one canvas, for Procreate: one layered PSD
(RLE compressed) with the drawings laid out side by side, and layers, bottom
to top: Original (pixels), HD now, Draw here, Names.
sheet.json says where each game texture sits on the canvas, so the drawings
can be cut back into the game's textures.

    make_procreate_sheet.py KIT_DIR OUT.psd
KIT_DIR is make_procreate_kit.py's output (its pieces.json and PSDs).
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_procreate_kit as kit

GAP = 96          # pixels between drawings
LABEL = 56        # room under each drawing for its name
MAX_W = 6144


def packbits_rows(plane):
    """PackBits (RLE) of each row: list of encoded rows."""
    out = []
    for row in plane:
        row = row.tobytes()
        n = len(row)
        enc = bytearray()
        i = 0
        lit_start = 0
        while i < n:
            j = i + 1
            while j < n and j - i < 128 and row[j] == row[i]:
                j += 1
            if j - i >= 3:
                while lit_start < i:  # flush the literal before the run
                    k = min(128, i - lit_start)
                    enc.append(k - 1); enc += row[lit_start:lit_start + k]; lit_start += k
                enc.append(257 - (j - i)); enc.append(row[i])
                i = j; lit_start = j
            else:
                i = j
        while lit_start < n:
            k = min(128, n - lit_start)
            enc.append(k - 1); enc += row[lit_start:lit_start + k]; lit_start += k
        out.append(bytes(enc))
    return out


def channel_rle(plane):
    rows = packbits_rows(plane)
    return struct.pack('>H', 1) + b''.join(struct.pack('>H', len(r)) for r in rows) + b''.join(rows)


def write_psd(path, size, layers):
    w, h = size
    out = bytearray(b'8BPS' + struct.pack('>H6xHIIHH', 1, 4, h, w, 8, 3) + struct.pack('>II', 0, 0))
    records, data = bytearray(), bytearray()
    for name, img in layers:
        arr = np.asarray(img.convert('RGBA')) if img is not None else np.zeros((1, 1, 4), np.uint8)
        hh, ww = arr.shape[:2]
        chans = [channel_rle(arr[..., c]) for c in (3, 0, 1, 2)]
        records += struct.pack('>iiiiH', 0, 0, hh, ww, 4)
        for cid, ch in zip((-1, 0, 1, 2), chans):
            records += struct.pack('>hI', cid, len(ch))
        extra = struct.pack('>II', 0, 0) + kit.pascal(name)
        records += b'8BIMnorm' + struct.pack('>BBBBI', 255, 0, 0, 0, len(extra)) + extra
        for ch in chans:
            data += ch
    info = struct.pack('>h', -len(layers)) + records + data
    if len(info) % 2: info += b'\0'
    section = struct.pack('>I', len(info)) + info + struct.pack('>I', 0)
    out += struct.pack('>I', len(section)) + section
    merged = np.asarray(layers[1][1].convert('RGBA'))
    out += struct.pack('>H', 1)
    rows = [packbits_rows(merged[..., c]) for c in (0, 1, 2, 3)]
    out += b''.join(struct.pack('>H', len(r)) for rs in rows for r in rs)
    out += b''.join(r for rs in rows for r in rs)
    Path(path).write_bytes(out)


def main():
    kit_dir, dest = Path(sys.argv[1]), Path(sys.argv[2])
    index = json.loads((kit_dir / 'pieces.json').read_text())
    items = []
    for name, pieces in index.items():
        W = max(p['x'] + p['w'] for p in pieces); H = max(p['y'] + p['h'] for p in pieces)
        items.append((name, pieces, W, H))
    items.sort(key=lambda t: -t[3])
    # shelf packing
    x = y = row_h = 0
    places = []
    for name, pieces, W, H in items:
        if x and x + W > MAX_W:
            x = 0; y += row_h + LABEL + GAP; row_h = 0
        places.append((name, pieces, W, H, x, y))
        x += W + GAP; row_h = max(row_h, H)
    CW = MAX_W; CH = y + row_h + LABEL
    orig = Image.new('RGBA', (CW, CH)); hd = Image.new('RGBA', (CW, CH)); names = Image.new('RGBA', (CW, CH))
    edges = Image.new('RGBA', (CW, CH))
    draw = ImageDraw.Draw(names)
    edraw = ImageDraw.Draw(edges)
    font = ImageFont.truetype('C:/Windows/Fonts/arialbd.ttf', 34)
    small = ImageFont.truetype('C:/Windows/Fonts/arialbd.ttf', 22)
    sheet = {}
    for name, pieces, W, H, ox, oy in places:
        for p in pieces:
            o = kit.original(p['key'])
            orig.alpha_composite(o.resize((p['w'], p['h']), Image.NEAREST), (ox + p['x'], oy + p['y']))
            hp = kit.PACK / f"{p['key']}.png"
            cur = Image.open(hp).convert('RGBA') if hp.exists() else o
            hd.alpha_composite(cur.resize((p['w'], p['h']), Image.LANCZOS), (ox + p['x'], oy + p['y']))
            sheet[p['key']] = {'x': ox + p['x'], 'y': oy + p['y'], 'w': p['w'], 'h': p['h'], 'gameSize': p['gameSize'],
                               'drawing': name[:-4]}
            # where this texture is cut: its exact box, inside edge to edge
            x0, y0 = ox + p['x'], oy + p['y']
            edraw.rectangle((x0, y0, x0 + p['w'] - 1, y0 + p['h'] - 1), outline=(40, 220, 255, 230), width=2)
            edraw.text((x0 + 6, y0 + 4), p['key'][-8:], font=small, fill=(40, 220, 255, 230))
        draw.rectangle((ox - 4, oy - 4, ox + W + 4, oy + H + 4), outline=(255, 210, 60, 200), width=3)
        draw.text((ox, oy + H + 10), name[:-4], font=font, fill=(255, 210, 60, 255))
    write_psd(dest, (CW, CH), [('Original (pixels)', orig), ('HD now', hd), ('Draw here', None), ('Names', names),
                               ('Texture edges', edges)])
    dest.with_suffix('.json').write_text(json.dumps({'canvas': [CW, CH], 'textures': sheet}, indent=1))
    print('canvas', CW, 'x', CH, '; file', round(dest.stat().st_size / 1048576, 1), 'MB')


if __name__ == '__main__':
    main()
