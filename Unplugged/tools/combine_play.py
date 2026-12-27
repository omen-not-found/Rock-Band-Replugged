"""Builds the HD copies of newly captured textures from the two AI upscales
(texture_work/play_photo, play_illus) and the originals (play_src):

  graphic  (cut-out shapes: a real alpha mask)  drawing AI, alpha edges made crisp
  soft     (glows and smooth shading)           plain smooth upscale
  surface  (everything else: walls, wood, signs) 60 % photo AI, 20 % drawing AI, 20 % smooth

    combine_play.py <out_dir>
"""
import os
import sys

import numpy as np
from PIL import Image

W = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'texture_work')
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
kinds = {}
for name in sorted(os.listdir(os.path.join(W, 'play_src'))):
    if not name.endswith('.png'):
        continue
    src = Image.open(os.path.join(W, 'play_src', name)).convert('RGBA')
    w, h = src.size
    a = np.asarray(src, np.float32)
    smooth = np.asarray(src.resize((w * 4, h * 4), Image.BICUBIC), np.float32)
    photo = np.asarray(Image.open(os.path.join(W, 'play_photo', name)).convert('RGBA').resize((w * 4, h * 4)), np.float32)
    illus = np.asarray(Image.open(os.path.join(W, 'play_illus', name)).convert('RGBA').resize((w * 4, h * 4)), np.float32)
    alpha = a[..., 3]
    clear, solid = (alpha < 16).mean(), (alpha > 240).mean()
    rgb = a[..., :3] * (alpha[..., None] / 255)
    detail = (np.abs(np.diff(rgb, axis=0)).mean() + np.abs(np.diff(rgb, axis=1)).mean()) / 2
    if clear > 0.08 and solid > 0.08 and clear + solid > 0.7:
        kind = 'graphic'
        px = illus.copy()
        t = np.clip((px[..., 3] / 255 - 0.3) / 0.4, 0, 1)
        px[..., 3] = 255 * t * t * (3 - 2 * t)
    elif detail < 2.5:
        kind = 'soft'
        px = smooth
    else:
        kind = 'surface'
        px = 0.6 * photo + 0.2 * illus + 0.2 * smooth
        px[..., 3] = smooth[..., 3] if alpha.min() < 250 else 255
    kinds[kind] = kinds.get(kind, 0) + 1
    Image.fromarray(np.clip(px, 0, 255).astype(np.uint8), 'RGBA').save(os.path.join(out, name))
print(kinds)
