"""ui/movie_screen.png from a photograph of an old CRT on a table (a free
Pexels photo, see tv_photo_dl/SOURCE.txt): cropped to 1920x1088, its glass
cut out where the credits play (keeping a faint reflection and an inner
shadow over them), and graded toward the game: teal shadows, warm gold
highlights, a soft glow, grain and a vignette, framed on all four edges with
the song list's wavy banner. Writes movie_screen.png and .ini.

    make_tv_photo_scene.py PHOTO.jpg BANNER.png OUT_DIR
      BANNER: the song list's wavy category banner (81b0a892cda5d410),
      redrawn, framing all four edges
"""
import sys, os
import numpy as np
from PIL import Image, ImageFilter

W, H = 1920, 1088
FRAME_BANNER = sys.argv[2]
src = Image.open(sys.argv[1]).convert('RGB')
sw, sh = src.size
ch = round(sw * H / W)
top = min(max(0, round(sh * 0.085)), sh - ch)
photo = np.asarray(src.crop((0, top, sw, top + ch)).resize((W, H), Image.LANCZOS), np.float32) / 255
sx, sy = W / sw, H / ch
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)


def blur(a, r):
    im = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8))
    return np.asarray(im.filter(ImageFilter.GaussianBlur(r)), np.float32) / 255


lum = photo @ np.array([0.299, 0.587, 0.114], np.float32)
# The glass: a CRT's bulging rounded rectangle (a superellipse), fitted to
# this photo's screen, in the photo's own pixels.
GCX, GCY, GA, GB, GN = 1010, 792, 574, 440, 5.0
cx, cy = GCX * sx, (GCY - top) * sy
se = np.abs((xx - cx) / (GA * sx)) ** GN + np.abs((yy - cy) / (GB * sy)) ** GN
glass = se <= 1
hole = blur(glass.astype(np.float32), 1.5)
hole = np.clip((hole - 0.15) / 0.7, 0, 1)
ys, xs = np.nonzero(glass)
box = (xs.min(), ys.min(), xs.max() + 1, ys.max() + 1)

# --- The grade.
img = photo.copy()
# The game's palette as a gradient map: near-black navy shadows, deep teal
# mids (the song list's teal), warm cream-gold highlights (its menu gold),
# mixed over a little of the photo's own colour, with an S-curve for contrast.
L = np.clip((lum - 0.01) / 0.85, 0, 1)
L = 0.5 * L + 0.5 * L * L * (3 - 2 * L)                          # half an S-curve
stops = np.array([0.0, 0.3, 0.62, 0.85, 1.0])
cols = np.array([[0.03, 0.065, 0.08], [0.05, 0.2, 0.22], [0.10, 0.42, 0.42], [0.62, 0.58, 0.40], [1.0, 0.88, 0.62]])
gm = np.stack([np.interp(L, stops, cols[:, c]) for c in range(3)], -1)
img = 0.78 * gm + 0.22 * (0.5 * photo + 0.5 * lum[..., None]) * (0.4 + 0.6 * L[..., None])
# The background warmer, toward the menus' yellow; the set itself stays black.
warm_cols = np.array([[0.035, 0.06, 0.06], [0.16, 0.17, 0.10], [0.42, 0.36, 0.16], [0.80, 0.66, 0.32], [1.0, 0.9, 0.6]])
warm = np.stack([np.interp(L, stops, warm_cols[:, c]) for c in range(3)], -1)
dark = (np.clip((lum - 0.04) / 0.9, 0, 1) ** 1.35)[..., None] * np.array([0.9, 0.97, 1.0]) * 0.85
set_mask = blur(((xx > 318 * sx) & (xx < 2058 * sx) & (yy > (234 - top) * sy) & (yy < (1384 - top) * sy)).astype(np.float32), 4)[..., None]
img = (0.8 * warm + 0.2 * img) * (1 - set_mask) + dark * set_mask
# A soft glow on the highlights, then grain and a heavy vignette.
L = img @ np.array([0.299, 0.587, 0.114], np.float32)
glow = np.stack([blur(np.clip(img[..., c] * (L > 0.55), 0, 1), 14) for c in range(3)], -1)
img = img + glow * 0.25
v = ((xx - W / 2) / (W * 0.62)) ** 2 + ((yy - H * 0.47) / (H * 0.62)) ** 2
img *= np.clip(1.08 - 0.45 * v, 0.35, 1.08)[..., None]
rng = np.random.default_rng(3)
n = rng.normal(0, 1, (H, W)).astype(np.float32)
n = (n + np.roll(n, 1, 0) + np.roll(n, 1, 1)) / 1.7
img = img + n[..., None] * 0.022 * (0.4 + 0.6 * (1 - L))[..., None]
img = np.clip(img, 0, 1)
# The photo's old glass where it reaches past the cut-out (its corners are
# not quite this curve): painted down to the bezel's dark, so no light rim.
Lg = img @ np.array([0.299, 0.587, 0.114], np.float32)
band = blur(((se > 1) & (se < 1.6)).astype(np.float32), 2)
rim = band * np.clip((Lg - 0.1) / 0.12, 0, 1)
img = img * (1 - 0.88 * rim[..., None]) + np.array([0.025, 0.035, 0.04]) * 0.88 * rim[..., None]
# The set is on: lit LEDs on its control panel (in this crop's pixels): the
# channel row with channel 3 picked, and a red power light by the power button.
def led(x, y, r, col, glow):
    global img
    d = np.hypot(xx - x, yy - y)
    core = np.clip(1.2 - d / r, 0, 1)[..., None]
    halo = np.exp(-(d / (r * glow)) ** 2)[..., None]
    img = img * (1 - core) + np.array(col) * core + np.array(col) * halo * 0.55


