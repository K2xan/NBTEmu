/* TX4966 graphics accelerator, 0xFF1FC000: runs command lists of 64-bit words from memory.
 *   0101 rrrr vvvvvvvv  write drawing register rrrr      0102 ....  wait for display sync     0103 ... nn  user interrupt
 *   01ff ....           end of list                      11xx ....  blit (odd = blend)         31xx ....    rotate
 * +00 control (1 reset, 2 enable)  +08 list address (starts)  +18 status (8 list done, 4 error)  +20 cause  +28 irq mask */
#define GA 0xff1fc000u
static u32 gr[32]; static int opt_g; static u64 ga_ops[256];
static u8 *gmem(u32 a) { return host(a & 0x1fffffff); }
static void ga_irq(void) { irq(17, reg(GA + 0x20)->v & reg(GA + 0x28)->v); }
static void ga_op(u32 op, u32 fl);
static void ga_run(u32 a) {
    int n; u64 c; u8 *h;
    if (opt_g) fprintf(stderr, "[%llu] GA list %08x\n", (unsigned long long)icount, a);
    for (n = 0; n < 200000; n++, a += 8) {
        if (!(h = gmem(a))) break; memcpy(&c, h, 8); u32 op = c >> 48;
        if (op == 0x1ff) { reg(GA + 0x18)->v |= 8; reg(GA + 0x20)->v |= 8; ga_irq(); return; }
        if (op == 0x101) { gr[(c >> 32) & 31] = (u32)c; continue; }
        if (op == 0x102) continue;
        if (op == 0x103) { reg(GA + 0x20)->v |= 0x100u << (c & 31); continue; }
        if (op == 0x104) continue;                                                              /* vGA_ConfigureGDC0 */
        if ((op >> 8) == 0x11 || (op >> 8) == 0x31) {
            if (opt_g) { int i; fprintf(stderr, "[%llu] GA op %04x %08x :", (unsigned long long)icount, op, (u32)c); for (i = 1; i < 0x1d; i++) if (gr[i]) fprintf(stderr, " %x=%x", i, gr[i]); fprintf(stderr, "\n"); }
            ga_op(op, (u32)c); continue; }
        { static int k; if (k++ < 40) fprintf(stderr, "[%llu] GA unknown %016llx at %08x\n", (unsigned long long)icount, (unsigned long long)c, a); }
    }
    fprintf(stderr, "[%llu] GA list without end\n", (unsigned long long)icount); reg(GA + 0x18)->v |= 4; reg(GA + 0x20)->v |= 4; ga_irq();
}
/* Pixels in 32-bit surfaces are 0xRRGGBBAA, in 16-bit surfaces RGB565.
 * Blits: 4/5 target address/stride, 6/7 width/height (copies: 1/2), 9/a source address/stride, 11 fill value.
 * Rotation: 5 = height<<16|stride, 1/2 clip corners, c d / f e = matrix (16.16), 10-13 = corner points (1/16 pixel). */
static inline u32 g_over(u32 d, u32 s, u32 a) {                                       /* s over d, a = extra alpha */
    u32 al = (s & 255) * a / 255, k, o; int i; if (!al) return d; if (al == 255) return s; k = 255 - al; o = al + (d & 255) * k / 255;
    for (i = 8; i < 32; i += 8) o |= (((s >> i & 255) * al + (d >> i & 255) * k + 127) / 255) << i; return o;
}
static inline u32 g_6666(u32 v) { u32 o = 0; int i; for (i = 0; i < 4; i++) { u32 c = v >> (6 * i) & 63; o |= (c << 2 | c >> 4) << (8 * i); } return o; }
static inline u32 g_565(u32 v) { u32 r_ = v >> 11 & 31, g = v >> 5 & 63, b = v & 31; return (r_ << 3 | r_ >> 2) << 24 | (g << 2 | g >> 4) << 16 | (b << 3 | b >> 2) << 8 | 255; }
static u32 g_get(u8 *p, int bpp) { u32 v = 0; memcpy(&v, p, bpp); return v; }
/* Operation word of a blend: bits 10 9 8 = leave R G B alone, 7 = leave alpha alone, 6 = raster operation (register 15) instead of
 * blending.  761 = "copy only the alpha": how the cluster fades lanes and lists out with a mask picture. */
