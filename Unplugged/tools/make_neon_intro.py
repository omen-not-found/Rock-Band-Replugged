"""The title's neon intro for the texture pack. ROCK BAND stays lit; the old
red UNPLUGGED word on the banner breaks like glass and goes dark; then the
Replugged logo's yellow strokes flicker on like neon tubes and settle with a
glow. Writes the frames for both halves of the title logo, the sound, and the
textures.ini lines.

    make_neon_intro.py OLD_LEFT OLD_RIGHT NEW_1280x512 OUT_DIR
"""
import sys, os, wave
import numpy as np, cv2
from PIL import Image

old_l, old_r, new_path, out = sys.argv[1:5]
os.makedirs(out, exist_ok=True)
for f in os.listdir(out):
    if f.endswith('.png'): os.remove(os.path.join(out, f))
L, R = '00000000d9128fb88f6fc976', '00000000a9a6e771d8c1e28c'

def load(p): return np.asarray(Image.open(p).convert('RGBA'), np.float32) / 255
old = np.concatenate([load(old_l), load(old_r)], axis=1)
new = load(new_path)

def soft(m, r=1.2): return np.clip(cv2.GaussianBlur(cv2.dilate(m, np.ones((3, 3), np.uint8)), (0, 0), r), 0, 1)[..., None]

c = old[..., :3]
red = ((c[..., 0] > 0.45) & (c[..., 1] < 0.35) & (c[..., 2] < 0.35) & (old[..., 3] > 0.2)).astype(np.float32)
red[:250] = 0  # the word on the banner only
c = new[..., :3]
yel = ((c[..., 0] > 0.45) & (c[..., 1] > 0.33) & (c[..., 2] < 0.4) & (c[..., 0] - c[..., 2] > 0.25) & (new[..., 3] > 0.2)).astype(np.float32)
# the tubes' whole extent, their soft edges too: any yellowish pixel near one
yellowish = ((c[..., 0] + c[..., 1]) * 0.5 - c[..., 2] > 0.08) & (c[..., 0] > 0.12) & (new[..., 3] > 0.05)
near = cv2.dilate(yel, np.ones((7, 7), np.uint8)) > 0
tube = (yellowish & near).astype(np.float32)

def tubes(im, mask, colour):
    m = np.maximum(soft(mask, 1.0), mask[..., None])
    o = im.copy()
    o[..., :3] = o[..., :3] * (1 - m) + np.array(colour) * m
    return o

def erase(im, mask):
    # filled in from round it: the banner's own black, or nothing off it
    m8 = (cv2.dilate(mask, np.ones((3, 3), np.uint8)) > 0).astype(np.uint8) * 255
    pm = np.dstack([im[..., :3] * im[..., 3:], im[..., 3:]])
    p8 = (pm * 255 + 0.5).astype(np.uint8)
    rgb = cv2.inpaint(np.ascontiguousarray(p8[..., :3]), m8, 5, cv2.INPAINT_TELEA)
    a = cv2.inpaint(np.ascontiguousarray(p8[..., 3]), m8, 5, cv2.INPAINT_TELEA)
    o = np.dstack([rgb, a]).astype(np.float32) / 255
    A = np.clip(o[..., 3:], 1e-4, 1)
    return np.dstack([np.clip(o[..., :3] / A, 0, 1), o[..., 3:]])
# The new logo keeps a faint trace of the old word in its banner: cleaned out
# of every frame, so the banner is plain black wherever no tube is.
c = new[..., :3]
ghost = (cv2.dilate(red, np.ones((9, 9), np.uint8)) > 0) & (tube == 0) & (c.max(-1) < 0.45) & (c[..., 0] - c[..., 2] > 0.02)
dark = erase(new, np.maximum(tube, ghost.astype(np.float32)))
# lit: the tubes laid back on the clean banner
tm = np.maximum(soft(tube, 0.8), tube[..., None])
new = dark * (1 - tm) + new * tm          # REPLUGGED's tubes, unlit
word = soft(red, 0.9)
u_on = dark.copy()
u_on[..., :3] = dark[..., :3] * (1 - word) + old[..., :3] * word
u_on[..., 3:] = np.maximum(dark[..., 3:], old[..., 3:] * word)

