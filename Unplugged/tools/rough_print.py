"""Rough a too-smooth ML upscale into a hand-printed look: flat screen-print
colours, a bold black ink layer with ragged edges, a little misregistration,
and paper and ink grain.

    rough_print.py IN.png OUT.png [colours=7] [seed=1] [strength=1.0]

strength 1 is the full print; lower keeps more of the drawing's detail.
"""
import sys
import numpy as np, cv2
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
K = int(sys.argv[3]) if len(sys.argv) > 3 else 7
rng = np.random.default_rng(int(sys.argv[4]) if len(sys.argv) > 4 else 1)
S = float(sys.argv[5]) if len(sys.argv) > 5 else 1.0

im = np.asarray(Image.open(src).convert('RGBA'), np.float32) / 255
h, w = im.shape[:2]
rgb, a = im[..., :3], im[..., 3]

# 1. lose the invented hair detail: down to half, mean-shift, back up
f = 0.5 + 0.5 * (1 - S)
small = cv2.resize((rgb * 255).astype(np.uint8), (int(w * f), int(h * f)), interpolation=cv2.INTER_AREA)
small = cv2.pyrMeanShiftFiltering(small, max(2, int(6 * S)), max(8, int(22 * S)))
simple = cv2.resize(small, (w, h), interpolation=cv2.INTER_CUBIC).astype(np.float32) / 255

# 2. flat colours (k-means over the drawn pixels, ink excluded)
lum = simple @ np.array([0.3, 0.59, 0.11], np.float32)
sel = (a > 0.5) & (lum > 0.16)
data = simple[sel].reshape(-1, 3)
sample = data[rng.choice(len(data), min(60000, len(data)), replace=False)]
_, _, centres = cv2.kmeans(sample, K, None, (cv2.TERM_CRITERIA_EPS + cv2.TERM_CRITERIA_MAX_ITER, 30, 0.002), 4, cv2.KMEANS_PP_CENTERS)
d = ((simple[..., None, :] - centres[None, None]) ** 2).sum(-1)
lab = d.argmin(-1).astype(np.uint8)
lab = cv2.medianBlur(lab, 5 if S > 0.7 else 3)
flat = centres[lab]
# keep some of the drawing's own shading inside each flat colour
detail = rgb @ np.array([0.3, 0.59, 0.11], np.float32) - cv2.GaussianBlur(rgb @ np.array([0.3, 0.59, 0.11], np.float32), (0, 0), 3)
flat = np.clip(flat + detail[..., None] * (1 - S) * 1.2, 0, 1)

# 3. ink: the dark strokes, thickened a touch and with ragged edges
noise = cv2.GaussianBlur(rng.standard_normal((h, w)).astype(np.float32), (0, 0), 1.6)
noise /= noise.std()
inkv = cv2.GaussianBlur(lum, (0, 0), 0.6 + 0.6 * S) + noise * 0.035
ink = np.clip((0.2 - inkv) / 0.05, 0, 1)
ink = cv2.morphologyEx(ink, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))

# 4. print: colour layer nudged off the ink (misregistration), ink on top
M = np.float32([[1, 0, 2.0 * S], [0, 1, -1.5 * S]])
flat = cv2.warpAffine(flat, M, (w, h), borderMode=cv2.BORDER_REFLECT)
paper = 1 + cv2.GaussianBlur(rng.standard_normal((h, w)).astype(np.float32), (0, 0), 0.7) * 0.05 \
          + cv2.GaussianBlur(rng.standard_normal((h, w)).astype(np.float32), (0, 0), 5) * 0.04
flat = np.clip(flat * paper[..., None], 0, 1)
# patchy coverage of the colour, like a worn screen
wear = cv2.GaussianBlur(rng.standard_normal((h, w)).astype(np.float32), (0, 0), 2.5)
flat = flat * (1 - np.clip(wear - 1.6, 0, 0.35 * S)[..., None])
inkcol = np.array([0.06, 0.05, 0.05]) * (1 + noise[..., None] * 0.15)
out = flat * (1 - ink[..., None]) + inkcol * ink[..., None]

# edges of the cut-out: keep the shape, but rough the rim
rim = np.clip(a + noise * 0.08 * (a > 0.02) * (a < 0.98), 0, 1)
Image.fromarray((np.dstack([np.clip(out, 0, 1), rim]) * 255 + 0.5).astype(np.uint8), 'RGBA').save(dst)
