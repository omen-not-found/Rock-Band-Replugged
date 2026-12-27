"""Removes text and camera metadata from PNG files (tEXt, zTXt, iTXt, eXIf,
tIME), in place. The image itself is untouched: every other chunk, pixel
data included, is copied byte for byte. Drawings exported from a tablet
carry its file names and resolution; a published pack should not.

    strip_png_metadata.py FILE_OR_FOLDER ...
"""
import os
import struct
import sys

DROP = {b'tEXt', b'zTXt', b'iTXt', b'eXIf', b'tIME'}
SIGNATURE = b'\x89PNG\r\n\x1a\n'


def strip(path):
    data = open(path, 'rb').read()
    if data[:8] != SIGNATURE:
        return False
    out, i, dropped = [SIGNATURE], 8, False
    while i + 8 <= len(data):
        length, = struct.unpack('>I', data[i:i + 4])
        kind = data[i + 4:i + 8]
        end = i + 12 + length
        if kind in DROP:
            dropped = True
        else:
            out.append(data[i:end])
        i = end
    if dropped:
        open(path, 'wb').write(b''.join(out))
    return dropped


def main():
    count = 0
    for arg in sys.argv[1:]:
        paths = [arg] if os.path.isfile(arg) else [os.path.join(r, f) for r, _, fs in os.walk(arg) for f in fs]
        for p in paths:
            if p.lower().endswith('.png') and strip(p):
                count += 1
                print('stripped', p)
    print(count, 'files changed')


if __name__ == '__main__':
    main()
