"""Writes an original demo song as five stems (drums, bass, guitar, lead, fill), 44.1 kHz
16-bit mono WAVs, for testing the custom-song pipeline end to end. 128 BPM, A minor,
intro / verse / chorus / verse / chorus / outro, about 95 s.

    make_demo_stems.py <out_dir>
"""
import os
import sys
import wave

import numpy as np

RATE = 44100
BPM = 128.0
BEAT = 60.0 / BPM
BAR = 4 * BEAT
rng = np.random.default_rng(11)

# Sections in bars.
SECTIONS = [('intro', 4), ('verse', 8), ('chorus', 8), ('verse', 8), ('chorus', 8), ('bridge', 4), ('chorus', 8), ('outro', 2)]
TOTAL_BARS = sum(n for _, n in SECTIONS)
N = int((TOTAL_BARS * BAR + 3.0) * RATE)

# Chord roots (MIDI notes) per bar for each section: Am F C G / Am G F E.
VERSE = [45, 41, 48, 43]
CHORUS = [41, 43, 45, 45, 41, 43, 40, 40]


def hz(m):
    return 440.0 * 2 ** ((m - 69) / 12.0)


def add(buf, at, sig):
    a = int(at * RATE)
    if a >= len(buf):
        return
    m = min(len(sig), len(buf) - a)
    buf[a:a + m] += sig[:m]


def env(n, attack=0.005, decay=3.0):
    t = np.arange(n) / RATE
    return np.minimum(1, t / attack) * np.exp(-t * decay)


def kick():
    t = np.arange(int(0.3 * RATE)) / RATE
    return 0.9 * np.sin(2 * np.pi * (45 + 110 * np.exp(-t * 35)) * t) * np.exp(-t * 9)


def snare():
    n = int(0.22 * RATE); t = np.arange(n) / RATE
    noise = rng.standard_normal(n)
    noise = np.convolve(noise, [1, -0.6], 'same')
    return 0.45 * noise * np.exp(-t * 18) + 0.3 * np.sin(2 * np.pi * 190 * t) * np.exp(-t * 25)


def hat(open_=False):
    n = int((0.25 if open_ else 0.05) * RATE); t = np.arange(n) / RATE
    noise = np.diff(rng.standard_normal(n + 1))
    return 0.12 * noise * np.exp(-t * (8 if open_ else 70))


def crash():
    n = int(1.6 * RATE); t = np.arange(n) / RATE
    noise = np.diff(np.diff(rng.standard_normal(n + 2)))
    return 0.12 * noise * np.exp(-t * 2.2)


def pluck(f, dur, bright=1.0, vol=0.4):
    n = int(dur * RATE); t = np.arange(n) / RATE
    s = np.zeros(n)
    for h in range(1, 8):
        s += np.sin(2 * np.pi * f * h * t) / h ** (1.6 / bright)
    return vol * s * env(n, 0.004, 2.5)


def power(f, dur, vol=0.22):
    n = int(dur * RATE); t = np.arange(n) / RATE
    s = np.zeros(n)
    for ff in (f, f * 1.5, f * 2):
        ph = 2 * np.pi * ff * t
        s += np.tanh(3.5 * (np.sin(ph) + 0.4 * np.sin(2 * ph)))
    return vol * s * np.minimum(1, t / 0.005) * np.exp(-t * 0.8) * np.minimum(1, (dur - t) / 0.02)


def lead(f, dur, vol=0.25):
    n = int(dur * RATE); t = np.arange(n) / RATE
    vib = 1 + 0.004 * np.sin(2 * np.pi * 5.5 * t) * np.minimum(1, t / 0.3)
    ph = 2 * np.pi * f * np.cumsum(vib) / RATE
    s = np.sin(ph) + 0.35 * np.sin(2 * ph) + 0.15 * np.sin(3 * ph)
    return vol * s * np.minimum(1, t / 0.02) * np.minimum(1, (dur - t) / 0.05)


def pad(fs, dur, vol=0.07):
    n = int(dur * RATE); t = np.arange(n) / RATE
    s = np.zeros(n)
    for f in fs:
        for d in (-0.15, 0.15):
            s += np.sin(2 * np.pi * (f + d) * t)
    return vol * s * np.minimum(1, t / 0.3) * np.minimum(1, (dur - t) / 0.3)


