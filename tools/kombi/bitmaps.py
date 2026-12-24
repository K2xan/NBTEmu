#!/usr/bin/env python3
"""Decode the bitmap table of the 6WB (L6_FPK) resource block (swfl_000016e8, mapped at 0xBC000000).
   Container: AFFAAFFA {type, offset}; type 1 = bitmaps, type 4 = fonts.  Bitmap block: B1ABB1AB, size, version, 0,
   {id, offset}...; bitmap: u16 id, height, width, format (8 = RGB888, 0xA = RGBA6666), u32 size, RLE data
   (0x80|n: one pixel n times, n: n pixels; 3 bytes per pixel, little endian).
   bitmaps.py <image> <out dir> [sheet.png]"""
import struct, sys, os
from PIL import Image, ImageDraw
import numpy as np
def table(d, b=0x60):
    """header: magic, size, version, 0, variants V, count N, V variant numbers; then N x {id, V offsets} (Resources_getBitmap_indexed); first variant"""
    V, N = struct.unpack_from('<2I', d, b + 16); w = struct.unpack_from('<%dI' % (N * (V + 1)), d, b + 24 + 4 * V)
    return {w[i]: b + w[i + 1] for i in range(0, len(w), V + 1) if w[i + 1]}
def decode(d, o):
    i, h, w, f, n = struct.unpack_from('<4HI', d, o); p = o + 12; e = p + n; out = bytearray(); total = w * h * 3
    while p < e and len(out) < total:
        c = d[p]; p += 1; k = c & 0x7f
        if c & 0x80: out += d[p:p + 3] * k; p += 3
        else: out += d[p:p + 3 * k]; p += 3 * k
    ok = len(out) == total; a = np.frombuffer(bytes(out[:total]).ljust(total, b'\0'), np.uint8).reshape(h, w, 3).astype(np.uint32)
    if f == 8: return i, w, h, f, ok, Image.fromarray(a[:, :, ::-1].astype(np.uint8), 'RGB').convert('RGBA')
    v = a[:, :, 0] | a[:, :, 1] << 8 | a[:, :, 2] << 16
    x = np.stack([v >> 18 & 63, v >> 12 & 63, v >> 6 & 63, v & 63], 2); return i, w, h, f, ok, Image.fromarray((x * 255 // 63).astype(np.uint8), 'RGBA')
if __name__ == '__main__':
    d = open(sys.argv[1], 'rb').read(); os.makedirs(sys.argv[2], exist_ok=True); L = []
    for k, o in sorted(table(d).items()):
        try: r = decode(d, o)
        except Exception as x: print(k, hex(o), x); continue
        if not r[4]: print('short', r[:4])
        r[5].save('%s/%04d_%dx%d.png' % (sys.argv[2], *r[:3])); L.append(r)
    print(len(L), 'bitmaps', {f: sum(r[3] == f for r in L) for f in {r[3] for r in L}})
    if len(sys.argv) > 3:
        W = 1900; x = y = rh = 0; S = Image.new('RGBA', (W, 60000), (50, 54, 62, 255)); D = ImageDraw.Draw(S)
        for r in L:
            if r[0] <= 24: continue
            m = r[5]; m.thumbnail((150, 150))
            if x + m.width + 6 > W: x = 0; y += rh + 16; rh = 0
            S.alpha_composite(m, (x, y + 10)); D.text((x, y), str(r[0]), fill=(255, 200, 80)); x += max(m.width, 20) + 6; rh = max(rh, m.height)
        S.crop((0, 0, W, y + rh + 16)).save(sys.argv[3])
