"""Lists or extracts files from an ISO 9660 image (a PSP UMD image).

    iso_list.py image.iso                 list every file: size, LBA, path
    iso_list.py image.iso PATH OUT        extract one file
"""
import struct
import sys

SECTOR = 2048


def walk(f, lba, size, prefix, out):
    f.seek(lba * SECTOR)
    data = f.read(size)
    pos = 0
    while pos < len(data):
        length = data[pos]
        if length == 0:
            pos = (pos // SECTOR + 1) * SECTOR
            continue
        rec = data[pos:pos + length]
        ext_lba = struct.unpack_from('<I', rec, 2)[0]
        ext_size = struct.unpack_from('<I', rec, 10)[0]
        flags = rec[25]
        name_len = rec[32]
        name = rec[33:33 + name_len]
        pos += length
        if name in (b'\x00', b'\x01'):
            continue
        name = name.decode('ascii', 'replace').split(';')[0]
        path = prefix + '/' + name
        if flags & 2:
            walk(f, ext_lba, ext_size, path, out)
        else:
            out.append((path, ext_lba, ext_size))


def files(image):
    with open(image, 'rb') as f:
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        root = pvd[156:156 + 34]
        lba = struct.unpack_from('<I', root, 2)[0]
        size = struct.unpack_from('<I', root, 10)[0]
        out = []
        walk(f, lba, size, '', out)
        return out


if __name__ == '__main__':
    entries = files(sys.argv[1])
    if len(sys.argv) == 2:
        for path, lba, size in entries:
            print(f'{size:>12} {lba:>8} {path}')
    else:
        want = sys.argv[2].lower().lstrip('/')
        for path, lba, size in entries:
            if path.lower().lstrip('/') == want:
                with open(sys.argv[1], 'rb') as f, open(sys.argv[3], 'wb') as o:
                    f.seek(lba * SECTOR)
                    o.write(f.read(size))
                print('extracted', path, size)
                break
        else:
            sys.exit('not found: ' + sys.argv[2])
