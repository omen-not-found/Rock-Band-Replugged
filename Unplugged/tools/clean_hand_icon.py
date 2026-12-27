"""The red "rock on" hands of a drums rating at the top tier (Choose
Difficulty): texture 000000008cb9d7dbe75a700e, a 32x32 grey hand the game
tints red. A stand-in until it is redrawn by hand: the 4x ML upscale
(upscale_textures.ps1), doubled again, with its edge sharpened.

    clean_hand_icon.py UPSCALED_PNG OUT_DIR
"""
import sys, os
import numpy as np
from PIL import Image, ImageFilter

im = Image.open(sys.argv[1]).convert('RGBA')
im = im.resize((im.width * 2, im.height * 2), Image.LANCZOS)
a = np.asarray(im).astype(np.float32)
alpha = a[..., 3] / 255
alpha = np.clip((alpha - 0.5) / 0.12 + 0.5, 0, 1)                # a sharp edge
tone = a[..., :3].mean(axis=2)                                  # the upscale's own shading
out = np.dstack([tone, tone, tone, alpha * 255]).clip(0, 255).astype(np.uint8)
img = Image.fromarray(out, 'RGBA')
os.makedirs(sys.argv[2], exist_ok=True)
img.save(os.path.join(sys.argv[2], '000000008cb9d7dbe75a700e.png'))
print('wrote', img.size)
