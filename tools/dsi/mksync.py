#!/usr/bin/env python3
"""mksync.py [--coding DIR] [--out FILE]
Build the SysetService master "ProxySync" buffer that emu-dsi sends to stage1's syset proxy
(CSysetRootMeta binary stream).  Record format (reverse engineered from stage1, CSysetRootMeta::fromBinaryStream):
  u8 tag: bits 0-2 type (0 KEY, 1 ?, 2 ADJ, 3 Cb = coding block), bits 3-4 id width (1/2/4/8 bytes),
          bits 5-7 length width (0: u8, 1: u16)
  Cb:  tag | u8 major, u8 minor, u8 patch | id | len | data
The coding blocks (CAF HU_NBT 0x0DED, blocks 0x3000..0x3007) are compiled into stage1 with their name, version
3.12.4, size and default contents; we start from those defaults and overlay emu/ifs_extra/emu-coding-XXXX.bin."""
import struct, sys, os, argparse
ap = argparse.ArgumentParser()
ap.add_argument('--stage1', default='firmware/rootfs_hu/istep/opt/sys/bin/zipped/stage1')
ap.add_argument('--coding', default='emu/ifs_extra')
ap.add_argument('--out', default='emu/ifs_extra/emu-syset-sync.bin')
# your own car's VIN (needed only for your own activation codes): EMU_VIN or the private file emu/cars/vin.txt; else a made-up one
_v = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'emu', 'cars', 'vin.txt')
_v = open(_v).read().strip() if os.path.exists(_v) else 'WBA00000000000000'
ap.add_argument('--vin', default=os.environ.get('EMU_VIN', _v),
                help='KEY 0xF0001002 VIN (17 ASCII chars, empty = omit); read by stage1 getKeyVIN -> BMWLogistic -> SWT')
o = ap.parse_args()
# (id, name, size, default pointer) from the CSysetCbMeta constructors in stage1's syset configuration
CB = [(0x3000, 'HMI', 0x98, 0x82c7124), (0x3001, 'EXBOX', 0x97, 0x82c7088), (0x3002, 'AUDIO_TUNER_TRAFFIC', 0x96, 0x82c6fe4),
      (0x3003, 'TELEFON_TELEMATIK_ONLINE', 0x96, 0x82c72e0), (0x3004, 'SYSTEM_EINSTELLUNGEN', 0x96, 0x82c7248),
      (0x3005, 'APIX_CID', 0x96, 0x82c6f4c), (0x3006, 'CAF_ID', 0x8, 0x82c707c), (0x3007, 'SIGNATURE', 0x84, 0x82c71c0)]
VER = (3, 12, 4)
b = open(o.stage1, 'rb').read()
phoff, = struct.unpack_from('<I', b, 28); phnum, = struct.unpack_from('<H', b, 44)
segs = [struct.unpack_from('<IIIIIIII', b, phoff + i * 32) for i in range(phnum)]
def at(va, n):
    for t, so, v, p, fs, ms, fl, al in segs:
        if t == 1 and v <= va < v + fs: return b[so + va - v: so + va - v + n]
out = bytearray()
for cid, name, size, dp in CB:
    data = bytearray(at(dp, size))
    f = os.path.join(o.coding, 'emu-coding-%04x.bin' % cid)
    src = 'default'
    if os.path.exists(f):
        mine = open(f, 'rb').read()[:size]
        data[:len(mine)] = mine; src = '%s (%d bytes)' % (f, len(mine))
    tag = 3 | (1 << 3) | ((1 if size > 255 else 0) << 5)
    out += bytes([tag]) + bytes(VER) + struct.pack('<H', cid) + (struct.pack('<H', size) if size > 255 else bytes([size])) + data
    print('Cb 0x%04x %-26s %3d bytes  <- %s' % (cid, name, size, src))
# KEY records: tag (type 0, 4-byte id, u8 len) | u32 id | u8 len | data  (CSysetKeyMeta::fromBinaryStream @0x8220630)
if o.vin:
    v = o.vin.encode('ascii'); assert len(v) == 17, 'VIN must be 17 chars'
    out += bytes([0 | (2 << 3)]) + struct.pack('<I', 0xF0001002) + bytes([len(v)]) + v
    print('KEY 0xF0001002 VIN set')
open(o.out, 'wb').write(out)
print('wrote', o.out, len(out), 'bytes')
