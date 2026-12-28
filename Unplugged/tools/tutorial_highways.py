"""The three pictures of the highway in the Overview lesson, from the game itself.

They are half-size screenshots of the PSP game, which no upscale makes good. The port draws the same scenes at 4K, so
these are new screenshots of them, with what the lesson had over them (button prompts, message box) taken away and
the outlines of the crowd meter and the score drawn again.

    tutorial_highways.py DRUMS.bmp VOCALS.bmp PHRASE.bmp NOTES.bmp OUT_DIR
      3840x2160: Track Switching with the drums, then the microphone in the middle; Putting it Together with the
      phrase's frame coming, and a little later with a green note close to the player.
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

KEYS = ('000000002db060729baa90a6', '0000000090d87c280ef95fdf', '000000009163c8d91c8b9db4')
# the button prompts on the bar: left, right, and the clean columns next to them
PROMPTS = ((1345, 1505, 1330, 1520), (1680, 1815, 1665, 1830), (1975, 2205, 1960, 2215), (2300, 2520, 2262, 2535))
BAR = 1762                      # the bar's lower edge


def edges(y):
    """The highway's outer lines."""
    return 1344 - (y - 1634) * 0.4118, 2496 + (y - 1634) * 0.4118


def clean(img, lanes):
    a = np.asarray(img).astype(np.float32).copy()
    for x0, x1, l, r in PROMPTS:
        t = np.linspace(0, 1, x1 - x0)[None, :, None]
        left, right = a[1716:BAR, l - 6:l].mean(1), a[1716:BAR, r:r + 6].mean(1)
        a[1716:BAR, x0:x1] = left[:, None] * (1 - t) + right[:, None] * t
        if not lanes:
            a[BAR:1900, max(x0 - 30, 1335):min(x1 + 30, 2512)] = 0
    if lanes:                   # below the bar only the lines between the lanes: each row again, without colour
        c = a[BAR:1900]
        inside = np.zeros(c.shape[:2], bool)
        for i in range(len(c)):
            l, r = edges(BAR + i)
            inside[i, round(l) + 4:round(r) - 4] = True
        c[inside & (c.max(2) - c.min(2) > 12)] = 0
        for i, row in enumerate(c):
            y = BAR + i
            l, r = edges(y)
            for x0, x1, *_ in PROMPTS:
                lines = [l + (r - l) * k / 4 for k in range(5)]
                for x in range(x0 - 30, x1 + 30):
                    if min(abs(x - v) for v in lines) > 26:
                        row[x] = 0
    a[380:760, 1240:2600] = 0   # the message box
    ear = Image.fromarray(a[1620:1760, 2515:2640].astype(np.uint8))
    a[1620:1760, 2515:2640] = np.asarray(ear.filter(ImageFilter.MedianFilter(9)))
    return a


def finish(a, out):
    # the texture shows rows 16 to 272 of the 480x272 screen, at half size, in its first 240 columns
    top = round(16 / 272 * 2160)
    img = Image.fromarray(a.clip(0, 255).astype(np.uint8)).crop((0, top, 3840, 2160)).resize((1920, 1024), Image.LANCZOS)
    full = Image.new('RGBA', (2048, 1024), (0, 0, 0, 0))
    full.paste(img, (0, 0))
    d = ImageDraw.Draw(full)
    for x0, y0, x1, y1 in ((3, 3, 9, 73), (192, 3, 237, 13)):
        d.rectangle((x0 * 8, y0 * 8, x1 * 8 - 1, y1 * 8 - 1), outline=(58, 64, 58, 255), width=6)
    full.save(out)


def main():
    drums, vocals, phrase, notes = (Image.open(p).convert('RGB') for p in sys.argv[1:5])
    out = Path(sys.argv[5])
    a, b = clean(phrase, True), np.asarray(notes).astype(np.float32)
    for y in range(1085, 1620):
        l, r = edges(y)
        a[y, round(l) + 10:round(r) - 10] = b[y, round(l) + 10:round(r) - 10]
    for key, img in zip(KEYS, (clean(drums, False), clean(vocals, False), a)):
        finish(img, out / f'{key}.png')


if __name__ == '__main__':
    main()