drums, bass, guitar, vocal, fill = (np.zeros(N) for _ in range(5))
start = 1.0  # a short silence before the music
bar_i = 0
for name, bars in SECTIONS:
    for b in range(bars):
        t0 = start + (bar_i + b) * BAR
        prog = CHORUS if name == 'chorus' else VERSE
        root = prog[b % len(prog)]
        minor = root in (45, 40 + 12)
        third = 3 if root in (45,) else 4
        # Drums.
        if name != 'intro' or b >= 2:
            if b == 0 and name in ('chorus', 'verse', 'bridge'):
                add(drums, t0, crash())
            for beat in range(4):
                bt = t0 + beat * BEAT
                if name == 'outro' and b == bars - 1 and beat > 0:
                    break
                if beat in (0, 2) or (name == 'chorus' and beat == 3 and b % 2):
                    add(drums, bt, kick())
                if name == 'chorus' and beat in (0, 2):
                    add(drums, bt + BEAT * 0.75, kick() * 0.7)
                if beat in (1, 3):
                    add(drums, bt, snare())
                for e in range(2):
                    add(drums, bt + e * BEAT / 2, hat(open_=(name == 'chorus' and e == 1)))
            if b == bars - 1 and name in ('verse', 'chorus', 'bridge'):
                for k in range(4):  # fill into the next section
                    add(drums, t0 + 3 * BEAT + k * BEAT / 4, snare() * (0.6 + 0.1 * k))
        # Bass: eighth notes on the root, octave jumps in the chorus.
        if name not in ('intro',) or b >= 2:
            for e in range(8):
                m = root - 12 + (12 if name == 'chorus' and e % 4 == 3 else 0)
                if name == 'outro' and (b == bars - 1 and e > 0):
                    break
                add(bass, t0 + e * BEAT / 2, pluck(hz(m), BEAT / 2 * 0.9, 0.7, 0.45))
        # Guitar: power chords; verse palm-muted eighths, chorus held chords with pushes.
        if name in ('verse',):
            for e in range(8):
                add(guitar, t0 + e * BEAT / 2, power(hz(root), BEAT / 2 * 0.6, 0.18) * env(int(BEAT / 2 * 0.6 * RATE), 0.003, 9))
        elif name in ('chorus', 'bridge'):
            add(guitar, t0, power(hz(root), BEAT * 2.4))
            add(guitar, t0 + BEAT * 2.5, power(hz(root), BEAT * 1.4))
        elif name == 'intro':
            for e in range(4):
                add(guitar, t0 + e * BEAT, pluck(hz(root + 12 + (0, 7, 12, 7)[e]), BEAT, 1.5, 0.3))
        elif name == 'outro' and b == 0:
            add(guitar, t0, power(hz(45), BAR * 2))
        # Lead melody ("vocals" part): a phrase per bar in verses and choruses.
        scale = [57, 60, 62, 64, 67, 69, 72]
        if name == 'verse' and b % 2 == 0:
            phrase = [(0, 1, 3), (1, 0.5, 2), (1.5, 0.5, 1), (2, 1.5, 0)]
        elif name == 'verse':
            phrase = [(0, 0.5, 1), (0.5, 0.5, 2), (1, 1, 3), (2.5, 1, 2)]
        elif name == 'chorus':
            phrase = [(0, 1.5, 5 if b % 2 == 0 else 4), (1.5, 0.5, 4), (2, 1, 3), (3, 1, 2 if b % 4 < 2 else 1)]
        elif name == 'bridge':
            phrase = [(0, 3.5, 6 - b % 3)]
        else:
            phrase = []
        for at, dur, deg in phrase:
            add(vocal, t0 + at * BEAT, lead(hz(scale[deg]), dur * BEAT * 0.95))
        # Fill: pads under everything, a synth arp in the chorus.
        add(fill, t0, pad([hz(root + 12), hz(root + 12 + third), hz(root + 19)], BAR))
        if name == 'chorus':
            for s16 in range(16):
                add(fill, t0 + s16 * BEAT / 4, pluck(hz(root + 24 + (0, 7, 12, 7)[s16 % 4]), BEAT / 4, 2.0, 0.05))
    bar_i += bars

os.makedirs(sys.argv[1], exist_ok=True)
peak = max(np.abs(x).max() for x in (drums + bass + guitar + vocal + fill,))
for name, sig in (('drums', drums), ('bass', bass), ('guitar', guitar), ('vocals', vocal), ('backing', fill)):
    pcm = np.clip(sig / peak * 0.85, -1, 1)
    with wave.open(os.path.join(sys.argv[1], name + '.wav'), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
        w.writeframes((pcm * 32767).astype('<i2').tobytes())
print(f'wrote 5 stems, {N / RATE:.1f} s, {TOTAL_BARS} bars at {BPM:g} BPM')
