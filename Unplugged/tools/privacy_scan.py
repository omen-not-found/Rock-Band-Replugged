"""Looks for personal traces in files about to be published: text in any
file (programs included), and metadata chunks in PNG images (EXIF, XMP,
text), which can name a device, an app account or a person.

The words to look for are personal themselves, so they are never in this
repository: they come from a file kept outside it, one regular expression
a line (case ignored, # starts a comment).

usage: privacy_scan.py <words file> <folder or file>...
Exit code 1 when something was found.
"""
import os
import re
import struct
import sys


def png_chunks(data):
    i = 8
    while i + 8 <= len(data):
        length, kind = struct.unpack('>I4s', data[i:i + 8])
        yield kind, data[i + 8:i + 8 + length]
        i += 12 + length


def main():
    words = [l.split('#')[0].strip() for l in open(sys.argv[1], encoding='utf-8')]
    pattern = re.compile('|'.join('(?:%s)' % w for w in words if w).encode(), re.I)
    found = 0
    for target in sys.argv[2:]:
        paths = [target] if os.path.isfile(target) else \
            [os.path.join(r, n) for r, _, ns in os.walk(target) for n in ns]
        for path in paths:
            data = open(path, 'rb').read()
            if data[:8] == b'\x89PNG\r\n\x1a\n':
                for kind, body in png_chunks(data):
                    if kind in (b'tEXt', b'iTXt', b'zTXt', b'eXIf'):
                        print('%s: %s metadata (%d bytes): strip it' % (path, kind.decode(), len(body)))
                        found += 1
                continue
            for m in pattern.finditer(data):
                context = data[max(0, m.start() - 30):m.end() + 30]
                print('%s: %r' % (path, re.sub(rb'[^ -~]', b'.', context).decode()))
                found += 1
    print('%d findings' % found)
    sys.exit(1 if found else 0)


if __name__ == '__main__':
    main()