def glow(im, mask, strength, colour=(1.0, 0.82, 0.16)):
    o = im.copy()
    core = soft(mask, 0.8) * 0.22 * strength
    o[..., :3] = o[..., :3] * (1 - core) + np.array([1.0, 0.97, 0.7]) * core
    halo = np.zeros(mask.shape, np.float32)
    for sigma, w in ((4, 0.8), (12, 0.65), (30, 0.4)):
        halo += cv2.GaussianBlur(mask, (0, 0), sigma) * w
    h = np.clip(halo * 1.4 * strength, 0, 0.9)[..., None]
    a = o[..., 3:]
    lit = 1 - (1 - o[..., :3]) * (1 - np.array(colour) * h * 0.8)
    rgb = lit * a + np.array(colour) * h * (1 - a)
    A = a + h * (1 - a)
    return np.dstack([rgb / np.clip(A, 1e-4, 1), A])

# The break: the word flares, then red sparks burst off the sign and fall.
def over(base, layer):
    a = layer[..., 3:]
    A = a + base[..., 3:] * (1 - a)
    rgb = (layer[..., :3] * a + base[..., :3] * base[..., 3:] * (1 - a)) / np.clip(A, 1e-4, 1)
    return np.dstack([rgb, A])

flare = glow(u_on, red, 1.0, colour=(1.0, 0.2, 0.1))
flare[..., :3] = flare[..., :3] * (1 - word) + np.array([1.0, 0.75, 0.7]) * word

prng = np.random.default_rng(5)
ys, xs = np.nonzero(red)
pick = prng.choice(len(xs), 260, replace=False)
P = np.stack([xs[pick], ys[pick]], 1).astype(np.float32)
V = np.stack([prng.normal(0, 140, 260), prng.uniform(-260, 40, 260)], 1).astype(np.float32)
life = prng.uniform(0.25, 0.55, 260)
size = prng.uniform(1.0, 2.6, 260)
G = 1400.0
SPARK_MS = 45
spark_frames = []
for i in range(11):
    t = (i + 0.5) * SPARK_MS / 1000
    tp = max(0.0, t - 0.03)
    lay = np.zeros(new.shape[:2] + (3,), np.float32)
    for j in range(260):
        k = t / life[j]
        if k >= 1: continue
        p1 = P[j] + V[j] * t + np.array([0, 0.5 * G * t * t])
        p0 = P[j] + V[j] * tp + np.array([0, 0.5 * G * tp * tp])
        heat = 1 - k
        col = np.array([1.0, 0.25 + 0.6 * heat ** 2, 0.15 + 0.5 * heat ** 3]) * heat
        cv2.line(lay, tuple(int(v) for v in p0), tuple(int(v) for v in p1), col.tolist(), int(round(size[j])), cv2.LINE_AA)
    halo = cv2.GaussianBlur(lay, (0, 0), 6) * 1.6 + cv2.GaussianBlur(lay, (0, 0), 2) * 0.8
    light = np.clip(lay + halo * np.array([1.0, 0.25, 0.15]), 0, 1)
    a = np.clip(light.max(-1, keepdims=True) * 1.3, 0, 1)
    base = dark
    if i == 0:  # the word still dying under the first burst
        base = dark.copy(); fw = word * 0.45
        base[..., :3] = dark[..., :3] * (1 - fw) + np.array([0.6, 0.05, 0.03]) * fw
    spark_frames.append(over(base, np.dstack([light / np.clip(a, 1e-4, 1), a])))

imgs = {'u_on': u_on, 'u_break': flare,
        **{f's{i}': im for i, im in enumerate(spark_frames)}, 'dark': dark, 'r_on': new, 'r_flash': glow(new, yel, 1.0),
        'r_glow': glow(new, yel, 0.95), 'r_rest': glow(new, yel, 0.85)}
