/* native.c : fast decompression for the setup program (nbtnative.dll, loaded with ctypes by setup.py).
 * LZO1X blocks (head unit packages, boot image) and NRV2B/2D/2E streams (cluster packages, HMI scenes).  All input is bounds-checked. */
#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API
#endif
typedef unsigned char u8;

/* returns the number of bytes written, -1 on bad data; *used = input bytes consumed */
API long lzo1x(const u8 *s, long n, u8 *d, long max, long *used)
{
    long i = 0, o = 0, t, m, k; int st;                 /* st: literals copied by the last instruction: 0..3, 4 = long run */
#define NEED(x) do { if (i + (x) > n) return -1; } while (0)
#define EXT(base) do { long z = 0; for (;;) { NEED(1); if (s[i]) break; z += 255; i++; } t = z + (base) + s[i++]; } while (0)
#define LIT(c) do { k = (c); if (i + k > n || o + k > max) return -1; memcpy(d + o, s + i, k); i += k; o += k; } while (0)
#define COPY(dist, c) do { m = o - (dist); k = (c); if (m < 0 || o + k > max) return -1; while (k--) d[o++] = d[m++]; } while (0)
    st = 0; NEED(1);
    if (s[0] > 17) { t = s[i++] - 17; LIT(t); st = t < 4 ? (int)t : 4; }
    for (;;) {
        long tail;
        NEED(1); t = s[i++];
        if (t < 16) {
            if (st == 0) { if (!t) EXT(15); LIT(t + 3); st = 4; continue; }
            NEED(1);
            if (st == 4) { long q = 1 + 0x800 + (t >> 2) + ((long)s[i++] << 2); COPY(q, 3); }
            else { long q = 1 + (t >> 2) + ((long)s[i++] << 2); COPY(q, 2); }
            tail = s[i - 2] & 3;
        } else if (t >= 64) { long q, c = (t >> 5) + 1; NEED(1); q = 1 + ((t >> 2) & 7) + ((long)s[i++] << 3); tail = s[i - 2] & 3; COPY(q, c); }
        else if (t >= 32) { long q, c; t &= 31; if (!t) EXT(31); c = t + 2; NEED(2); q = 1 + ((s[i] | (long)s[i + 1] << 8) >> 2); tail = s[i] & 3; i += 2; COPY(q, c); }
        else {
            long q = (t & 8) << 11, c; t &= 7; if (!t) EXT(7); c = t + 2; NEED(2); q += (s[i] | (long)s[i + 1] << 8) >> 2; tail = s[i] & 3; i += 2;
            if (!q) { if (used) *used = i; return o; }  /* end mark */
            q += 0x4000; COPY(q, c);
        }
        if (tail) LIT(tail);
        st = (int)tail;
    }
}

/* mode 'b','d','e'; stops at the end code or when max bytes are written; returns the bytes written, -1 on bad data */
API long nrv(int mode, const u8 *s, long n, u8 *d, long max)
{
    long p = 0, o = 0; unsigned bb = 0, off, len, last = 1; int bad = 0;
#define BY() (p < n ? s[p++] : (bad = 1, 0u))
#define BIT() (bb = (bb & 0x7f) ? bb * 2 : BY() * 2 + 1, (bb >> 8) & 1)
    for (;;) {
        while (o < max && BIT()) { if (bad) return -1; d[o++] = (u8)BY(); }
        if (bad) return -1;
        if (o == max) return o;
        off = 1;
        if (mode == 'b') do { off = off * 2 + BIT(); if (bad || off > 0x1000000) return -1; } while (!BIT());
        else for (;;) { off = off * 2 + BIT(); if (bad || off > 0x1000000) return -1; if (BIT()) break; off = (off - 1) * 2 + BIT(); }
        if (off == 2) { off = last; len = mode == 'b' ? 0 : BIT(); }
        else {
            off = (off - 3) * 256 + BY(); if (off == 0xffffffffu) return o;
            if (mode == 'b') len = 0; else { len = (off ^ 0xffffffffu) & 1; off >>= 1; }
            last = ++off;
        }
        if (mode == 'e') {
            if (len) len = 1 + BIT(); else if (BIT()) len = 3 + BIT();
            else { len = 1; do { len = len * 2 + BIT(); if (bad) return -1; } while (!BIT()); len += 3; }
        } else {
            if (mode == 'b') len = BIT();
            len = len * 2 + BIT();
            if (!len) { len = 1; do { len = len * 2 + BIT(); if (bad) return -1; } while (!BIT()); len += 2; }
        }
        len += off > (mode == 'b' ? 0xd00u : 0x500u); len++;
        if (bad || off > (unsigned long)o || o + (long)len > max) return -1;
        while (len--) { d[o] = d[o - off]; o++; }
    }
}
