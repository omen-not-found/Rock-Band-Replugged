"""The note highway's silver frame, redrawn crisp at 8x:

  0000000057d800aede5b8160  32x64: a side rail, a chrome tube with a dark
      twisted band wound round it, trim strips each side; it tiles down.
  00000000617d60593c98d65e  128x64: the bar the gems sit under: a grey plate
      (dark bevel at the top, lighter towards its bottom, narrowing to a
      trapezoid) between two short twisted posts.

Both are drawn from the original's measured shading (the tube's brightness
across, the plate's down), with the band and the plate's soft wave pattern
made as shapes, so every edge stays sharp however big the frame is drawn.

    draw_highway_frame.py ORIGINALS_DIR OUT_DIR [scale=8]
"""
import sys, os
import numpy as np
from PIL import Image

src, out = sys.argv[1], sys.argv[2]
S = int(sys.argv[3]) if len(sys.argv) > 3 else 8
SS = 3
TAU = 2 * np.pi
os.makedirs(out, exist_ok=True)


def grid(w, h):
    yy, xx = np.mgrid[0:h * S * SS, 0:w * S * SS].astype(np.float32)
    return (xx + 0.5) / (S * SS), (yy + 0.5) / (S * SS)        # in original pixels


def down(a):
    h, w = a.shape[0] // SS, a.shape[1] // SS
    return a.reshape(h, SS, w, SS, *a.shape[2:]).mean(axis=(1, 3))


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


# The rail's brightness across, from the original: its brightest value in
# each column (the band only ever darkens it).
rail = np.asarray(Image.open(f'{src}/0000000057d800aede5b8160.png').convert('L')).astype(np.float32)
profile = np.percentile(rail, 90, axis=0)                     # 32 values


def tube(xx, yy, x0, x1, period, phase=0.0, mirror=False):
    """A twisted tube between x0 and x1 (original pixels): grey values. The
    band winds round it `period` pixels a turn, two bands a turn."""
    u = np.clip((xx - x0) / (x1 - x0), 0, 1)
    if mirror: u = 1 - u
    base = np.interp(u * 32, np.arange(32) + 0.5, profile)
    # Inside the tube proper (between its dark edge and its right shadow).
    cyl = np.clip((u * 32 - 4.5) / (26.5 - 4.5), 0, 1)
    theta = np.arcsin(np.clip(2 * cyl - 1, -1, 1))             # -pi/2 .. pi/2 across the front
    t = (yy / period + theta / TAU * 1.0 + phase) * 2            # two bands a turn
    f = t - np.floor(t)
    # Band: dark from f=0 to 0.22, with a soft lower shoulder and a light
    # edge just under it (the tube's round lit side).
    width = 0.20
    dark = smooth(0.0, 0.03, f) * (1 - smooth(width - 0.03, width, f))
    shade = 1 - smooth(width, width + 0.12, f)
    lit = smooth(width, width + 0.03, f) * (1 - smooth(width + 0.05, width + 0.14, f))
    front = (cyl > 0) & (cyl < 1)
    v = base * (1 - 0.25 * shade * front) + 40 * lit * front
    v = np.where(front & (dark > 0), v * (1 - dark) + 30 * dark, v)
    return v


def save(rgb, a, name):
    img = np.dstack([rgb, a[..., None] * 255]).clip(0, 255).astype(np.uint8)
    Image.fromarray(img, 'RGBA').save(os.path.join(out, name))


# The rail: 32x64, tiling down (64 / 32 = two turns).
xx, yy = grid(32, 64)
v = tube(xx, yy, 0, 32, 32.0)
tint = np.array([0.97, 1.0, 1.03], np.float32)
save(down(v)[..., None] * tint, np.ones(down(v).shape, np.float32), '0000000057d800aede5b8160.png')

# The bar: 128x64.
xx, yy = grid(128, 64)
v = np.zeros(xx.shape, np.float32); a = np.zeros(xx.shape, np.float32)
posts = (yy < 33)
left, right = posts & (xx < 16), posts & (xx >= 112)
v = np.where(left, tube(xx, yy, 0, 16, 16.0), v)
v = np.where(right, tube(xx, yy, 112, 128, 16.0, 0.25, mirror=True), v)
a = np.where(left | right, 1.0, a)
# The plate: rows 31..56, full width to row 42, then one pixel in each side a row.
inset = np.clip(yy - 42.0, 0, None)
inside = (yy >= 31.5) & (yy < 56.0) & (xx >= inset) & (xx <= 128 - inset)
rows = [31.5, 32.5, 33.5, 34.5, 36.5, 39.5, 43.0, 47.0, 50.5, 53.0, 54.5, 55.5]
vals = [109, 140, 30, 60, 80, 108, 128, 150, 168, 188, 172, 150]
g = np.interp(yy, rows, vals)
# The original's soft "flame" teeth: a lighter wave rising into the darker
# band above it, 14 pixels apart.
wave = (1.1 * np.cos(TAU * xx / 14.2) + 0.4 * np.cos(TAU * xx / 7.1 + 1.0)) * smooth(36.0, 40.0, yy)
g2 = np.interp(yy + wave, rows, vals)
g = g2
edge = np.clip(1 - np.abs(xx - inset) / 0.9, 0, 1) + np.clip(1 - np.abs(xx - (128 - inset)) / 0.9, 0, 1)
g = np.where(yy > 42, g * (1 - 0.35 * np.clip(edge, 0, 1)), g)    # a darker rim on the slanted sides
v = np.where(inside, g, v)
a = np.where(inside, np.where(yy < 32.5, 0.64, 1.0), a)
# The faint shadow outside the slanted sides.
shadow = (yy >= 42) & (yy < 56) & ~inside
a = np.where(shadow & ~(left | right), 0.05, a)
v = np.where(shadow & ~(left | right), 20, v)
tint = np.array([0.95, 0.99, 1.02], np.float32)
save(down(v)[..., None] * tint, down(a), '00000000617d60593c98d65e.png')
print('wrote', out)
