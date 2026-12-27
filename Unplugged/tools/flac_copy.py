"""WAV to FLAC with libsndfile, called the way Pocket Encore calls ffmpeg:

    flac_copy.py -v error -y -i IN.wav -c:a flac -compression_level 8 OUT.flac
"""
import sys

import soundfile

arguments = sys.argv[1:]
source, target = arguments[arguments.index('-i') + 1], arguments[-1]
with soundfile.SoundFile(source) as wav, soundfile.SoundFile(
        target, 'w', wav.samplerate, wav.channels, 'PCM_16', format='FLAC', compression_level=1.0) as flac:
    for block in wav.blocks(blocksize=1 << 18, dtype='int16'):
        flac.write(block)
