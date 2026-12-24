#!/usr/bin/env python3
"""Scene tree of the 6WB firmware (memory image of the running main program, e.g. ram.bin from kombi-emu -d 80000000:600000:ram.bin).
   Planes: table of pointers at 0x8050AAC0; record: u16 uid, parent, index, s16 x, y, u16 w, h; +36 number of children, +40 list {type, pointer},
   +52 and +56 pointers to the state (starts with x, y: must be changed too).
   Children: u16 uid, plane, index, _, s16 x, y, u16 w, h; picture number at +28 for pictures.
   scene.py ram.bin [plane | pic NUMBER ...]"""
import struct, sys
PT = 0x8050AAC0
class Scene:
    def __init__(s, path):
        s.d = open(path, 'rb').read(); s.planes = {}
        for i in range(400):
            p = s.u32(PT + 4 * i)
            if not 0x80200000 <= p < 0x80600000: break
            s.planes[i] = p
    def u32(s, a): return struct.unpack_from('<I', s.d, a - 0x80000000)[0]
    def head(s, a):
        """uid, parent, index, _, x, y, w, h (planes have no gap before x)"""
        if a in s.planes.values(): h = struct.unpack_from('<3H2h2H', s.d, a - 0x80000000); return h[:3] + (0,) + h[3:]
        return struct.unpack_from('<4H2h2H', s.d, a - 0x80000000)
    def pos(s, a): return a + (6 if a in s.planes.values() else 8)
    def raw(s, a, n=56): return s.d[a - 0x80000000:a - 0x80000000 + n]
    def children(s, i):
        p = s.planes[i]; n = struct.unpack_from('<H', s.d, p + 36 - 0x80000000)[0]; l = s.u32(p + 40)
        return [(s.u32(l + 8 * k), s.u32(l + 8 * k + 4)) for k in range(n)] if 0x80200000 <= l < 0x80600000 else []
if __name__ == '__main__':
    S = Scene(sys.argv[1]); print(len(S.planes), 'planes')
    if len(sys.argv) > 2 and sys.argv[2] == 'pic':
        want = {int(x) for x in sys.argv[3:]}
        for i in S.planes:
            for t, p in S.children(i):
                if t in (1, 2, 3) and S.u32(p + 28) in want: print('pic', S.u32(p + 28), 'type', t, hex(p), 'plane', i, S.head(p))
    elif len(sys.argv) > 2:
        for t, p in S.children(int(sys.argv[2])): print(t, hex(p), S.head(p), [hex(x) for x in struct.unpack('<10I', S.raw(p)[16:])])
    else:
        for i, p in S.planes.items():
            c = S.children(i); print(i, hex(p), S.head(p), 'children', len(c), {t: sum(x == t for x, _ in c) for t in {x for x, _ in c}})
