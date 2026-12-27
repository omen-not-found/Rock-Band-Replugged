"""Writes an original test clip, a synth chord loop with a kick and hi-hat at
120 BPM, as 44.1 kHz 16-bit mono WAV, for testing audio replacement.

    make_test_song.py out.wav [seconds]
"""
import sys
import wave

import numpy as np

RATE = 44100
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 60.0
n = int(RATE * seconds)
t = np.arange(n) / RATE
beat = 0.5  # 120 BPM

# Chords, one bar (four beats) each: A minor, F, C, G.
chords = [[220.0, 261.63, 329.63], [174.61, 220.0, 261.63], [130.81, 164.81, 196.0], [196.0, 246.94, 293.66]]
music = np.zeros(n)
bar = 4 * beat
for i, start in enumerate(np.arange(0, seconds, bar)):
    a, b = int(start * RATE), min(n, int((start + bar) * RATE))
    tt = t[a:b] - start
    env = np.minimum(1, tt * 20) * np.exp(-tt * 0.6)
    for f in chords[i % 4]:
        music[a:b] += 0.12 * env * (np.sign(np.sin(2 * np.pi * f * tt)) * 0.3 + np.sin(2 * np.pi * f * tt))
# Kick on every beat, hi-hat on the off-beats.
rng = np.random.default_rng(7)
for start in np.arange(0, seconds, beat):
    a = int(start * RATE); m = min(n - a, int(0.25 * RATE))
    tt = np.arange(m) / RATE
    music[a:a + m] += 0.5 * np.sin(2 * np.pi * (50 + 80 * np.exp(-tt * 30)) * tt) * np.exp(-tt * 12)
    h = int((start + beat / 2) * RATE); m = min(n - h, int(0.05 * RATE))
    if m > 0:
        music[h:h + m] += 0.08 * rng.standard_normal(m) * np.exp(-np.arange(m) / RATE * 80)
pcm = np.clip(music / max(1e-9, np.abs(music).max()) * 0.8, -1, 1)
with wave.open(sys.argv[1], 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes((pcm * 32767).astype('<i2').tobytes())
print('wrote', sys.argv[1], f'{seconds:.0f} s')
