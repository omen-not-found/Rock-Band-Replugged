"""Blank keys for keycaps.ini's `base`: the keyboard button sheet with its
baked-in key names erased, to be shaded afterwards by button_effects.py
like the other button sheets, so the port draws the bound keys' names on
keys that match ØMEN's shaded buttons.

Takes the sheet as it was before the effects (flat key faces): a name is
dark ink inside a key's light face, i.e. dark pixels the dark outline
around the keys does not reach; it and its soft rim become the face's
colour.

    blank_keycaps.py FLAT_KEYBOARD.png OUT.png
"""
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

src, out = sys.argv[1], sys.argv[2]
a = np.asarray(Image.open(src).convert('RGBA'), np.float32).copy()
L = a[..., :3].mean(2)
alpha = a[..., 3]
# Dark or see-through pixels, flooded from outside: the outline and the
# background. Dark pixels the flood misses are the names.
dark = ((L < 150) | (alpha < 128)).astype(np.uint8) * 255
flood = Image.fromarray(dark, 'L').copy()
ImageDraw.floodfill(flood, (0, 0), 128)
core = np.asarray(flood) == 255
ink = (np.asarray(Image.fromarray(core.astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(7))) > 0) & (alpha > 200)
face = (L >= 205) & (alpha > 200) & ~ink
colour = np.median(a[face][:, :3], 0)
a[ink, :3] = colour
print('face colour', colour, 'name pixels', int(ink.sum()))
Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), 'RGBA').save(out)
