/* NRV2B/2D/2E stream decompressor (byte-wise bit buffer) used for the flash segments of BMW .bin/.xml packages.
 * nrv <b|d|e> <in> <start> <end+1> <maxout> <out>   prints the number of bytes written and consumed */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char *s; static size_t p, n; static unsigned bb; static int bad;
static unsigned by(void) { if (p >= n) { bad = 1; return 0; } return s[p++]; }
static unsigned bit(void) { bb = (bb & 0x7f) ? bb * 2 : by() * 2 + 1; return (bb >> 8) & 1; }
int main(int c, char **v) {
    size_t a, e, max, o = 0; unsigned char *d; FILE *f; unsigned off, len, last = 1; char m;
    if (c < 7) return 2;
    m = v[1][0]; a = strtoul(v[3], 0, 0); e = strtoul(v[4], 0, 0); max = strtoul(v[5], 0, 0);
    f = fopen(v[2], "rb"); n = e - a; s = malloc(n); d = malloc(max + 1); if (!f) return 2;
    fseek(f, a, SEEK_SET); n = fread(s, 1, n, f); fclose(f);
    for (;;) {
        while (o < max && bit()) { if (bad) goto out; d[o++] = by(); }
        if (o == max) goto out;                            /* BMW streams end when the segment is full (no end code) */
        if (bad) goto out;
        off = 1;
        if (m == 'b') { do { off = off * 2 + bit(); if (bad || off > 0x1000000) { bad = 1; goto out; } } while (!bit()); }
        else for (;;) { off = off * 2 + bit(); if (bad || off > 0x1000000) { bad = 1; goto out; } if (bit()) break; off = (off - 1) * 2 + bit(); }
        if (off == 2) { off = last; len = m == 'b' ? 0 : bit(); }
        else { off = (off - 3) * 256 + by(); if (off == 0xffffffffu) break; if (m == 'b') len = 0; else { len = (off ^ 0xffffffffu) & 1; off >>= 1; } last = ++off; }
        if (m == 'e') {
            if (len) len = 1 + bit(); else if (bit()) len = 3 + bit();
            else { len = 1; do { len = len * 2 + bit(); if (bad) goto out; } while (!bit()); len += 3; }
        } else { if (m == 'b') len = bit(); len = len * 2 + bit(); if (!len) { len = 1; do { len = len * 2 + bit(); if (bad) goto out; } while (!bit()); len += 2; } }
        len += off > (m == 'b' ? 0xd00u : 0x500u); len++;
        if (off > o || o + len > max) { bad = 1; goto out; }
        while (len--) { d[o] = d[o - off]; o++; }
    }
out:
    f = fopen(v[6], "wb"); fwrite(d, 1, o, f); fclose(f);
    printf("%s out=%zu used=%zu/%zu\n", bad ? "BAD" : "OK", o, p, n); return bad;
}
