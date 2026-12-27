"""The wide Steam cover (horizontal capsule), from the player's own game.

    make_wide_cover.py MENU_FRAME LOGO OUT_DIR

MENU_FRAME: the main menu at 5x (2400x1360) without its logo, wings, text and
selection bar (captured with those textures blank); LOGO: the logo with
transparency. The wings the game's own logo sits in are left out: empty, they
looked unfinished. Nothing it reads or writes is kept in the repository.
"""
import sys

import numpy as np
from PIL import Image, ImageFilter

W, H = 1840, 860


def shadow_of(layer, blur, strength):
    alpha = layer.split()[3].filter(ImageFilter.GaussianBlur(blur)).point(lambda v: min(255, int(v * strength)))
    out = Image.new('RGBA', layer.size, (0, 0, 0, 0))
    out.putalpha(alpha)
    return out


def trimmed(path):
    image = Image.open(path).convert('RGBA')
    return image.crop(image.getchannel('A').point(lambda v: 255 if v > 8 else 0).getbbox())


def main():
    menu, logo_path, out = sys.argv[1:4]
    plate = Image.open(menu).convert('RGB').crop((0, 95, 2310, 95 + round(2310 * H / W))).resize((W, H), Image.LANCZOS)
    a = np.asarray(plate).astype(np.float32)
    yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
    cx, cy = 1180.0, 470.0
    # The stage video behind the menu fades out, and a faint light sits
    # behind the logo.
    near = np.exp(-(((xx - cx) / 640) ** 2 + ((yy - cy) / 330) ** 2) ** 1.5)[..., None]
    a *= 1.0 - 0.72 * near
    # What lies on the stage floor, under the logo.
    floor = np.clip((yy - 560) / 60, 0, 1) * np.clip((xx - 470) / 90, 0, 1) * np.clip((1600 - xx) / 60, 0, 1)
    a *= 1.0 - 0.93 * floor[..., None]
    light = np.exp(-(((xx - cx) / 520) ** 2 + ((yy - cy) / 270) ** 2))[..., None]
    a += light * np.array([6.0, 58.0, 74.0], np.float32)
    canvas = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).convert('RGBA')
    logo = trimmed(logo_path)
    width = 1090
    logo = logo.resize((width, round(logo.height * width / logo.width)), Image.LANCZOS)
    layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    layer.alpha_composite(logo, (round(cx - width / 2), round(cy - 10 - logo.height / 2)))
    canvas.alpha_composite(shadow_of(layer, 22, 2.0))
    canvas.alpha_composite(layer)
    final = canvas.convert('RGB')
    final.save(f'{out}/wide_{W}x{H}.png')
    final.resize((W // 2, H // 2), Image.LANCZOS).save(f'{out}/wide_{W // 2}x{H // 2}.png')


if __name__ == '__main__':
    main()
