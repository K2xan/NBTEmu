#!/usr/bin/env python3
"""Unpack HMI scene files (.nfx): "ME" + u32 BE payload length + u32 LE unpacked size + UCL NRV2D stream.
   nfx.py FILE.nfx [OUT]          -> unpacked bytes (default FILE.nfx.bin)"""
import sys, struct

def nrv2d(src, out_size):
    dst = bytearray(); ilen = 0; bb = 0; last_off = 1
    def getbit():
        nonlocal bb, ilen
        bb = (bb << 1) & 0xffffffff
        if bb & 0xff == 0:
            bb = src[ilen] * 2 + 1; ilen += 1
        return (bb >> 8) & 1
    while True:
        while getbit():
            dst.append(src[ilen]); ilen += 1
        m_off = 1
        while True:
            m_off = m_off * 2 + getbit()
            if getbit(): break
            m_off = (m_off - 1) * 2 + getbit()
        if m_off == 2:
            m_off = last_off; m_len = getbit()
        else:
            m_off = (m_off - 3) * 256 + src[ilen]; ilen += 1
            if m_off == -1 or m_off == 0xffffffff: break
            m_len = (m_off ^ 1) & 1
            m_off >>= 1; m_off += 1; last_off = m_off
        m_len = m_len * 2 + getbit()
        if m_len == 0:
            m_len = 1
            while True:
                m_len = m_len * 2 + getbit()
                if getbit(): break
            m_len += 2
        m_len += (m_off > 0x500)
        p = len(dst) - m_off
        if p < 0: raise ValueError('bad offset at %d' % ilen)
        for k in range(m_len + 1): dst.append(dst[p + k])
    if len(dst) != out_size: raise ValueError('size %d != %d' % (len(dst), out_size))
    return bytes(dst)

def unpack(data):
    if data[:2] != b'ME': return data
    plen = struct.unpack('>I', data[2:6])[0]
    usize = struct.unpack('<I', data[6:10])[0]
    return nrv2d(data[10:6 + plen], usize)

if __name__ == '__main__':
    d = unpack(open(sys.argv[1], 'rb').read())
    out = sys.argv[2] if len(sys.argv) > 2 else sys.argv[1] + '.bin'
    open(out, 'wb').write(d); print(out, len(d), 'bytes')
