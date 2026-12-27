"""The small (32x32) instrument icons, drawn from the clean 64x64 traces made
by redraw_instrument_icons.py instead of being traced from 32 pixels:

  - the round icons turned 90 degrees: the clean round icon, turned the way
    the original is (found by trying all eight turns and flips);
  - the bare instruments: the clean silhouette, placed and scaled to fit the
    original; whatever the ring cut off in the round icon (a cable end, say)
    is traced from the small original.

    redraw_small_instruments.py CLEAN_DIR DUMP_DIRS(;-separated) OUT_DIR [size=256]
"""
import sys, os
import numpy as np, cv2
from PIL import Image

clean, dumps, out = sys.argv[1], sys.argv[2].split(';'), sys.argv[3]
N = int(sys.argv[4]) if len(sys.argv) > 4 else 256
os.makedirs(out, exist_ok=True)
ROUND = ['00000000545ec3198d9003cd', '000000005ce36bebb40ebacb', '000000005e8e53caf1fc2449', '00000000e557f34b4887871d']
TURNED = ['000000003211edf85c358a6e', '000000004550c6ca580f5571', '0000000052921ca60032d231', '000000002f4848b6263a0e17']
BARE = ['00000000269678344b2610de', '00000000548f4f7ecc1fd76a', '00000000d112f41203cf682c', '00000000e4293184dae1c819']

def load(path): return np.asarray(Image.open(path).convert('RGBA'), np.float32) / 255
def original(k):
    for d in dumps:
        p = os.path.join(d, k + '.png')
        if os.path.exists(p): return load(p)
    raise FileNotFoundError(k)
def turns(im):
    for flip in (False, True):
        b = im[:, ::-1] if flip else im
        for r in range(4): yield (flip, r), np.ascontiguousarray(np.rot90(b, r))
def pm(im): return np.dstack([im[..., :3] * im[..., 3:], im[..., 3:]])
def save(im, path):
    Image.fromarray((np.clip(im, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA').save(path)

# --- turned round icons
for k in TURNED:
    o = pm(original(k)); h = o.shape[0]
    best = None
    for src in ROUND:
        im = load(os.path.join(clean, src + '.png'))
        for t, imt in turns(im):
            small = cv2.resize(pm(imt), (h, h), interpolation=cv2.INTER_AREA)
            e = np.abs(small - o).mean()
            if best is None or e < best[0]: best = (e, src, t, imt)
    e, src, t, imt = best
    print(f'{k}: {src} flip={t[0]} turns={t[1]} err={e:.3f}')
    save(cv2.resize(imt, (N, N), interpolation=cv2.INTER_AREA), os.path.join(out, k + '.png'))

# --- bare instruments
S = 4 * N            # work size
for k in BARE:
    o = original(k); h = o.shape[0]
    target = cv2.resize(o[..., 3] * o[..., :3].mean(-1), (S // 4, S // 4), interpolation=cv2.INTER_CUBIC)
    best = None
    for src in ROUND:
        sil = load(os.path.join(clean, 'sil_' + src + '.png'))[..., 3]
        for t, st in turns(sil[..., None]):
            st = st[..., 0]
            for scale in np.arange(0.7, 2.6, 0.04):
                n = int(round(S // 4 * scale))
                tpl = cv2.resize(st, (n, n), interpolation=cv2.INTER_AREA)
                pad = n
                big = cv2.copyMakeBorder(target, pad, pad, pad, pad, cv2.BORDER_CONSTANT, value=0)
                if tpl.shape[0] > big.shape[0]: continue
                res = cv2.matchTemplate(big, tpl, cv2.TM_CCORR_NORMED)
                _, v, _, loc = cv2.minMaxLoc(res)
                if best is None or v > best[0]: best = (v, src, t, scale, loc[0] - pad, loc[1] - pad)
    v, src, t, scale, dx, dy = best
    print(f'{k}: {src} flip={t[0]} turns={t[1]} scale={scale:.2f} at {dx},{dy} match={v:.3f}')
    # place the clean silhouette at full size
    f = S / (S // 4)
    sil = load(os.path.join(clean, 'sil_' + src + '.png'))[..., 3]
    st = [x for tt, x in turns(sil[..., None]) if tt == t][0][..., 0]
    n = int(round(S * scale))
    st = cv2.resize(st, (n, n), interpolation=cv2.INTER_CUBIC)
    placed = np.zeros((S, S), np.float32)
    x0, y0 = int(dx * f), int(dy * f)
    xs, ys = max(0, x0), max(0, y0); xe, ye = min(S, x0 + n), min(S, y0 + n)
    placed[ys:ye, xs:xe] = st[ys - y0:ye - y0, xs - x0:xe - x0]
    # where the ring cut the round icon off: the small original's own trace
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    c = (x0 + n / 2, y0 + n / 2)
    cut = np.hypot(xx - c[0], yy - c[1]) > n * 25.9 / 64 - 2 * f
    up = cv2.resize(o[..., 3] * o[..., :3].mean(-1), (S, S), interpolation=cv2.INTER_CUBIC)
    up = cv2.GaussianBlur(up, (0, 0), S / h * 0.3) > 0.5
    own = cv2.GaussianBlur((up & cut).astype(np.float32), (0, 0), S / h * 0.35) > 0.5
    if src == '00000000545ec3198d9003cd': own[:] = False  # the ring cut nothing off the drum
    a = np.maximum(placed > 0.5, own).astype(np.float32)
    a = cv2.GaussianBlur(a, (0, 0), S / h * 0.15) > 0.5
    a = cv2.resize(a.astype(np.float32), (N, N), interpolation=cv2.INTER_AREA)
    save(np.dstack([np.full((N, N, 3), 0.97), a]), os.path.join(out, k + '.png'))
