#!/usr/bin/env python3
"""Wrap raw images in a little-endian MIPS ELF for gdb-multiarch: mkelf.py out.elf entry addr=file[:off:len] ..."""
import struct, sys
segs = []
for a in sys.argv[3:]:
    ad, f = a.split('=', 1); p = f.rsplit(':', 2); d = open(p[0], 'rb').read()
    if len(p) == 3: d = d[int(p[1], 0):int(p[1], 0) + int(p[2], 0)]
    segs.append((int(ad, 16), d))
n = len(segs); names = b'\0.shstrtab\0' + b''.join(b's%d\0' % i for i in range(n)); off = 52 + 32 * n; ph = b''; sh = b'\0' * 40; body = b''; no = 11
for i, (a, d) in enumerate(segs):
    ph += struct.pack('<8I', 1, off + len(body), a, a, len(d), len(d), 7, 4); sh += struct.pack('<10I', no, 1, 6, a, off + len(body), len(d), 0, 0, 4, 0); no += len(b's%d\0' % i); body += d + b'\0' * (-len(d) % 4)
so = off + len(body); sh += struct.pack('<10I', 1, 3, 0, 0, so, len(names), 0, 0, 1, 0); body += names
h = b'\x7fELF\x01\x01\x01' + b'\0' * 9 + struct.pack('<HHIIIIIHHHHHH', 2, 8, 1, int(sys.argv[2], 16), 52, so + len(names), 0x30000001, 52, 32, n, 40, n + 2, n + 1)
open(sys.argv[1], 'wb').write(h + ph + body + sh)
