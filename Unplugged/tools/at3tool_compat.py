"""Stand-in for Sony's at3tool encoder, built on the open-source atracdenc, writing
the files the way the game's own are laid out:

    at3tool_compat.py -e -br 66 -wholeloop in.wav out.at3    ATRAC3 mono, 192-byte frames (song tracks)
    at3tool_compat.py -e -br 352 -wholeloop in.wav out.at3   ATRAC3plus stereo, 2048-byte frames (previews)

atracdenc has no mono ATRAC3 mode: given mono input at 132 kbps it writes each
192-byte mono sound unit twice per 384-byte frame, so the first half of every
frame is exactly a 66 kbps mono frame. The RIFF header (fmt, fact with the
encoder delay, smpl whole-song loop) matches what at3tool writes.

The atracdenc executable is found from ATRACDENC, beside this script, or next to its
repository at ../../thirdparty/atracdenc/build-msvc/src/Release/atracdenc.exe.
"""
import os
import struct
import subprocess
import sys
import tempfile
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
BESIDE = os.path.join(HERE, 'atracdenc.exe')
ATRACDENC = os.environ.get('ATRACDENC') or (BESIDE if os.path.isfile(BESIDE) else '') or os.path.normpath(
    os.path.join(HERE, '..', '..', 'thirdparty', 'atracdenc', 'build-msvc', 'src', 'Release', 'atracdenc.exe'))

AT3_DELAY = 1024        # atracdenc's ATRAC3 encoder delay (what its own RIFF writer puts in fact)
AT3P_DELAY = 2048       # atracdenc's ATRAC3plus delay: one frame (2048 samples)
# at3tool's ATRAC3plus stereo 352 kbps fmt extension: version 1, then the codec config bytes.
AT3P_GUID = bytes.fromhex('bfaa23e958cb7144a119fffa01e4ce62')


def chunk(cid, body):
    return cid + struct.pack('<I', len(body)) + body + (b'\0' if len(body) & 1 else b'')


def smpl(start, end):
    # manufacturer, product, period (22676 ns = 1/44100), unity note 60, pitch fraction, SMPTE format/offset,
    # 1 loop, no sampler data; loop: id 0, type 0 (forward), start, end, fraction 0, play count 0 (infinite).
    return struct.pack('<9I', 0, 0, 22676, 60, 0, 0, 0, 1, 0x18) + struct.pack('<6I', 0, 0, start, end, 0, 0)


def riff(fmt, samples, delay, data, loop):
    body = b'WAVE' + chunk(b'fmt ', fmt) + chunk(b'fact', struct.pack('<II', samples, delay))
    if loop:
        body += chunk(b'smpl', smpl(delay, samples + delay - 1))
    body += chunk(b'data', data)
    return b'RIFF' + struct.pack('<I', len(body)) + body


def wav_info(path):
    with wave.open(path, 'rb') as w:
        return w.getnchannels(), w.getframerate(), w.getsampwidth(), w.getnframes(), w.readframes(w.getnframes())


def as_wav(path, channels, rate, pcm, out):
    with wave.open(out, 'wb') as w:
        w.setnchannels(channels); w.setsampwidth(2); w.setframerate(rate); w.writeframes(pcm)


def encode(codec, src, raw):
    r = subprocess.run([ATRACDENC, '-e', codec, '--container', 'raw', '-i', src, '-o', raw],
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if r.returncode != 0:
        sys.exit(f'atracdenc failed on {src}: {r.stderr.decode(errors="replace").strip()}')
    return open(raw, 'rb').read()


def main(argv):
    args = [a for a in argv if a not in ('-wholeloop',)]
    loop = '-wholeloop' in argv
    if len(args) != 5 or args[0] != '-e' or args[1] != '-br':
        sys.exit(__doc__)
    bitrate, src, dst = int(args[2]), args[3], args[4]
    channels, rate, width, frames, pcm = wav_info(src)
    if rate != 44100 or width != 2:
        sys.exit(f'{src}: needs 44.1 kHz 16-bit PCM (got {rate} Hz, {8 * width}-bit)')
    with tempfile.TemporaryDirectory() as tmp:
        if bitrate <= 132:
            # Mono ATRAC3, 192-byte frames.
            if channels != 1:
                import array
                a = array.array('h', pcm)
                pcm = array.array('h', ((a[i] + a[i + 1]) // 2 for i in range(0, len(a), 2))).tobytes()
            mono = os.path.join(tmp, 'mono.wav')
            as_wav(mono, 1, rate, pcm, mono)
            raw = encode('atrac3', mono, os.path.join(tmp, 'out.raw'))
            if len(raw) % 384:
                sys.exit('unexpected ATRAC3 frame size from atracdenc')
            data = b''.join(raw[i:i + 192] for i in range(0, len(raw), 384))
            fmt = struct.pack('<HHIIHHH', 0x270, 1, 44100, 8269, 192, 0, 14) + \
                struct.pack('<HIHHHH', 1, 0x0800, 0, 0, 1, 0)
            out = riff(fmt, frames, AT3_DELAY, data, loop)
        else:
            # Stereo ATRAC3plus, 2048-byte frames (352 kbps).
            if channels == 1:
                import array
                a = array.array('h', pcm)
                st = array.array('h', bytes(len(pcm) * 2))
                st[0::2] = a; st[1::2] = a
                pcm = st.tobytes()
            stereo = os.path.join(tmp, 'stereo.wav')
            as_wav(stereo, 2, rate, pcm, stereo)
            data = encode('atrac3plus', stereo, os.path.join(tmp, 'out.raw'))
            if len(data) % 2048:
                sys.exit('unexpected ATRAC3plus frame size from atracdenc')
            fmt = struct.pack('<HHIIHHH', 0xFFFE, 2, 44100, 44100, 2048, 0, 34) + \
                struct.pack('<HI', 0x0800, 3) + AT3P_GUID + bytes.fromhex('010028ff0000000000000000')
            out = riff(fmt, frames, AT3P_DELAY, data, loop)
    with open(dst, 'wb') as f:
        f.write(out)


if __name__ == '__main__':
    main(sys.argv[1:])
