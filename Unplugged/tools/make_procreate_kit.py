"""Layered files for redrawing textures in Procreate (or any app that opens
PSD): one file per drawing, at 8x the game's texture size, with three
layers, bottom to top:
  Original (pixels)  the game's texture, each pixel an 8x8 block
  HD now             the current HD texture
  Draw here          empty
Drawings the game splits over several textures are stitched into one file;
pieces.json says where each texture sits, so the drawing can be cut back.

    make_procreate_kit.py CHOICES_JSON OUT_DIR
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
DUMPS = [ROOT / d for d in ('texture_dump_play', 'texture_dump', 'texture_dump3', 'texture_extras')]
# The installed pack, in a release folder beside the port's folder.
PACK = ROOT.parent / 'release' / 'Rockband_Replugged' / 'userdata' / 'textures' / 'ULUS10418'
S = 8
# Drawings in several pieces: name -> [(key suffix, x, y) in game texels]
GROUPS = {
    'difficulty_tiger': [('955eb6dc', 0, 0), ('0ca1ef27', 128, 0)],
    'eagle': [('83ef4f69', 0, 3), ('466d2a90', 0, 64), ('58d23dd9', 32, 0)],
    'difficulty_mask': [('0f777874', 0, 0), ('eda91398', 32, 64)],
}


def original(key):
    for d in DUMPS:
        p = d / f'{key}.png'
        if p.exists():
            return Image.open(p).convert('RGBA')
    raise FileNotFoundError(key)


def pascal(name):
    b = name.encode('latin-1', 'replace')[:255]
    s = bytes([len(b)]) + b
    return s + b'\0' * ((4 - len(s) % 4) % 4)


def write_psd(path, size, layers):
    """layers: [(name, RGBA image or None for empty, hidden)], bottom first."""
    w, h = size
    out = bytearray()
    out += b'8BPS' + struct.pack('>H6xHIIHH', 1, 4, h, w, 8, 3)
    out += struct.pack('>I', 0) + struct.pack('>I', 0)
    records, data = bytearray(), bytearray()
    for name, img, hidden in layers:
        if img is None:  # an empty layer: one transparent pixel
            arr = np.zeros((1, 1, 4), np.uint8)
            top, left, bottom, right = 0, 0, 1, 1
        else:
            arr = np.asarray(img.convert('RGBA'))
            top, left, bottom, right = 0, 0, h, w
        planes = [arr[..., 3], arr[..., 0], arr[..., 1], arr[..., 2]]
        records += struct.pack('>iiiiH', top, left, bottom, right, 4)
        for cid, p in zip((-1, 0, 1, 2), planes):
            records += struct.pack('>hI', cid, 2 + p.size)
        extra = struct.pack('>I', 0) + struct.pack('>I', 0) + pascal(name)
        records += b'8BIMnorm' + struct.pack('>BBBB', 255, 0, 2 if hidden else 0, 0) + struct.pack('>I', len(extra)) + extra
        for p in planes:
            data += struct.pack('>H', 0) + np.ascontiguousarray(p).tobytes()
    info = struct.pack('>h', -len(layers)) + records + data
    if len(info) % 2: info += b'\0'
    section = struct.pack('>I', len(info)) + info + struct.pack('>I', 0)
    out += struct.pack('>I', len(section)) + section
    # the merged image: the HD layer, for apps that show a preview
    merged = np.asarray(next(img for _, img, _ in reversed(layers) if img is not None).convert('RGBA'))
    out += struct.pack('>H', 0)
    for c in (0, 1, 2, 3):
        out += np.ascontiguousarray(merged[..., c]).tobytes()
    Path(path).write_bytes(out)


def build(name, parts, out):
    """parts: [(key, x, y)]; writes OUT/name.psd and returns its pieces."""
    ims = [(k, x, y, original(k)) for k, x, y in parts]
    W = max(x + im.width for _, x, _, im in ims)
    H = max(y + im.height for _, _, y, im in ims)
    orig = Image.new('RGBA', (W * S, H * S), (0, 0, 0, 0))
    hd = Image.new('RGBA', (W * S, H * S), (0, 0, 0, 0))
    pieces = []
    for k, x, y, im in ims:
        orig.alpha_composite(im.resize((im.width * S, im.height * S), Image.NEAREST), (x * S, y * S))
        p = PACK / f'{k}.png'
        cur = Image.open(p).convert('RGBA') if p.exists() else im
        hd.alpha_composite(cur.resize((im.width * S, im.height * S), Image.LANCZOS), (x * S, y * S))
        pieces.append({'key': k, 'x': x * S, 'y': y * S, 'w': im.width * S, 'h': im.height * S,
                       'gameSize': [im.width, im.height]})
    write_psd(out / f'{name}.psd', (W * S, H * S),
              [('Original (pixels)', orig, False), ('HD now', hd, False), ('Draw here', None, False)])
    return pieces


def main():
    choices = json.load(open(sys.argv[1]))
    out = Path(sys.argv[2]); out.mkdir(parents=True, exist_ok=True)
    wanted = {v['key']: v for v in choices.values() if v['act'] == 'redraw'}
    index = {}
    grouped = set()
    for name, parts in GROUPS.items():
        resolved = []
        for suf, x, y in parts:
            k = next(k for k in wanted if k.endswith(suf))
            resolved.append((k, x, y)); grouped.add(k)
        index[name + '.psd'] = build(name, resolved, out)
    for k, v in sorted(wanted.items(), key=lambda kv: (kv[1]['cat'], kv[0])):
        if k in grouped:
            continue
        name = f"{v['cat']}_{k[-8:]}"
        index[name + '.psd'] = build(name, [(k, 0, 0)], out)
    (out / 'pieces.json').write_text(json.dumps(index, indent=1))
    print(len(index), 'files')


if __name__ == '__main__':
    main()
