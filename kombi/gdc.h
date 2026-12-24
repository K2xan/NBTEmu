/* Timers and display controllers.  One instruction = 1/240 MHz, the internal bus runs at 30 MHz (8 instructions).
 *   0xFF1FCD80  auxiliary clock: bit 31 on, low 24 bits period -> source 5
 *   0xFF1FCA00 + 40*k (k 0..5)  +00 control (8 = run)  +08 prescaler  +18 compare  +38 count -> source 21 + 2k
 *   0xFF1F0000 (GDC0, instrument cluster) and 0xFF0F0000 (GDC1, head-up display): five blended layers; +140 bit 6 = display sync */
static u64 ev_aux, ev_tmr[6], tmr_t0[6], ev_vs[2] = { 4000000, 4100000 }, ev_next; static int frames[2]; static u8 pulse[192];
static void irq_pulse(int n) { irq(n, 1); pulse[n] = 1; }
static u64 tmr_div(int k) { u32 c = reg(0xff1fca08 + 0x40 * k)->v; int s = c & 7; return 8ull << (c & 8 ? (s ? s - 1 : 0) : s); }
static u64 tmr_per(int k) { return tmr_div(k) * (u64)((reg(0xff1fca18 + 0x40 * k)->v & 0xffffff) ? (reg(0xff1fca18 + 0x40 * k)->v & 0xffffff) : 0x1000000); }
static void sched(u64 t) { if (t && (!ev_next || t < ev_next)) ev_next = t; }
static void events(void) {
    int k; ev_next = 0; u32 a = reg(0xff1fcd80)->v;
    if (a >> 31) { u64 p = 8ull * (a & 0xffffff); if (!p) p = 8; if (!ev_aux) ev_aux = icount + p; if (icount >= ev_aux) { irq_pulse(5); ev_aux += p; if (ev_aux < icount) ev_aux = icount + p; } sched(ev_aux); } else ev_aux = 0;
    for (k = 0; k < 6; k++) if (ev_tmr[k]) { if (icount >= ev_tmr[k]) { irq_pulse(21 + 2 * k); tmr_t0[k] = ev_tmr[k]; ev_tmr[k] += tmr_per(k); if (ev_tmr[k] < icount) ev_tmr[k] = icount + tmr_per(k); } sched(ev_tmr[k]); }
    for (k = 0; k < 2; k++) { if (icount >= ev_vs[k]) { struct reg *g = reg((k ? 0xff0f0140 : 0xff1f0140)); frames[k]++; ev_vs[k] += 4000000; g->v |= 0x40; if (g->v & 4) irq(k ? 122 : 15, 1); } sched(ev_vs[k]); }
}
static void tmr_write(int k, u32 off, u32 v) { if (off == 0) { if (v & 8) { if (!ev_tmr[k]) { tmr_t0[k] = icount; ev_tmr[k] = icount + tmr_per(k); } } else ev_tmr[k] = 0; } else if ((off == 0x18 || off == 8) && ev_tmr[k]) { tmr_t0[k] = icount; ev_tmr[k] = icount + tmr_per(k); } ev_next = icount; }
static u32 tmr_count(int k) { return ev_tmr[k] ? (u32)((icount - tmr_t0[k]) / tmr_div(k)) : reg(0xff1fca38 + 0x40 * k)->v; }

/* picture of one display as 0xAARRGGBB */
static u32 gdc_px(u32 p) { return p >> 8 | p << 24; }                                /* memory holds 0xRRGGBBAA */
static void gdc_frame(int d, u32 *out, int W, int H) {
    static const u16 st[5] = { 0x10, 0x30, 0x48, 0x58, 0x230 }; u32 b = d ? 0xff0f0000 : 0xff1f0000; int l, x, y;
    u32 org = reg(b + 0x90)->v, en = reg(b)->v >> 24 | (reg(b + 4)->v & 1) << 8; for (x = 0; x < W * H; x++) out[x] = 0xff000000;
    for (l = 0; l < 5; l++) { if (!(en >> (2 * l) & 1)) continue;
        u32 pos = reg(b + 0x90 + 8 * l)->v, sz = reg(b + 0xb8 + 8 * l)->v, mw = reg(b + 0x68 + 8 * l)->v & 0x1fff, pg = 0;
        if (reg(b)->v >> (15) & 1) pg = 0; u32 a = reg(b + st[l] + pg)->v & 0x1fffffff; int x0 = (int)(pos >> 16) - (int)(org >> 16), y0 = (int)(pos & 0xffff) - (int)(org & 0xffff), w = sz >> 16, h = sz & 0xffff;
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) { int X = x + x0, Y = y + y0; u32 p, q; u8 *s; if (X < 0 || Y < 0 || X >= W || Y >= H || !(s = host(a + 4 * (y * mw + x)))) continue; memcpy(&p, s, 4); p = gdc_px(p);
            u32 al = p >> 24; if (!l && al == 255) { out[Y * W + X] = p; continue; }                       /* the lowest layer lies on black, with its own alpha */
            q = out[Y * W + X]; u32 o = 0xff000000; int i; for (i = 0; i < 24; i += 8) o |= (((p >> i & 255) * al + (q >> i & 255) * (255 - al)) / 255) << i; out[Y * W + X] = o; } }
}
static void gdc_ppm(int d, const char *fn) { int W = d ? 480 : 1280, H = d ? 240 : 480, i; u32 *o = malloc(4 * W * H); FILE *f = fopen(fn, "wb"); if (!f) return; gdc_frame(d, o, W, H); fprintf(f, "P6 %d %d 255\n", W, H); for (i = 0; i < W * H; i++) { fputc(o[i] >> 16 & 255, f); fputc(o[i] >> 8 & 255, f); fputc(o[i] & 255, f); } fclose(f); free(o); }

/* DMA unit 0xFF1FD000 + 200*unit + 40*channel: +08 source  +10 destination  +18 bytes  +30 control (bit 8 = go) -> source 34 + 4*unit + channel */
static void dma_go(u32 ch) {
    u32 b = ch & ~0x3fu, s = reg(b + 8)->v, d = reg(b + 0x10)->v, n = reg(b + 0x18)->v & 0x3ffffff; struct reg *g = reg(b + 0x30); u8 *S = host(s), *D = host(d);
    if (S && D && host(s + n - 1) && d + n <= RAMSZ) memmove(D, S, n); else fprintf(stderr, "[%llu] DMA %08x -> %08x (%x) not possible\n", (unsigned long long)icount, s, d, n);
    g->v &= ~0x100u; irq_pulse(34 + ((b >> 9) & 1) * 4 + ((b >> 6) & 3));
}
