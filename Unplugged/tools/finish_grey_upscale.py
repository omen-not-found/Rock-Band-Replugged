"""Finishes an ML upscale of a grey metal texture (the note highway's frame,
0000000057d800aede5b8160 and 00000000617d60593c98d65e): scales it to SCALE
times the original's size and takes away the colour fringes the model adds
along transparent edges, by giving every pixel the original's own slight
blue-grey tint over the upscale's brightness.

    finish_grey_upscale.py ORIGINAL.png UPSCALED.png OUT.png SCALE
"""
import sys
import numpy as np
from PIL import Image

orig = Image.open(sys.argv[1]).convert('RGBA')
up = Image.open(sys.argv[2]).convert('RGBA')
S = int(sys.argv[4])
up = up.resize((orig.width * S, orig.height * S), Image.LANCZOS)
a = np.asarray(up).astype(np.float32)
o = np.asarray(orig).astype(np.float32)
m = o[..., 3] > 128
tint = (o[..., :3][m].mean(axis=0) / max(o[..., :3][m].mean(), 1.0)) if m.any() else np.ones(3)
lum = a[..., :3].mean(axis=2, keepdims=True)
rgb = lum * tint
Image.fromarray(np.dstack([rgb, a[..., 3:]]).clip(0, 255).astype(np.uint8), 'RGBA').save(sys.argv[3])
print('wrote', sys.argv[3], up.size, 'tint', tint.round(3))