for k, cx in enumerate((1415, 1440, 1467, 1495, 1525, 1552)):
    led(cx, 550, 4.5, (1.0, 0.18, 0.08) if k == 2 else (0.35, 0.09, 0.04), 3.2 if k == 2 else 1.6)
led(1517, 650, 3.5, (1.0, 0.12, 0.06), 4.0)
led(1600, 548, 2.5, (0.3, 1.0, 0.35), 3.5)                      # a small green standby light
# Chrome badge letters on the speaker grille, like old sets wore, and a
# small engraved plate under them saying what this is.
from PIL import ImageDraw, ImageFont
FONTS = os.environ.get('BADGE_FONTS', 'out/bin/fonts')


def text_mask(lines, font_path, sizes, width, gap):
    fonts = [ImageFont.truetype(os.path.join(FONTS, font_path[i]), sizes[i]) for i in range(len(lines))]
    hs = [f.getbbox(t)[3] - f.getbbox(t)[1] for f, t in zip(fonts, lines)]
    m = Image.new('L', (width * 2, (sum(hs) + gap * (len(lines) - 1) + 16) * 2))
    d = ImageDraw.Draw(m)
    y = 8
    for f, t, h in zip(fonts, lines, hs):
        f2 = f.font_variant(size=f.size * 2)
        bb = d.textbbox((0, 0), t, font=f2)
        d.text(((width * 2 - (bb[2] - bb[0])) / 2 - bb[0], y * 2 - bb[1]), t, font=f2, fill=255)
        y += h + gap
    return np.asarray(m.resize((width, m.height // 2), Image.LANCZOS), np.float32) / 255


def chrome(mask, x, y):
    global img
    h, w = mask.shape
    sl = (slice(y, y + h), slice(x, x + w))
    shadow = np.asarray(Image.fromarray((mask * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(2.5)), np.float32) / 255
    img[y + 3:y + 3 + h, x + 2:x + 2 + w] *= (1 - 0.85 * shadow)[..., None]
    t = np.linspace(0, 1, h)[:, None]
    metal = 0.55 + 0.45 * np.cos(t * 6.0) * np.exp(-t) + 0.15 * (1 - t)    # bright top, dark band, lighter bottom
    edge = np.clip(mask - np.roll(mask, 1, 0), 0, 1)                          # light catching the top edges
    col = np.clip(metal + edge * 0.6, 0, 1.2)[..., None] * np.array([0.92, 0.95, 1.0])
    img[sl] = img[sl] * (1 - mask[..., None]) + col * mask[..., None]


BX0, BX1 = 1388, 1630                                          # the grille, in this crop's pixels
badge = text_mask(['Rock Band', 'Replugged'], ['NewRocker-Regular.ttf'] * 2, [40, 40], BX1 - BX0, 2)
chrome(badge, BX0, 150)
plate_y = 150 + badge.shape[0] + 14
pw, ph = 216, 84
px = BX0 + (BX1 - BX0 - pw) // 2
pm = np.zeros((H, W), np.float32)
pm[plate_y:plate_y + ph, px:px + pw] = 1
pm = blur(pm, 1.0)
brushed = 0.62 + 0.06 * np.sin(yy * 2.1 + np.sin(xx * 0.05) * 3) + 0.12 * (1 - (yy - plate_y) / ph)
img = img * (1 - pm[..., None]) + (np.clip(brushed, 0, 1)[..., None] * np.array([0.88, 0.84, 0.72])) * pm[..., None]
small = text_mask(['Unofficial PC recomp', 'of Rock Band Unplugged', 'by \u00d8MEN \u00b7 2026'], ['Poppins-SemiBold.ttf'] * 3, [15, 15, 15], pw - 12, 5)
sy0 = plate_y + (ph - small.shape[0]) // 2
img[sy0:sy0 + small.shape[0], px + 6:px + pw - 6] *= (1 - 0.82 * small)[..., None]
for sx_, sy_ in ((px + 6, plate_y + 6), (px + pw - 6, plate_y + 6), (px + 6, plate_y + ph - 6), (px + pw - 6, plate_y + ph - 6)):
    d = np.hypot(xx - sx_, yy - sy_)
    img = img * (1 - np.clip(3 - d, 0, 1)[..., None] * 0.6)

# Decorations from the game's own menu art.
def tex(path):
    return np.asarray(Image.open(path).convert('RGBA'), np.float32) / 255


def over(dst, src, x, y):
    h, w = src.shape[:2]
    x0, y0, x1, y1 = max(x, 0), max(y, 0), min(x + w, W), min(y + h, H)
    if x0 >= x1 or y0 >= y1: return
    s_ = src[y0 - y:y1 - y, x0 - x:x1 - x]
    al = s_[..., 3:]
    dst[y0:y1, x0:x1] = dst[y0:y1, x0:x1] * (1 - al) + s_[..., :3] * al


def scaled(path, w, h):
    return np.asarray(Image.open(path).convert('RGBA').resize((w, h), Image.LANCZOS), np.float32) / 255


# The song list's wavy category banner along all four edges, in the game's teal.
BAN = 44
band = scaled(FRAME_BANNER, round(1024 * BAN / 64), BAN)
band[..., :3] = np.clip(band[..., :3] * np.array([0x0a, 0xa3, 0xa5]) / 255 * 1.5, 0, 1)
side = np.ascontiguousarray(np.rot90(band))            # the same banner, standing up
edge = np.minimum.reduce([xx - BAN, W - BAN - xx, yy - BAN, H - BAN - yy])
img = img * (1 - 0.55 * np.clip(1 - edge / 26, 0, 1))[..., None]   # a shadow inside the frame
for y in range(0, H, side.shape[0]):
    over(img, side, 0, y)
    over(img, side[:, ::-1], W - BAN, y)
for x in range(0, W, band.shape[1]):
    over(img, band, x, 0)
    over(img, band[::-1], x, H - BAN)
# --- The glass: the movie shows through, under a faint reflection and an inner shadow.
refl = np.clip((blur(lum, 1.2) - 0.62) / 0.3, 0, 1) * 0.22      # the photo's own brightest reflections
edge_d = blur(glass.astype(np.float32), 26)
inner = np.clip(1 - edge_d / 0.85, 0, 1) * glass * 0.7
a = 1 - hole
a = np.maximum(a, np.maximum(refl * hole, inner * hole))
col = np.where((refl > inner)[..., None], np.array([0.85, 0.9, 0.92]), np.zeros(3))
img = np.where(hole[..., None] > 0.5, col, img) * 1.0
out = sys.argv[3]
os.makedirs(out, exist_ok=True)
Image.fromarray(np.dstack([img * 255, a * 255]).clip(0, 255).astype(np.uint8), 'RGBA').save(os.path.join(out, 'movie_screen.png'))
with open(os.path.join(out, 'movie_screen.ini'), 'w', newline='\n') as f:
    f.write('; where the movie goes on movie_screen.png, in its pixels: left, top, right, bottom\n')
    f.write('screen = %d, %d, %d, %d\n' % box)
print('screen', box)
