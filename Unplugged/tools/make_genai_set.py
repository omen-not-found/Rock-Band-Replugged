"""Input files for repainting a game drawing with an image generator:
the drawing (joined if the game splits it) at 4x, smooth, with a 64 px empty
margin, on a plain background, plus a transparent version, its mask and a
prompt. Light drawings go on black, the others on white.

    make_genai_set.py OUT_DIR
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_procreate_kit as kit

M = 64
SETS = {
    'eagle': ([('00000000d58271ae83ef4f69', 0, 3), ('000000003ea8e2b7466d2a90', 0, 64),
               ('000000007aa7280b58d23dd9', 32, 0), ('0000000090fc2f2a61b8fec0', 141, 128, 16, 4)],
              'a tiger-striped eagle (griffin) leaping, with a white feathered head and open beak, tiger-striped '
              'body, golden scaly talons; painted, inked illustration'),
    'golden_tiger': ([('000000003003191c6355c779', 0, 0)],
                     'a golden tiger crouching, roaring, its body covered in ornate swirl patterns, drawn in gold and '
                     'dark ink, tattoo style'),
    'yellow_wings': ([('00000000cacba006555f15e5', 0, 0)], 'golden-yellow feathered wings, inked tattoo style'),
    'yellow_wing_2': ([('00000000d1c36dc78692028c', 0, 0)], 'a golden-yellow feathered wing, inked tattoo style'),
    'white_pattern': ([('00000000d687d5415a273d68', 0, 0)],
                      'a large ornate white and grey decorative pattern (paisley, swirls and fine line ornaments), '
                      'tattoo style'),
}

PROMPT = """Attached are three files of the same drawing, from my own copy of an old game, for a personal HD texture pack:
1. {n}_on_{bg}_{W}x{H}.png  - the drawing on a plain {bg} background (work from this one)
2. {n}_transparent_{W}x{H}.png - the same drawing with a transparent background
3. {n}_mask_{W}x{H}.png - its exact outline: white = drawing, black = empty

It shows {what}.

Please repaint it at high resolution, the way you did for the tigers before: as if an illustrator had redrawn it by hand, sharp and detailed, in exactly the same style.

Rules:
- Same canvas proportions ({W}x{H}); any resolution is fine.
- Same position, pose and outline: nothing moved, added or removed. Stay inside the mask; do not draw past the outline.
- Where the drawing ends in a straight edge, it is cut off on purpose: keep that straight edge exactly where it is; do not complete anything beyond it.
- Same style, same colours and the same light/dark values. Not photorealistic, not 3D.
- Where something is blurry, resolve it simply, following the surrounding shapes; do not invent new features.
- Background stays plain pure {bg} with nothing on it, with the same empty margin around the drawing.
"""


def main():
    out = Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
    for n, (parts, what) in SETS.items():
        o = out / n; o.mkdir(exist_ok=True)
        # a part may carry the size the game draws it at (x, y, w, h)
        ims = [(kit.original(k) if len(rest) == 2 else kit.original(k).resize(rest[2:], Image.BILINEAR), rest[0], rest[1])
               for k, *rest in parts]
        w = max(x + im.width for im, x, _ in ims); h = max(y + im.height for im, _, y in ims)
        d = Image.new('RGBA', (w, h))
        for im, x, y in ims:
            d.alpha_composite(im, (x, y))
        a = np.asarray(d, np.float32)
        lum = (a[..., :3].mean(2) / 255)[a[..., 3] > 128].mean()
        bg, col = ('black', (0, 0, 0)) if lum > 0.55 or n == 'white_pattern' else ('white', (255, 255, 255))
        W, H = w * 4 + 2 * M, h * 4 + 2 * M
        t = Image.new('RGBA', (W, H)); t.alpha_composite(d.resize((w * 4, h * 4), Image.BICUBIC), (M, M))
        t.save(o / f'{n}_transparent_{W}x{H}.png')
        b = Image.new('RGBA', (W, H), col + (255,)); b.alpha_composite(t)
        b.convert('RGB').save(o / f'{n}_on_{bg}_{W}x{H}.png')
        t.getchannel('A').save(o / f'{n}_mask_{W}x{H}.png')
        (o / f'prompt_{n}.txt').write_text(PROMPT.format(n=n, bg=bg, W=W, H=H, what=what))
        print(n, W, H, bg)


if __name__ == '__main__':
    main()
