#!/usr/bin/env python3
"""Find the VxWorks symbol table (SYMBOL: hash link, name, value, group/type) in a RAM dump: syms.py ram.bin out.txt"""
import struct, sys, re
d = open(sys.argv[1], 'rb').read(); n = len(d) // 4; w = struct.unpack('<%dI' % n, d[:n * 4]); B = 0x80000000; E = B + len(d)
nm = re.compile(rb'[A-Za-z_.$][\w.$]{1,120}\0')
def name(a):
    m = nm.match(d, a - B) if B < a < E else None; return m.group()[:-1].decode() if m and d[a - B - 1] == 0 else None
best = {}
for st in (4, 5, 6):
    i = 0
    while i < n - st:
        j = i; L = []
        while j < n - st and (s := name(w[j + 1])) and (w[j] == 0 or B <= w[j] < E): L.append((w[j + 2], w[j + 3], s)); j += st
        if len(L) > 50: best[(B + i * 4, st)] = L; i = j
        else: i += 1
for k, L in best.items(): print(hex(k[0]), 'stride', k[1] * 4, len(L), L[:3])
if best:
    A = sorted({x for L in best.values() for x in L}); open(sys.argv[2], 'w').write(''.join('%08x %08x %s\n' % x for x in A)); print(len(A))
