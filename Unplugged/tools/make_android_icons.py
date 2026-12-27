#!/usr/bin/env python3
"""Makes the Android launcher icons from the port's emblem.

    make_android_icons.py <emblem.png> <res folder> [background, default #0b1a20]

Writes what PortableKit/packaging/android/build_apk.sh asks of a game: the
adaptive icon's picture, background colour and one-colour layer, and the
square icon of older launchers, at every density.
"""
import pathlib
import sys

from PIL import Image, ImageChops, ImageDraw

emblem = Image.open(sys.argv[1]).convert("RGBA")
res = pathlib.Path(sys.argv[2])
background = sys.argv[3] if len(sys.argv) > 3 else "#0b1a20"


# The round badge in the middle of the emblem's tile: the launcher has its own tile.
side = emblem.width
mask = Image.new("L", (side * 4, side * 4))
ImageDraw.Draw(mask).ellipse([side * 4 * low for low in (0.09, 0.09, 0.91, 0.91)], fill=255)
badge = emblem.copy()
badge.putalpha(mask.resize(emblem.size, Image.LANCZOS))
badge = badge.crop([round(side * edge) for edge in (0.085, 0.085, 0.915, 0.915)])


def on(size, inner, picture):
    out = Image.new("RGBA", (size, size))
    fitted = picture.resize((inner, inner), Image.LANCZOS)
    out.paste(fitted, ((size - fitted.width) // 2, (size - fitted.height) // 2))
    return out


for density, scale in (("mdpi", 1), ("hdpi", 1.5), ("xhdpi", 2), ("xxhdpi", 3), ("xxxhdpi", 4)):
    folder = res / f"mipmap-{density}"
    folder.mkdir(parents=True, exist_ok=True)
    # The launcher's mask keeps the middle 72 of 108; a circle, 66.
    front = on(round(108 * scale), round(62 * scale), badge)
    front.save(folder / "ic_launcher_foreground.png")
    light = front.convert("L").point(lambda v: min(255, max(0, (v - 40) * 2)))
    single = Image.new("RGBA", front.size, "white")
    single.putalpha(ImageChops.multiply(front.getchannel("A"), light))
    single.save(folder / "ic_launcher_monochrome.png")
    legacy = on(round(48 * scale), round(48 * scale), emblem)
    legacy.save(folder / "ic_launcher.png")
    legacy.save(folder / "ic_launcher_round.png")
(res / "values").mkdir(exist_ok=True)
(res / "values" / "ic_launcher_background.xml").write_text(
    '<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
    f'    <color name="ic_launcher_background">{background}</color>\n</resources>\n')
(res / "values" / "strings.xml").write_text(
    '<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
    '    <string name="app_name">Rock Band Replugged</string>\n</resources>\n')
