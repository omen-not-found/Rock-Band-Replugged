"""Turns the D-pad arms of the HD button sheets (0000000090aa250a3cae5523) the
way the PSP's are: the body's point towards the middle of the D-pad, the flat
end outside. The sheets drawn by IconDraw.cs before this had it the other way.
The arms also get the round buttons' height: they were a tenth taller. The
arrow is drawn again: small, full and near the flat end. The fill's shading
and the grain stay.

    turn_dpad_arms.py IN.png OUT.png     (1024x512 sheets; psp, xbox, switch)
    env: DEPTH, TIP, ROUND, the point's shape (body()); MARK_W, MARK_H, MARK_AT, the arrow
"""
import os
import sys
import numpy as np
from PIL import Image, ImageFilter

SS = 8
DEPTH, TIP, ROUND = (float(os.environ.get(n, v)) for n, v in (('DEPTH', 0.5), ('TIP', 0), ('ROUND', 10)))
# the arrow's width and height, of the arm's width, and its tip's place, of the arm's length
MARK_W, MARK_H, MARK_AT = (float(os.environ.get(n, v)) for n, v in (('MARK_W', 0.40), ('MARK_H', 0.27), ('MARK_AT', 0.13)))


def boxes(a):
    """The arms' own boxes, from the alpha: row 1 items 2, 3 and row 2 items 2, 3."""
    rows, out = [], []
    on = a.any(1); y = 0
    while y < len(on):
        if on[y]:
            e = y
            while e < len(on) and on[e]: e += 1
            rows.append((y, e)); y = e
        y += 1
    for y0, y1 in rows:
        c = a[y0:y1].any(0); x = 0; items = []
        while x < len(c):
            if c[x]:
                e = x
                while e < len(c) and c[e]: e += 1
                ys = np.nonzero(a[y0:y1, x:e].any(1))[0]
                items.append((x, y0 + ys[0], e, y0 + ys[-1] + 1)); x = e
            x += 1
        out.append(items)
    return out


def body(w, h, d, inset, length):
    """The arm with its arrow pointing `d`, `length` long and centred: flat end that side, point the other.
    DEPTH is the point's height and TIP its blunt half-width, as shares of the arm's width; ROUND the corners' radius."""
    v = d in ('up', 'down'); W, H = (w, h) if v else (h, w)          # drawn as 'up'
    s = length / H; mx, my = W * (1 - s) / 2, H * (1 - s) / 2; wide = W * s
    x0, x1, y0, y1, c = mx, W - mx, my, H - my, W / 2
    p = [(x0, y0), (x1, y0), (x1, y1 - DEPTH * wide), (c + TIP * wide, y1), (c - TIP * wide, y1), (x0, y1 - DEPTH * wide)]
    p = np.array([q for i, q in enumerate(p) if q != p[i - 1]])
    e = np.roll(p, -1, 0) - p; e /= np.linalg.norm(e, axis=1)[:, None]
    n = np.stack([e[:, 1], -e[:, 0]], 1); off = (n * p).sum(1)       # each side's outward normal and place
    y, x = (np.mgrid[:H * SS, :W * SS] + 0.5) / SS; at = np.stack([x, y], 2)
    straight = (at @ n.T - off).max(2)                               # to the outline, square corners; < 0 inside
    if inset < ROUND:                                                # corners: the distance to the outline moved in by ROUND
        q = np.array([np.linalg.solve(n[[i - 1, i]], off[[i - 1, i]] - ROUND) for i in range(len(p))]); q2 = np.roll(q, -1, 0)
        far = np.min([np.linalg.norm(at - (a + np.clip(((at - a) @ (b - a)) / ((b - a) @ (b - a)), 0, 1)[..., None] * (b - a)), axis=2)
                      for a, b in zip(q, q2)], 0)
        shape = (straight <= -ROUND) | (far <= ROUND - inset)
    else:
        shape = straight <= -inset
    im = Image.fromarray(shape.astype(np.uint8) * 255).resize((W, H), Image.BOX)
    im = {'up': im, 'down': im.transpose(Image.ROTATE_180), 'left': im.transpose(Image.ROTATE_90), 'right': im.transpose(Image.ROTATE_270)}[d]
    return np.asarray(im, np.float32) / 255


