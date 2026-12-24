#!/usr/bin/env python3
"""Build the shader database: every NVIDIA shader binary the HMI can load, with its GLSL source.
Sources: data/ro/*/scene/**/*.nfx (binaries + sources embedded) and common/shader (*.shd + *.glsl).
Writes graphics/shaders/<hash>_<len>.{vert,frag} and graphics/shaders/index.tsv
   shaderdb.py"""
import os, re, sys, struct, glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nfx import unpack
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
HMI = os.path.join(ROOT, 'firmware/rootfs_hu/istep/opt/hmi/data/ro')
OUT = os.path.join(ROOT, 'graphics/shaders')

def fnv(b):
    h = 2166136261
    for c in b: h = ((h ^ c) * 16777619) & 0xffffffff
    return h

def kind_of(src):
    return 'vert' if re.search(r'\bgl_Position\b', src) else 'frag'

def scan(d):
    """yield ('bin', offset, bytes) and ('src', offset, text) in file order"""
    items = []
    for m in re.finditer(b'NVuc', d):
        n = struct.unpack_from('<I', d, m.start() - 4)[0]
        if 64 < n < 200000: items.append(('bin', m.start(), d[m.start():m.start() + n]))
    for m in re.finditer(rb'void\s+main\s*\(', d):
        s = d.rfind(b'\x00', 0, m.start()) + 1; e = d.find(b'\x00', m.start())
        items.append(('src', s, d[s:e].decode('latin1')))
    return sorted(items, key=lambda x: x[1])

DECL = re.compile(r'\b(?:attribute|uniform|varying)\s+(?:(?:lowp|mediump|highp)\s+)?\w+\s+([^;]+);')

def declared(src):
    out = set()
    for lst in DECL.findall(re.sub(r'//[^\n]*', '', src)):
        for v in lst.split(','):
            m = re.match(r'\s*(\w+)', v)
            if m: out.add(m.group(1))
    return out

def pair(items, origin):
    """match every binary to the source in the same file that declares the binary's symbol names
    (binaries keep the names of their attributes/uniforms/varyings)"""
    bins = [x for x in items if x[0] == 'bin']; srcs = [x for x in items if x[0] == 'src']
    vocab = set().union(*[declared(x[2]) for x in srcs]) if srcs else set()
    out, unmatched = [], 0
    for bi, b in enumerate(bins):
        names = set(t.decode() for t in re.findall(rb'[A-Za-z_][A-Za-z0-9_]+', b[2])) & vocab
        best = None
        for si, s in enumerate(srcs):
            d = declared(s[2])
            if not names <= d: continue
            # prefer the source of the right kind with the fewest extra declarations, then the closest position
            score = (len(d - names), abs(si - bi))
            if best is None or score < best[0]: best = (score, s)
        if best is None: unmatched += 1; continue
        out.append((b[2], best[1][2], origin))
    if unmatched: print('  %s: %d of %d binaries without a matching source' % (origin, unmatched, len(bins)))
    return out

def main():
    entries = {}
    for f in sorted(glob.glob(HMI + '/**/*.nfx', recursive=True)):
        try: d = unpack(open(f, 'rb').read())
        except Exception as e: print('  skip', f, e); continue
        for b, s, o in pair(scan(d), os.path.relpath(f, HMI)):
            entries.setdefault((fnv(b), len(b)), (s, o))
    for f in sorted(glob.glob(HMI + '/common/shader/*.shd')):
        g = f[:-4] + '.glsl'
        if os.path.exists(g):
            b = open(f, 'rb').read()
            entries.setdefault((fnv(b), len(b)), (open(g, encoding='latin1').read().replace('\r', ''), os.path.relpath(g, HMI)))
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, 'index.tsv'), 'w') as idx:
        idx.write('hash\tlen\tkind\tfile\torigin\n')
        for (h, n), (s, o) in sorted(entries.items()):
            k = kind_of(s); name = '%08x_%d.%s' % (h, n, k)
            open(os.path.join(OUT, name), 'w').write(s)
            idx.write('%08x\t%d\t%s\t%s\t%s\n' % (h, n, k, name, o))
    print(len(entries), 'shader binaries with source ->', OUT)


if __name__ == '__main__':
    main()