static u32 g_blend(u32 d, u32 s, u32 a, u32 fl) {
    u32 o = s, keep = (fl >> 8 & 7 ? 0xffffff00u : 0) | (fl >> 7 & 1 ? 255 : 0);
    if (fl >> 6 & 1) switch (gr[0x15] & 15) { case 14: o = s | d; break; case 6: o = s ^ d; break; case 8: o = s & d; break; } else o = g_over(d, s, a);
    return (o & ~keep) | (d & keep);
}
static void ga_rle(u32 op, u32 fl) {
    int bpp = op == 8 ? 1 : op == 0xa || op == 0xb ? 2 : op == 0xc || op == 0xd ? 4 : 3, blend = op & 1, W = gr[6], H = gr[7], x = 0, y = 0, k = 0, rep = 0, dst = bpp == 2 ? 2 : bpp == 1 ? 1 : 4;
    u8 *s = gmem(gr[9]), *e = s < ram + RAMSZ && s >= ram ? ram + RAMSZ : win + WINSZ, *D = gmem(gr[4]); u32 v = 0; if (!s || !D) return;
    if (op == 5) blend = 1;
    while (y < H && s < e - 8) {
        if (!k) { rep = *s & 0x80; k = *s++ & 0x7f; if (!k) continue; if (rep) { v = g_get(s, bpp); s += bpp; } }
        if (!rep) { v = g_get(s, bpp); s += bpp; } k--;
        u8 *d = D + ((size_t)y * gr[5] + x) * dst; {
            if (bpp == 3 || bpp == 4) { u32 c = bpp == 4 ? v : op >= 0xe ? g_6666(v) : (v << 8 | 255), q; if (blend) { memcpy(&q, d, 4); c = g_blend(q, c, 255, fl); } memcpy(d, &c, 4); } else memcpy(d, &v, dst); }
        if (++x == W) { x = 0; y++; }
    }
}
static void ga_copy(u32 op, u32 fl) {
    int sb = op < 2 ? 1 : op < 4 ? 2 : 4, W = gr[1] & 0xfff, H = gr[2] & 0xfff, x, y; u8 *S = gmem(gr[9]), *D = gmem(gr[4]); u32 end = (gr[4] & 0x1fffffff) + (gr[5] * (H ? H - 1 : 0) + W) * sb; if (!S || !D || !host(end)) return;
    for (y = 0; y < H; y++) { u8 *s = S + (size_t)y * gr[0xa] * sb, *d = D + (size_t)y * gr[5] * sb; if (!(op & 1) || sb != 4) { memmove(d, s, W * sb); continue; } for (x = 0; x < W; x++) { u32 a, b; memcpy(&a, d + 4 * x, 4); memcpy(&b, s + 4 * x, 4); a = g_blend(a, b, 255, fl); memcpy(d + 4 * x, &a, 4); } }
}
static void ga_fill(u32 op, u32 fl) {
    int sb = op < 0x12 ? 1 : op < 0x14 ? 2 : 4, W = gr[6], H = gr[7], x, y; u32 v = gr[op < 0x12 ? 0x13 : op < 0x14 ? 0x12 : 0x11]; u8 *D = gmem(gr[4]); if (!D || (gr[4] & 0x1fffffff) + (gr[5] * (H ? H - 1 : 0) + W) * sb > 0x1b000000u) return;
    for (y = 0; y < H; y++) { u8 *d = D + (size_t)y * gr[5] * sb; for (x = 0; x < W; x++) { u32 q = v; if (op == 0x17) { memcpy(&q, d + 4 * x, 4); q = g_blend(q, v, 255, fl); } memcpy(d + sb * x, &q, sb); } }
}
static double g22(u32 v) { return ((s32)(v << 10) >> 10) / 65536.0; }
static double g15(u32 v) { v &= 0x7fff; return (v >= 0x7000 ? (int)v - 0x8000 : (int)v) / 16.0; }          /* mostly positive: x goes past 1024 */
static void ga_rotate(int blend) {
    double px[4], py[4], c = g22(gr[0xc]), d = g22(gr[0xd]), f = g22(gr[0xf]), e = g22(gr[0xe]), u0 = 1e9, v0 = 1e9, u1 = -1e9, v1 = -1e9, lx = 1e9, hx = -1e9, ly = 1e9, hy = -1e9; int i, x, y, st = gr[5] & 0xfff, sp = gr[0xa] & 0xfff;
    for (i = 0; i < 4; i++) { px[i] = g15(gr[0x10 + i] >> 16); py[i] = g15(gr[0x10 + i]); double u = c * px[i] + d * py[i], v = f * px[i] + e * py[i];
        if (u < u0) u0 = u; if (u > u1) u1 = u; if (v < v0) v0 = v; if (v > v1) v1 = v; if (px[i] < lx) lx = px[i]; if (px[i] > hx) hx = px[i]; if (py[i] < ly) ly = py[i]; if (py[i] > hy) hy = py[i]; }
    int cx0 = gr[1] >> 16 & 0xfff, cy0 = gr[1] & 0xfff, cx1 = gr[2] >> 16 & 0xfff, cy1 = gr[2] & 0xfff, w = (int)(u1 - u0 + 0.5), h = (int)(v1 - v0 + 0.5); u32 S = gr[9] & 0x1fffffff, D = gr[4] & 0x1fffffff;
    if (lx < cx0) lx = cx0; if (ly < cy0) ly = cy0; if (hx > cx1 + 1) hx = cx1 + 1; if (hy > cy1 + 1) hy = cy1 + 1;
    for (y = (int)ly; y < hy; y++) for (x = (int)lx; x < hx; x++) {
        double u = c * (x + 0.5) + d * (y + 0.5) - u0 - 0.5, v = f * (x + 0.5) + e * (y + 0.5) - v0 - 0.5; if (u < -0.56 || v < -0.56 || u >= w - 0.44 || v >= h - 0.44) continue;
        int ui = (int)floor(u), vi = (int)floor(v), k; double fu = u - ui, fv = v - vi, ac[4] = { 0, 0, 0, 0 }; u8 *q = host(D + 4 * (y * st + x)); u32 dp; if (!q) return;
        for (k = 0; k < 4; k++) { int uu = ui + (k & 1), vv = vi + (k >> 1); double wt = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv); u32 s; if (uu < 0) uu = 0; if (vv < 0) vv = 0; u8 *sq = host(S + 4 * (vv * sp + uu)); if (!sq) continue; memcpy(&s, sq, 4); double a = (s & 255) * wt; ac[0] += a; ac[1] += (s >> 8 & 255) * a; ac[2] += (s >> 16 & 255) * a; ac[3] += (s >> 24) * a; }
        u32 s = (u32)(ac[0] + 0.5); if (s > 255) s = 255; if (ac[0] > 0) for (k = 1; k < 4; k++) { u32 cc = (u32)(ac[k] / ac[0] + 0.5); s |= (cc > 255 ? 255 : cc) << (8 * k); }
        memcpy(&dp, q, 4); dp = blend ? g_over(dp, s, 255) : s; memcpy(q, &dp, 4); }
}
static void ga_op(u32 op, u32 fl) {
    static u8 seen[512]; int k = op & 255; ga_ops[k]++;
    if (op >> 8 == 0x31) { ga_rotate(!(op & 1)); return; }
    if (k < 5 || k == 7) ga_copy(k, fl); else if (k < 0x10) ga_rle(k, fl); else if (k < 0x18) ga_fill(k, fl);
    if (k != 0xe && k != 0xf && k != 0x14 && k != 4 && !seen[k]++) fprintf(stderr, "[%llu] GA first use of op %04x flags %x\n", (unsigned long long)icount, op, fl);
}
