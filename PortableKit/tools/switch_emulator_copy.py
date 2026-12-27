#!/usr/bin/env python3
"""A copy of a Switch build's ELF for Ryujinx.

GCC 16's exception unwinder (libgcc) checks for the Guarded Control Stack with
CHKFEAT and, where present, reads GCSPR_EL0. The Switch's Cortex-A57 treats
CHKFEAT as a hint that does nothing, so that code is never reached there; but
Ryujinx translates whole blocks ahead of running them and stops at the GCS
instructions. This copy replaces CHKFEAT X16 and the GCS instructions with
what the A57 does with them (nothing), which changes nothing on the console.

    switch_emulator_copy.py <program>.elf <copy>.elf

Then make the .nro from the copy with elf2nro (docs in the port's SWITCH.md).
"""
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
data = bytearray(open(src, 'rb').read())
assert data[:4] == b'\x7fELF'
shoff = struct.unpack_from('<Q', data, 0x28)[0]; shentsize, shnum = struct.unpack_from('<HH', data, 0x3A)
count = 0
for i in range(shnum):
    off = shoff + i * shentsize
    flags = struct.unpack_from('<Q', data, off + 8)[0]
    if not flags & 0x4: continue  # SHF_EXECINSTR
    start, size = struct.unpack_from('<QQ', data, off + 0x18)
    for p in range(start, start + size - 3, 4):
        word = struct.unpack_from('<I', data, p)[0]
        if word == 0xD503251F:  # CHKFEAT X16 -> NOP
            struct.pack_into('<I', data, p, 0xD503201F); count += 1
        elif word & 0xFFFFFFE0 == 0xD53B2520:  # MRS Xt, GCSPR_EL0 -> MOV Xt, #0 (unreached on the A57)
            struct.pack_into('<I', data, p, 0xD2800000 | (word & 31)); count += 1
        elif word & 0xFFFFFFE0 in (0xD52B7720, 0xD50B7700, 0xD50B7780, 0xD50B7760):  # other GCS ops -> NOP
            struct.pack_into('<I', data, p, 0xD503201F); count += 1
open(dst, 'wb').write(data); print(count, 'GCS instructions replaced')
