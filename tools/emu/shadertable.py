#!/usr/bin/env python3
"""shadertable.py OUT : table of the HMI's shaders (names, types, offsets) for the published libGLESv2_CM.so, from graphics/shaders
(made by shaderdb.py from the user's own firmware).  Format: see load_table() in graphics/sgl/sgl_tex.c."""
import os, struct, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'graphics', 'sgl'))
import glsl2c
TYPES = {t: i + 1 for i, t in enumerate('float vec2 vec3 vec4 int ivec2 ivec3 ivec4 bool bvec2 bvec3 bvec4 mat2 mat3 mat4 sampler2D samplerCube'.split())}

def syms(l):
    return struct.pack('<H', len(l)) + b''.join(struct.pack('<BBH', TYPES[t], c, o) + n.encode() + b'\0' for n, t, c, o in l)

def main(out):
    d = os.path.join(ROOT, 'graphics', 'shaders'); rows = [l.rstrip('\n').split('\t') for l in open(os.path.join(d, 'index.tsv'), encoding='utf-8')][1:]
    b = b''; n = 0
    for h, ln, kind, f, origin in rows:
        try: sh = glsl2c.Shader(open(os.path.join(d, f), encoding='latin1').read(), 's%s_%s' % (h, ln), kind).parse()
        except Exception as e: print('  skipped', f, e); continue
        b += struct.pack('<5I', int(h, 16), int(ln), (1 if kind == 'vert' else 2) | int(sh.uses_fragcoord) << 8, sh.ulen, sh.vlen)
        b += syms([(a, t, 1, i) for i, (a, t) in enumerate(sh.attrs)]) + syms(sh.unis) + syms(sh.vars); n += 1
    open(out, 'wb').write(b'SGT1' + struct.pack('<I', n) + b); print(n, 'shaders ->', out)

if __name__ == '__main__': main(sys.argv[1])
