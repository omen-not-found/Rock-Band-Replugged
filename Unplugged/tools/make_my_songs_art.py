"""Makes the My Songs screen's art from the player's own game: a capture of the
song list (Quickplay's SELECT SONG screen, as the port's `shot` or
SCREENSHOT_DIR writes it: 960x544, or a multiple from a bigger window) with its text taken out.

    make_my_songs_art.py capture.png OUT_DIR [--title-hidden]

--title-hidden: the capture was taken with UNPLUGGED_HIDE_TEXT_IN=90,24,262,63,
so the title and the line under it are not in it and are left as they are
(otherwise they are filled from the pixels around them, which blurs).
--banner=PNG: makes the category bar from this picture of the banner texture
(0000000081b0a892cda5d410, as the pack has it), tinted teal as the game
tints it, rather than from the capture.

Writes OUT_DIR/my_songs_background.png (the screen with empty rows, empty
panels and an empty button bar, at least twice the size) and
OUT_DIR/my_songs_header.png (the teal category bar, empty). Nothing of the
game is kept in this repository; the port looks for these files in the ui
folder next to the program and draws plain panels without them.
"""
import sys
import numpy as np
from PIL import Image, ImageFilter

# Where things are on the 960x544 song list.
LIST_X0, LIST_X1 = 318, 893          # the list's rows, scrollbar excluded
ROW_TOP, ROW_PITCH = 137, 40         # the first row's top edge, rows 40 apart
HIGHLIGHT_ROW, HEADER_ROW = 0, 2     # the yellow bar and the teal category bar


