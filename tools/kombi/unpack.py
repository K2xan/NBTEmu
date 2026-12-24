#!/usr/bin/env python3
"""Unpack a BMW flash package (<name>.bin + <name>.xml): decompress every FLASH-SEGMENT and build a flat image.
   unpack.py <nrv binary> <dir with .bin/.xml> <out dir> [name ...]      (run under Linux/WSL)"""
import sys, re, glob, os, subprocess, json
nrv, src, out = sys.argv[1:4]
for x in sorted(glob.glob(src + '/*.xml')):
    n = os.path.basename(x)[:-4]
    if sys.argv[4:] and n not in sys.argv[4:]: continue
    t = open(x, encoding='utf-8', errors='replace').read(); segs = []; method = None
    for s in re.findall(r'<FLASH-SEGMENT\b.*?</FLASH-SEGMENT>', t, re.S):
        g = lambda k: int(re.search(f'<{k}>([0-9A-Fa-f]+)', s).group(1), 16)
        a, e, ta, te = g('SOURCE-START-ADDRESS'), g('SOURCE-END-ADDRESS') + 1, g('TARGET-START-ADDRESS'), g('TARGET-END-ADDRESS') + 1
        o = f'{out}/{n}_{ta:08x}.seg'; r = 'raw'
        if re.search(r'COMPRESSION-STATUS="COMPRESSED"', s):
            for m in ([method] if method else 'bde'):
                r = subprocess.run([nrv, m, f'{src}/{n}.bin', str(a), str(e), str(te - ta), o], capture_output=True, text=True).stdout.strip()
                if r.startswith('OK') and os.path.getsize(o) == te - ta: method = m; break
        else: open(o, 'wb').write(open(f'{src}/{n}.bin', 'rb').read()[a:e])
        segs.append((ta, te, o, r))
    print(n, 'method', method, 'segments', len(segs), 'bad', sum(os.path.getsize(s[2]) != s[1] - s[0] for s in segs), 'range %08x-%08x' % (min(s[0] for s in segs), max(s[1] for s in segs)))
    if any(os.path.getsize(s[2]) != s[1] - s[0] for s in segs): print('  ', [(hex(s[0]), hex(s[1]), s[3]) for s in segs][:4])
    base = min(s[0] for s in segs); img = bytearray(b'\xff' * (max(s[1] for s in segs) - base))
    for a, e, o, r in segs: b = open(o, 'rb').read(); img[a - base:a - base + len(b)] = b; os.remove(o)
    open(f'{out}/{n}_{base:08x}.img', 'wb').write(img)
    json.dump([(hex(a), hex(e)) for a, e, _, _ in segs], open(f'{out}/{n}.map.json', 'w'))
