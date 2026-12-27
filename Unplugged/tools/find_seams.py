"""Finds thin dark lines in a capture: a column (or row) of pixels darker
than the pixels two away on both sides, running straight for a while.

    find_seams.py CAPTURE.png [MIN_RUN]
"""
import sys
import numpy as np
from PIL import Image

a = np.asarray(Image.open(sys.argv[1]).convert('L'), np.float32)
run = int(sys.argv[2]) if len(sys.argv) > 2 else 24
found = []
for axis in (1, 0):  # 1: vertical lines (compare left/right), 0: horizontal
    b = a if axis == 1 else a.T
    side = np.minimum(np.roll(b, 2, 1), np.roll(b, -2, 1))
    dark = (b < side - 18) & (side > 30)
    dark[:, :3] = dark[:, -3:] = False
    for x in range(b.shape[1]):
        col = dark[:, x]
        # longest straight run down this column
        best = cur = start = bs = 0
        for y, d in enumerate(col):
            if d:
                if cur == 0: start = y
                cur += 1
                if cur > best: best, bs = cur, start
            else:
                cur = 0
        if best >= run:
            found.append(('vertical' if axis == 1 else 'horizontal', x, bs, best))
for f in sorted(found, key=lambda t: -t[3])[:30]:
    print(f'{f[0]} line at {f[1]}, from {f[2]}, {f[3]} px long')
print(len(found), 'lines')