def fill(img, mask, radius):
    """Fills `mask` from the pixels around it (a normalised blur)."""
    valid = (~mask).astype(np.float32)
    weight = np.asarray(Image.fromarray((valid * 255).astype(np.uint8)).filter(
        ImageFilter.GaussianBlur(radius))).astype(np.float32) / 255
    out = img.copy()
    for c in range(3):
        ch = Image.fromarray(np.clip(img[..., c] * valid, 0, 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(radius))
        filled = np.asarray(ch).astype(np.float32) / np.maximum(weight, 1e-3)
        out[..., c][mask] = filled[mask]
    return out


def rebuild(img, x0, y0, x1, y1, period, skip):
    """Rebuilds a patterned area from the pattern itself: each pixel becomes
    the median of its repeats (every `period` pixels across and down) that
    `skip` does not cover, so text and bars on top of it disappear."""
    area = img[y0:y1, x0:x1]
    keep = ~skip[y0:y1, x0:x1]
    h, w = keep.shape
    samples = []
    for dy in range(-(h // period) - 1, h // period + 2):
        for dx in range(-(w // period) - 1, w // period + 2):
            oy, ox = dy * period, dx * period
            shifted = np.full(area.shape, np.nan, np.float32)
            ys, yd = (slice(max(0, oy), min(h, h + oy)), slice(max(0, -oy), min(h, h - oy)))
            xs, xd = (slice(max(0, ox), min(w, w + ox)), slice(max(0, -ox), min(w, w - ox)))
            if ys.start >= ys.stop or xs.start >= xs.stop: continue
            part = area[ys, xs].copy()
            part[~keep[ys, xs]] = np.nan
            shifted[yd, xd] = part
            samples.append(shifted)
    med = np.nanmedian(np.stack(samples), axis=0)
    bad = np.isnan(med)
    med[bad] = area[bad]
    img[y0:y1, x0:x1] = med


def main():
    src, out_dir = sys.argv[1], sys.argv[2]
    title_hidden = "--title-hidden" in sys.argv[3:]
    pic = Image.open(src).convert('RGB')
    # Work at the capture's own size (960x544 or a multiple, such as a 4x
    # window's 1920x1088): every place below is given on the 960x544 screen.
    S = max(1, round(pic.width / 960))
    im = np.asarray(pic.resize((960 * S, 544 * S), Image.LANCZOS)).astype(np.float32)
    h, w, _ = im.shape
    lum = im @ np.array([0.299, 0.587, 0.114], np.float32)
    mask = np.zeros((h, w), bool)
    k = lambda v: int(round(v * S))

    def box(x0, y0, x1, y1, cond):
        m = np.zeros((h, w), bool)
        m[k(y0):k(y1), k(x0):k(x1)] = cond[k(y0):k(y1), k(x0):k(x1)]
        return m

    def grow(m, size):
        size = size * S + (1 - S % 2) if S > 1 else size
        return np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(size))) > 0

    # The two panels are one damask tile, 128 pixels square: rebuild them
    # from it, leaving out the text, its shadow and the two coloured bars.
    text = grow(box(330, 140, 895, 420, lum > 90) | box(66, 140, 262, 432, lum > 70), 9)
    bars = np.zeros((h, w), bool)
    for r in (HIGHLIGHT_ROW, HEADER_ROW):
        top = ROW_TOP + ROW_PITCH * r
        bars[k(top - 1):k(top + ROW_PITCH + 2), :] = True
    header = im[k(ROW_TOP + ROW_PITCH * HEADER_ROW):k(ROW_TOP + ROW_PITCH * (HEADER_ROW + 1) + 1), k(LIST_X0):k(LIST_X1)].copy()
    rebuild(im, k(LIST_X0), k(137), k(LIST_X1), k(421), k(128), text | bars)
    # The left panel's text sits at the same place in every repeat, so it is
    # rebuilt from the list's clean tile, which lines up with it.
    T = k(128)
    tile = np.zeros((T, T, 3), np.float32)
    count = np.zeros((T, T, 1), np.float32)
    for y in range(k(140), k(420)):
        for x0 in range(k(LIST_X0 + 4), k(LIST_X1 - 4), T):
            xs = np.arange(x0, min(x0 + T, k(LIST_X1 - 4)))
            tile[y % T, xs % T] += im[y, xs]
            count[y % T, xs % T] += 1
    tile /= np.maximum(count, 1)
    ly, lx = np.mgrid[k(139):k(434), k(64):k(264)]
    sl = (slice(k(139), k(434)), slice(k(64), k(264)))
    im[sl] = np.where(text[sl][..., None], tile[ly % T, lx % T], im[sl])
    # The header bar's arcs repeat every 64 pixels across.
    hl = np.asarray(Image.fromarray(header.astype(np.uint8)).convert('L')).astype(np.float32)
    header_text = grow(hl > 150, 7)
    header_text[:3 * S] = False
    header_text[-3 * S:] = False
    rebuild(header, 0, 3 * S, header.shape[1], header.shape[0] - 3 * S, k(64), header_text)
    # The text's lowest pixels (the brackets' tails) reach the bar's bottom
    # edge, which the rebuild leaves alone: there, a bright pixel takes its
    # row's usual colour.
    for y in range(header.shape[0] - 4 * S, header.shape[0]):
        bright = hl[y] > 120
        if bright.any(): header[y, bright] = np.median(header[y, ~bright], axis=0)
    if not title_hidden:
        # The title.
        mask |= grow(box(196, 58, 430, 93, lum > 110), 9)
    im = fill(im, mask, 9 * S)

    if not title_hidden:
        # The light title bar under the title is a horizontal gradient.
        ramp = np.linspace(0.0, 1.0, k(520) - k(190))[:, None]
        for y in range(k(92), k(124)):
            a, b = im[y, k(183):k(188)].mean(0), im[y, k(522):k(527)].mean(0)
            im[y, k(190):k(520)] = a * (1 - ramp) + b * ramp

    # The button bar: every row of it is close to one colour.
    for y in range(k(470), h):
        im[y, :] = np.median(im[y, :], axis=0)

    def save(a, name):
        img = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
        if S == 1: img = img.resize((img.width * 2, img.height * 2), Image.LANCZOS)
        img.save(f'{out_dir}/{name}')

    save(im, 'my_songs_background.png')
    banner = [a.split('=', 1)[1] for a in sys.argv[3:] if a.startswith('--banner=')]
    if banner:
        # The game draws it with the colour 0xffa5a30a (ABGR) over the row.
        tex = Image.open(banner[0]).convert('RGB').resize((header.shape[1], header.shape[0]), Image.LANCZOS)
        header = np.asarray(tex).astype(np.float32) * np.array([0x0a, 0xa3, 0xa5], np.float32) / 255
    save(header, 'my_songs_header.png')
    print('wrote', out_dir, 'at', S, 'x')


if __name__ == '__main__':
    main()
