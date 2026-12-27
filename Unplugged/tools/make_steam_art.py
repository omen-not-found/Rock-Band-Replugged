"""Steam library artwork for the port (SteamGridDB's sizes), made from the
player's own game: frames the port captured at 5x with the title logo and the
font hidden, and the PC Edition logo from the texture pack work.

    make_steam_art.py TITLE_FRAME MENU_FRAME LOGO ICON OUT_DIR

TITLE_FRAME: the title screen without its logo (2400x1360); MENU_FRAME: the
main menu without its logo; LOGO: the tagged title logo with transparency;
ICON: the program's icon as a PNG. Nothing it reads or writes is kept in the
repository.
"""
import sys
import numpy as np
from PIL import Image, ImageFilter


def erase_bright(img, box, threshold=150, grow=9, radius=12):
    """Fills bright text inside `box` (x0, y0, x1, y1) from its surroundings."""
    a = np.asarray(img.convert('RGB')).astype(np.float32)
    lum = a @ np.array([0.299, 0.587, 0.114], np.float32)
    m = np.zeros(lum.shape, bool)
    x0, y0, x1, y1 = box
    m[y0:y1, x0:x1] = lum[y0:y1, x0:x1] > threshold
    m = np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(grow))) > 0
    valid = (~m).astype(np.float32)
    w = np.asarray(Image.fromarray((valid * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(radius))).astype(np.float32) / 255
    for c in range(3):
        ch = np.asarray(Image.fromarray(np.clip(a[..., c] * valid, 0, 255).astype(np.uint8)).filter(
            ImageFilter.GaussianBlur(radius))).astype(np.float32)
        a[..., c][m] = (ch / np.maximum(w, 1e-3))[m]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def cover(img, w, h, cx=0.5, cy=0.5):
    """Scales `img` to fill w x h and crops around (cx, cy)."""
    s = max(w / img.width, h / img.height)
    r = img.resize((round(img.width * s), round(img.height * s)), Image.LANCZOS)
    x = round((r.width - w) * cx)
    y = round((r.height - h) * cy)
    return r.crop((x, y, x + w, y + h))


def put_logo(canvas, logo, width, cx, cy, shadow=True):
    lw = round(width)
    lh = round(logo.height * lw / logo.width)
    l = logo.resize((lw, lh), Image.LANCZOS)
    x, y = round(canvas.width * cx - lw / 2), round(canvas.height * cy - lh / 2)
    if shadow:
        alpha = l.split()[3].filter(ImageFilter.GaussianBlur(lw / 60))
        glow = Image.new('RGBA', l.size, (0, 0, 0, 0))
        glow.putalpha(alpha.point(lambda v: int(v * 0.85)))
        canvas.alpha_composite(glow, (x + lw // 160, y + lw // 120))
    canvas.alpha_composite(l, (x, y))


def vignette(img, strength=0.55):
    w, h = img.size
    yy, xx = np.mgrid[0:h, 0:w]
    d = np.sqrt(((xx - w / 2) / (w / 2)) ** 2 + ((yy - h / 2) / (h / 2)) ** 2)
    k = 1 - strength * np.clip(d - 0.6, 0, 1)
    a = np.asarray(img.convert('RGB')).astype(np.float32) * k[..., None]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).convert('RGBA')


def main():
    title_path, menu_path, logo_path, icon_path, out = sys.argv[1:6]
    title = Image.open(title_path).convert('RGB')
    # PRESS START sits low in the middle, over black.
    title = erase_bright(title, (880, 1080, 1520, 1210), threshold=120)
    title = title.convert('RGBA')
    logo = Image.open(logo_path).convert('RGBA')
    logo = logo.crop(logo.getbbox())

    menu = Image.open(menu_path).convert('RGB')
    # A leftover of the menu logo under the wings.
    menu = erase_bright(menu, (1400, 340, 1560, 400), threshold=170, grow=7, radius=8)
    menu = menu.crop((0, 0, menu.width, 1240)).convert('RGBA')   # above the button bar

    # Cover (portrait capsule): the main menu's tiger, the logo over its paws.
    tiger = menu.crop((0, 0, 826, 1240))
    for w, h, name in ((1200, 1800, 'cover_1200x1800'), (600, 900, 'cover_600x900')):
        c = vignette(cover(tiger, w, h, 0.4, 0.3), 0.3)
        put_logo(c, logo, w * 0.92, 0.5, 0.84)
        c.convert('RGB').save(f'{out}/{name}.png')

    # The wide cover (horizontal capsule): make_wide_cover.py.

    # Hero (the banner at the top of the game's page): the title screen's
    # tentacles, no logo; Steam lays the logo over it.
    for w, h, name in ((3840, 1240, 'hero_3840x1240'), (1920, 620, 'hero_1920x620')):
        cover(title, w, h, 0.5, 0.35).convert('RGB').save(f'{out}/{name}.png')

    # Logo, transparent, and the icon.
    big = logo.resize((logo.width * 2, logo.height * 2), Image.LANCZOS)
    big.save(f'{out}/logo.png')
    Image.open(icon_path).convert('RGBA').save(f'{out}/icon.png')
    print('wrote', out)


if __name__ == '__main__':
    main()
