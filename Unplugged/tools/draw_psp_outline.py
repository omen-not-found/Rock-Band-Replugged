"""The line drawing of the console in the tutorials, drawn again as shapes: upscaled piece by piece its edges did
not meet. The game cuts it in three (the last one, the bulge on the right, is drawn four pixels wide).

    draw_psp_outline.py OUT_DIR
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

X, SS = 8, 4                    # HD pixels per texture pixel, and drawn this much finer
F = X * SS
W, H = 292, 128
WHITE, LINE = (238, 238, 238, 255), 1.6
PIECES = (('00000000190bad1af407deef', 0, 256, 256), ('00000000bea43c6f86d77b2d', 256, 32, 32),
          ('00000000f74de28b8569c70e', 288, 4, 32))

LEFT = [(29, 3), (25, 6), (21, 10), (18.3, 14.5), (14.8, 20), (11.7, 26), (9.1, 31), (6.9, 37), (5.1, 43), (3.6, 50),
        (2.8, 57), (2.5, 63), (2.7, 70), (3.5, 78), (4.8, 84), (6.7, 90), (9.4, 97), (12.4, 103.5), (16, 110.5),
        (19, 115), (22.8, 120), (27, 123.8)]
RIGHT = [(264.8, 3), (270, 8.5), (273.7, 13.5), (278.4, 20.5), (282, 27), (285, 34), (287.2, 41), (288.9, 48),
         (290.1, 56), (290.5, 63), (290.1, 71), (288.9, 79), (287, 87), (284.8, 94), (281.8, 101), (278.4, 107.5),
         (274.6, 113.6)]


def side(points):
    y, x = np.array([p[1] for p in points]), np.array([p[0] for p in points])
    fit = np.polynomial.Polynomial.fit(y, x, 6)
    t = np.linspace(y[0], y[-1], 240)
    return list(zip(fit(t), t))


def smooth(p, n=12):
    """A curve through the points (Catmull-Rom)."""
    q = [p[0], *p, p[-1]]
    out = []
    for a, b, c, d in zip(q, q[1:], q[2:], q[3:]):
        a, b, c, d = map(np.array, (a, b, c, d))
        for t in np.linspace(0, 1, n, endpoint=False):
            out.append(tuple(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t
                                    + (3 * b - a - 3 * c + d) * t ** 3)))
    return out + [p[-1]]


def main():
    img = Image.new('RGBA', (W * F, H * F), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    s = lambda pts: [(x * F, y * F) for x, y in pts]

    def line(pts, closed=False, w=LINE):
        pts = list(pts) + ([pts[0]] if closed else [])
        d.line(s(pts), fill=WHITE, width=round(w * F), joint='curve')
        for x, y in pts:
            dot(x, y, w / 2)

    def dot(x, y, r):
        d.ellipse(s([(x - r, y - r), (x + r, y + r)]), fill=WHITE)

    def ring(x, y, r, w=LINE, fill=(0, 0, 0, 255)):
        dot(x, y, r + w / 2)
        r -= w / 2
        d.ellipse(s([(x - r, y - r), (x + r, y + r)]), fill=fill)

    left, right = side(LEFT), side(RIGHT)
    corner = smooth([(274.6, 113.6), (273, 114.2), (270, 114.2), (251, 114.2), (247.5, 115.6), (241, 122.4), (237.5, 123.8)])
    body = right + corner + left[::-1]
    d.polygon(s(body), fill=(0, 0, 0, 255))
    line(body, True)
    # shoulders, and the corner at the bottom left with its window
    line([(18.6, 13.7), *smooth([(40, 13.7), (43, 12.8), (51, 4.5), (53.5, 3)])])
    line([*smooth([(239.6, 3), (242, 5.2), (248, 12.2), (251, 13.6)]), (273.6, 13.6)])
    line([(18.6, 113.7), *smooth([(41, 113.7), (44, 114.8), (51, 121.8), (55, 123.8)])])
    line([(23.2, 114), (28.6, 119.7), (49, 119.7)])
    d.polygon(s([(25.9, 114.6), (42, 114.6), (43.6, 115.2), (47.2, 118.8), (29.4, 118.8)]), fill=(0, 0, 0, 0))
    # screen
    line([(64.9, 12.9), (228.1, 12.9), (228.1, 106.1), (64.9, 106.1)], True)
    # directional buttons
    cx, cy = 35.2, 55.6
    ring(cx, cy, 21.9)
    arm = [(-7.5, -20.4), (-7.5, -11.2), (-5.6, -8.3), (-3.4, -5.7), (-1.4, -4.7), (1.4, -4.7), (3.4, -5.7), (5.6, -8.3),
           (7.5, -11.2), (7.5, -20.4)]
    tip = [(0, -16.8), (-3.8, -13.2), (3.8, -13.2)]
    for turn in (lambda x, y: (x, y), lambda x, y: (-y, x), lambda x, y: (-x, -y), lambda x, y: (y, -x)):
        at = lambda pts: [(cx + turn(*p)[0], cy + turn(*p)[1]) for p in pts]
        line(at(arm[:1] + smooth(arm[1:-1]) + arm[-1:]))
        line(at(tip), True, 1.3)
    ring(36.2, 93.3, 9.1)
    for x, y in ((10.7, 85.2), (15.6, 98.6), (282.4, 85.2), (277.5, 98.6)):
        dot(x, y, 1.25)
    # face buttons
    bx, by = 259.5, 55.8
    ring(bx, by, 18.5)
    for x, y in ((0, -16.6), (-16.9, 0), (16.9, 0), (0, 16.6)):
        ring(bx + x, by + y, 8.2)
    line([(bx, by - 19), (bx - 3, by - 14.9), (bx + 3, by - 14.9)], True, 1.3)
    line([(bx - 19.3, by - 2.4), (bx - 14.5, by - 2.4), (bx - 14.5, by + 2.4), (bx - 19.3, by + 2.4)], True, 1.3)
    ring(bx + 16.9, by, 2.7, 1.3)
    for k in (-1, 1):
        line([(bx - 2.5, by + 16.6 - 2.5 * k), (bx + 2.5, by + 16.6 + 2.5 * k)], w=1.3)
    # the row under the screen
    for l, r in ((56.9, 74.2), (199.9, 216.4), (218.7, 235.3)):
        line([(l, 111.6), *smooth([(l + 0.5, 113.6), (l + 2.6, 117.2), (l + 5.4, 119.4), (r - 5.4, 119.4),
                                   (r - 2.6, 117.2), (r - 0.5, 113.6)]), (r, 111.6)], True, 1.5)
    for x in (86.4, 105.4, 177.4, 190.4):
        d.rounded_rectangle(s([(x - 5.6, 111.8), (x + 5.6, 120.2)]), 4.1 * F, fill=(0, 0, 0, 255), outline=WHITE,
                            width=round(1.5 * F))
    out = Path(sys.argv[1])
    # colour of the see-through part: the line's, so that the edge stays white
    a = np.asarray(img).copy()
    for key, x, shown, w in PIECES:
        piece = Image.fromarray(a[:, x * F:(x + shown) * F]).convert('RGBa').resize((w * X, H * X), Image.LANCZOS)
        p = np.asarray(piece.convert('RGBA')).copy()
        p[p[..., 3] == 0, :3] = 238
        Image.fromarray(p).save(out / f'{key}.png')


if __name__ == '__main__':
    main()