def mark_cover(w, h, d, length):
    """The arrow: a small full triangle near the flat end, its corners just rounded."""
    v = d in ('up', 'down'); W, H = (w, h) if v else (h, w); s = length / H; wide = W * s; r = 2.0
    tw, th = MARK_W * wide, MARK_H * wide; top = H * (1 - s) / 2 + MARK_AT * length; c = W / 2
    p = np.array([(c, top), (c + tw / 2, top + th), (c - tw / 2, top + th)])
    e = np.roll(p, -1, 0) - p; e /= np.linalg.norm(e, axis=1)[:, None]
    n = np.stack([e[:, 1], -e[:, 0]], 1); off = (n * p).sum(1) - r   # the sides, moved in by the corners' radius
    q = [np.linalg.solve(n[[i - 1, i]], off[[i - 1, i]]) for i in range(3)]
    y, x = (np.mgrid[:H * SS, :W * SS] + 0.5) / SS; at = np.stack([x, y], 2)
    far = np.min([np.linalg.norm(at - (a + np.clip(((at - a) @ (b - a)) / ((b - a) @ (b - a)), 0, 1)[..., None] * (b - a)), axis=2)
                  for a, b in zip(q, q[1:] + q[:1])], 0)
    full = ((at @ n.T - off).max(2) <= 0) | (far <= r)
    im = Image.fromarray(full.astype(np.uint8) * 255).resize((W, H), Image.BOX)
    im = {'up': im, 'down': im.transpose(Image.ROTATE_180), 'left': im.transpose(Image.ROTATE_90), 'right': im.transpose(Image.ROTATE_270)}[d]
    return np.asarray(im, np.float32) / 255


def arm(cell, d, rng, length):
    h, w = cell.shape[:2]; rgb = cell[..., :3]; al = cell[..., 3]
    lum = rgb @ np.array([.299, .587, .114]); rim_col = np.median(rgb[(lum > 160) & (lum < 215) & (al > 250)], 0)
    # the arrow: the bright part away from the outline
    a8 = Image.fromarray((al > 250).astype(np.uint8) * 255); deep = np.asarray(a8.filter(ImageFilter.MinFilter(19))) > 0
    pad = np.zeros((h + 20, w + 20), np.uint8); pad[10:-10, 10:-10] = np.asarray(a8)
    deep = np.asarray(Image.fromarray(pad).filter(ImageFilter.MinFilter(19)))[10:-10, 10:-10] > 0
    fill = deep & (lum < 90)
    # the arrow and its soft edge, as cover over the fill
    bg = np.median(lum[fill]); g = np.clip((lum - bg - 25) / (232 - bg - 25), 0, 1) * deep
    clean = fill & (np.asarray(Image.fromarray((g > 0).astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(7))) == 0)
    # the fill everywhere: each row's own shade, with the grain taken from the clean part
    ys = np.arange(h); have = clean.sum(1) > 8
    base = np.stack([np.interp(ys, ys[have], [np.median(rgb[y][clean[y]][:, c]) for y in ys[have]]) for c in range(3)], 1)
    k = np.ones(9) / 9; base = np.stack([np.convolve(np.pad(base[:, c], 4, 'edge'), k, 'valid') for c in range(3)], 1)
    field = np.repeat(base[:, None], w, 1); res = (rgb - field)[clean]
    grain = res.mean(1); noise = grain[rng.integers(0, len(grain), (h, w))]
    noise = (noise + np.roll(noise, 1, 0) + np.roll(noise, 1, 1) + np.roll(noise, 1, (0, 1))) / 2   # as soft as the sheet's grain
    noise = np.repeat(noise[..., None], 3, 2)
    field = np.where(clean[..., None], rgb, field + noise)
    outer, inner = body(w, h, d, 0, length)[..., None], body(w, h, d, 7.2, length)[..., None]
    col = rim_col * (1 - inner) + field * inner
    mark = np.median(rgb[g > 0.98], 0); g = mark_cover(w, h, d, length); col = col * (1 - g[..., None]) + mark * g[..., None]
    return np.concatenate([col, outer * 255], 2)


im = np.asarray(Image.open(sys.argv[1]).convert('RGBA')).astype(np.float32); out = im.copy()
b = boxes(im[..., 3] > 0); print(sys.argv[1], [len(r) for r in b])
rng = np.random.default_rng(7)
round_ = b[0][3][3] - b[0][3][1]                                 # the round buttons' height: the arms get it too
for name, (x0, y0, x1, y1) in {'up': b[0][1], 'down': b[0][2], 'left': b[1][1], 'right': b[1][2]}.items():
    out[y0:y1, x0:x1] = arm(im[y0:y1, x0:x1], name, rng, round_)
Image.fromarray(np.clip(out + 0.5, 0, 255).astype(np.uint8), 'RGBA').save(sys.argv[2])
