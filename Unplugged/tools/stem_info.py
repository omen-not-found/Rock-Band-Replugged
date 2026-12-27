"""Describes raw 16-bit mono PCM streams (ATRAC_DUMP files) so the stems of a
song can be told apart: loudness, how much of it is bass, how bright it is,
how percussive, and how much of the time it is silent.

    stem_info.py file.raw [...]
"""
import sys

import numpy as np

RATE = 44100


def describe(path):
    pcm = np.fromfile(path, dtype='<i2').astype(np.float64) / 32768.0
    if len(pcm) < RATE:
        return f'{path}: too short'
    frame = 2048
    n = len(pcm) // frame
    frames = pcm[:n * frame].reshape(n, frame) * np.hanning(frame)
    spec = np.abs(np.fft.rfft(frames, axis=1)) ** 2
    freqs = np.fft.rfftfreq(frame, 1 / RATE)
    total = spec.sum(axis=1) + 1e-12
    rms = np.sqrt((pcm ** 2).mean())
    low = (spec[:, freqs < 200].sum(axis=1) / total).mean()
    centroid = ((spec * freqs).sum(axis=1) / total).mean()
    level = np.sqrt((frames ** 2).mean(axis=1))
    silent = (level < 0.003).mean()
    flux = np.maximum(np.diff(np.sqrt(spec), axis=0), 0).sum(axis=1)
    percussive = float(np.mean(flux > 4 * np.median(flux + 1e-12)))
    return (f'{path.split(chr(92))[-1]:34} rms {rms:.3f}  bass {low:.2f}  centroid {centroid:6.0f} Hz  '
            f'silent {silent:.2f}  hits {percussive:.3f}')


for p in sys.argv[1:]:
    print(describe(p))
