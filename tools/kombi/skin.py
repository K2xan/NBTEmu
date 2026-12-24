#!/usr/bin/env python3
"""Put own pictures into a COPY of the 6WB graphics image, for use in kombi-emu only (a real cluster checks BMW's signature).
   skin.py <image> <folder with NNN*.png> <new image>
   NNN = bitmap number as written by bitmaps.py; the size must stay the same (word resize behind: other sizes, needs a layout that fits).  A picture that no longer fits in its old place
   goes into the room of the firmware's own test pictures 1..34 (never shown while driving); 1..34 can also be given own pictures."""
import sys, os, re, struct
import numpy as np
from PIL import Image
from bitmaps import table
TEST = range(1, 35)
def rle(px):
    """px: n x 3 bytes -> 0x80|n + pixel (run) or n + n pixels"""
    v = px[:, 0].astype(np.uint32) | px[:, 1].astype(np.uint32) << 8 | px[:, 2].astype(np.uint32) << 16; n = len(v)
    st = np.concatenate([[0], np.flatnonzero(v[1:] != v[:-1]) + 1, [n]]); raw = px.tobytes(); out = bytearray(); lit = 0; ls = 0
    def flush(a, b):
        while a < b: k = min(127, b - a); out.append(k); out.extend(raw[3 * a:3 * (a + k)]); a += k
    for a, b in zip(st[:-1].tolist(), st[1:].tolist()):
        if b - a < 2: continue
        flush(ls, a); ls = b
        while a < b: k = min(127, b - a); out.append(0x80 | k); out.extend(raw[3 * a:3 * a + 3]); a += k
    flush(ls, n); return bytes(out)
def encode(im, f):
    a = np.asarray(im.convert('RGBA')).reshape(-1, 4)
    if f == 8: return rle(np.ascontiguousarray(a[:, 2::-1]))
    q = (a.astype(np.uint32) * 63 + 127) // 255; v = q[:, 0] << 18 | q[:, 1] << 12 | q[:, 2] << 6 | q[:, 3]
    return rle(np.stack([v & 255, v >> 8 & 255, v >> 16 & 255], 1).astype(np.uint8))
def build(src, folder, dst, resize=False, base=0x60):
    d = bytearray(open(src, 'rb').read()); T = table(d); size = lambda o: 12 + struct.unpack_from('<I', d, o + 8)[0]
    V, N = struct.unpack_from('<2I', d, base + 16); assert V == 1; slot = {struct.unpack_from('<I', d, i)[0]: i + 4 for i in range(base + 28, base + 28 + 8 * N, 8)}
    use = {int(m[1]): os.path.join(folder, f) for f in os.listdir(folder) if (m := re.match(r'(\d+).*\.png$', f))}
    lo = min(T[i] for i in TEST); hi = max(T[i] + size(T[i]) for i in TEST)
    assert not any(lo <= o < hi for i, o in T.items() if i not in TEST)
    tiny = T[29]; blank = bytes(d[tiny:tiny + size(tiny)]); free = lo; moved = 0
    d[free:free + len(blank)] = blank
    for i in TEST: struct.pack_into('<I', d, slot[i], free - base); T[i] = free         # all test pictures now show the same grey one (or an own picture: spare numbers for layouts)
    free = (free + len(blank) + 3) & ~3
    for i, p in sorted(use.items()):
        o = T[i]; n, h, w, f = struct.unpack_from('<4H', d, o); n, f = (i, 10) if i in TEST else (n, f); im = Image.open(p)
        if im.size != (w, h) and not resize: sys.exit('%s: must be %dx%d' % (p, w, h))
        w, h = im.size; b = encode(im, f); r = struct.pack('<4HI', n, h, w, f, len(b)) + b
        if len(r) > size(o) or i in TEST:
            if free + len(r) > hi: sys.exit('no room left')
            o = free; free = (free + len(r) + 3) & ~3; moved += 1; struct.pack_into('<I', d, slot[i], o - base)
        d[o:o + len(r)] = r
    open(dst, 'wb').write(d); print(len(use), 'pictures,', moved, 'moved; room left %.1f MB' % ((hi - free) / 1e6))
if __name__ == '__main__': build(*sys.argv[1:4], resize='resize' in sys.argv[4:])