for name, im in imgs.items():
    im8 = Image.fromarray((np.clip(im, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')
    im8.crop((0, 0, 1024, 512)).save(f'{out}/l_{name}.png')
    im8.crop((1024, 0, 1280, 512)).save(f'{out}/r_{name}.png')

lead = 1600   # UNPLUGGED shown, then it breaks
timeline = [('u_on', lead), ('u_break', 40), *[(f's{i}', SPARK_MS) for i in range(11)], ('dark', 315),
            ('r_on', 30), ('dark', 60), ('r_on', 20), ('dark', 110), ('r_on', 40), ('dark', 35),
            ('r_on', 25), ('dark', 150), ('r_on', 55), ('dark', 30), ('r_on', 20), ('dark', 45),
            ('r_on', 35), ('dark', 70), ('r_flash', 80), ('dark', 35), ('r_flash', 140),
            ('r_glow', 450), ('r_rest', 1)]

SR = 44100
total = sum(ms for _, ms in timeline[1:]) + 900
n = int(SR * total / 1000)
s = np.zeros(n, np.float32)
rng = np.random.default_rng(11)
def at(ms): return int(SR * ms / 1000)
def put(k, x):
    if k >= n: return
    m = min(len(x), n - k); s[k:k + m] += x[:m]

def glass(ms):
    k = at(ms)
    # the hit: a bright crack
    L = at(25); t = np.arange(L) / SR
    put(k, np.diff(rng.standard_normal(L), prepend=0) * np.exp(-t * 180) * 0.9)
    # the body: mid noise, fast decay
    L = at(180); t = np.arange(L) / SR
    body = cv2.GaussianBlur(rng.standard_normal((1, L)).astype(np.float32), (0, 0), sigmaX=2)[0]
    put(k, body * np.exp(-t * 28) * 1.4)
    # the shards: short high rings, thinning out
    for _ in range(70):
        dt = rng.exponential(0.16)
        if dt > 0.9: continue
        L = at(rng.uniform(25, 90)); t = np.arange(L) / SR
        f = rng.uniform(2600, 9500)
        ring = sum(np.sin(2 * np.pi * f * r * t + rng.uniform(0, 6)) for r in (1.0, 1.47, 2.09)) / 3
        put(k + at(dt * 1000), ring * np.exp(-t * rng.uniform(40, 120)) * rng.uniform(0.12, 0.45) * np.exp(-dt * 2.2))
def tick(ms, amp=0.12):
    k = at(ms); L = at(3); t = np.arange(L) / SR
    put(k, np.diff(rng.standard_normal(L), prepend=0) * np.exp(-t * 1500) * amp)
def hum(ms0, ms1, amp, fade=0.003):
    k0, k1 = at(ms0), min(n, at(ms1))
    if k1 <= k0: return
    t = np.arange(k1 - k0) / SR
    x = np.tanh(2.0 * (2 * ((t * 120) % 1) - 1)) * 0.6 + np.sin(2 * np.pi * 240 * t) * 0.2
    env = np.minimum(1, t / 0.003) * np.clip((t[-1] - t) / fade, 0, 1)
    s[k0:k1] += (x * env * amp).astype(np.float32)

glass(0)
tcur = 0
for name, ms in timeline[1:]:
    if name != 'dark' and tcur > 0: tick(tcur)
    if name in ('r_on', 'r_flash', 'r_glow'): hum(tcur, tcur + ms, 0.05)
    if name == 'r_rest': hum(tcur, tcur + 700, 0.04, fade=0.6)
    tcur += ms
s /= max(1e-6, np.abs(s).max()) / 0.85
pcm = (np.clip(np.stack([s, s], 1), -1, 1) * 32767).astype('<i2')
with wave.open(f'{out}/neon.wav', 'wb') as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())

ini = ['[animations]',
       '; the title logo: UNPLUGGED breaks and goes dark, REPLUGGED flickers on like a neon sign',
       L + ' = ' + ', '.join(f'intro/l_{nm}.png {ms}' for nm, ms in timeline),
       R + ' = ' + ', '.join(f'intro/r_{nm}.png {ms}' for nm, ms in timeline),
       '', '[sounds]', f'{L} = intro/neon.wav {lead}', '']
open(f'{out}/textures_ini_lines.txt', 'w').write('\n'.join(ini))
print(f'{len(timeline)} steps, sound {total} ms')
