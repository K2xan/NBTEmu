#!/usr/bin/env python3
"""Build NBT HU coding blocks (CAF 0x0DED 003.012.003) from the feature table compiled into HmiMain3D.

  mkcoding.py [--set FEATURE=value ...] [--out DIR]    -> DIR/emu-coding-3000.bin ... 3006.bin + coding.txt

Every feature starts at its "all bits zero" setting if the table has one, otherwise its first listed value;
then the emulator defaults below and --set overrides are applied.  Entry layout (36 bytes):
  +4 name, +8 u16 block | u16 first byte, +12 last byte, +16 (value<<8)|mask, value right-aligned (shifted up to the mask's low bit), +20 feature id, +24 va name."""
import struct, sys, os, argparse, collections
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
B = os.path.join(ROOT, 'firmware/rootfs_hu/istep/opt/hmi/bin/zipped/HmiMain3D')
TABLE = 0x9879ea8
DEFAULTS = {   # emulator defaults: English (UK) master language, German/Dutch/English US selectable, Europe
    'LANGUAGE_MASTER': 'english_uk', 'LANGUAGE_ENGLISH_UK': 'master', 'LANGUAGE_ENGLISH_US': 'list',
    'LANGUAGE_GERMAN': 'list', 'LANGUAGE_DUTCH': 'list', 'LANGUAGE_FRENCH': 'list',
    'LANGUAGE_1': 'english_uk', 'LANGUAGE_2': 'deutsch', 'LANGUAGE_3': 'niederlaendisch', 'LANGUAGE_4': 'english_us',
    'LANGUAGE_DEFAULT': 'nicht_aktiv', 'HMI_BRAND': 'bmw', 'COUNTRY': 'ece', 'RADIO_COUNTRY': 'ece',
    'DEFAULT_WEG_EINHEIT': 'km', 'DEFAULT_ZEIT_EINHEIT': '24h', 'EINHEITEN_MASTER': 'hmi',
}
def load():
    d = open(B, 'rb').read()
    phoff, = struct.unpack_from('<I', d, 28); phnum, = struct.unpack_from('<H', d, 44)
    segs = [struct.unpack_from('<IIIIIIII', d, phoff + i * 32) for i in range(phnum)]
    def off(x):
        for t, o, v, p, fs, ms, fl, al in segs:
            if t == 1 and v <= x < v + fs: return o + x - v
    def s(x):
        o = off(x); e = d.find(b'\0', o); return d[o:e].decode('latin1')
    feats = collections.OrderedDict(); i = 1
    while True:
        w = struct.unpack_from('<9I', d, off(TABLE + 36 * i)); i += 1
        va = s(w[6])
        if va == 'va_LAST_ENTRY': break
        name = s(w[1]); blk, first = w[2] & 0xffff, w[2] >> 16
        val = va[len('va_' + name):].lstrip('_') or 'aktiv'
        feats.setdefault(name, []).append(dict(block=blk, first=first, last=max(w[3], first),
                                               value=(w[4] >> 8) & 0xffff, mask=w[4] & 0xff, opt=val))
    return feats
def main():
    a = argparse.ArgumentParser(); a.add_argument('--set', action='append', default=[])
    a.add_argument('--profile', help='car profile file: FEATURE=option lines, # comments (e.g. emu/cars/f11_user.txt)')
    a.add_argument('--list', action='store_true', help='print every feature and its options')
    a.add_argument('--out', default=os.path.join(ROOT, 'emu', 'ifs_extra')); o = a.parse_args()
    feats = load(); want = dict(DEFAULTS)
    if o.list:
        for k, v in feats.items(): print('%04x %-3d %s: %s' % (v[0]['block'], v[0]['first'], k, ' '.join(e['opt'] for e in v)))
        return
    if o.profile:
        for line in open(o.profile):
            line = line.split('#')[0].strip()
            if line: k, v = line.split('=', 1); want[k.strip()] = v.strip()
    for kv in o.set: k, v = kv.split('=', 1); want[k] = v
    for k in want:
        if k not in feats: print('warning: unknown feature %s' % k)
    size = collections.defaultdict(int)
    for f in feats.values():
        for e in f: size[e['block']] = max(size[e['block']], e['last'] + 1)
    blocks = {b: bytearray(n) for b, n in size.items()}
    report = []
    for name, opts in feats.items():
        pick = None
        if name in want:
            pick = next((e for e in opts if e['opt'] == want[name]), None)
            if pick is None: print('warning: %s has no option %s (have %s)' % (name, want[name], [e['opt'] for e in opts]))
        if pick is None: pick = next((e for e in opts if e['value'] == 0), opts[0])
        e = pick; buf = blocks[e['block']]
        if e['mask']:
            sh = (e['mask'] & -e['mask']).bit_length() - 1        # value is stored right-aligned
            buf[e['first']] = (buf[e['first']] & ~e['mask'] | ((e['value'] << sh) & e['mask'])) & 0xff
        report.append('%04x +%-3d %-40s = %s' % (e['block'], e['first'], name, e['opt']))
    # CAF_ID block 0x3006: CAF 0x00000DED version 003.012.003 (first byte from the table)
    if 0x3006 in blocks:
        cid = blocks[0x3006]; cid[1:8] = bytes([0x00, 0x00, 0x0d, 0xed, 3, 12, 3])[:len(cid) - 1]
    os.makedirs(o.out, exist_ok=True)
    for b, buf in sorted(blocks.items()):
        if b > 0x3006: continue
        open(os.path.join(o.out, 'emu-coding-%04x.bin' % b), 'wb').write(bytes(buf))
        print('block %04x: %d bytes' % (b, len(buf)))
    open(os.path.join(ROOT, 'emu', 'coding.txt'), 'w').write('\n'.join(report) + '\n')
main()
