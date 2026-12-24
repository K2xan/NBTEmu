/* kombi-emu: emulator for the graphics processor of the BMW L6 "FPK" instrument cluster (6WB): Toshiba TX4966, a
 * little-endian 64-bit TX49 MIPS core running VxWorks 5.5.1.  Interpreter + memory map + device hooks.
 *
 *   kombi-emu [-n Minstr] [-t] [-m] [-b addr] [-d addr:len:file] addr=image ...
 *     -n   stop after so many million instructions      -m   log every device register access (default: first per address)
 *     -L   live mode on this port (live.h)                -w   folder with the web page        -S  signal script (ipc.h)   -Y  layout file (ipc.h)
 *     -b   trace the calls that reach addr (repeatable)  -d   dump memory to a file at the end
 * Firmware images come from the user's own psdzdata (tools/kombi/unpack.py); nothing of them is contained here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <signal.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

/* ---- machine state ---- */
#define RAMSZ (128u << 20)
#define ROMBASE 0x1C000000u
#define ROMSZ (64u << 20)
static u8 *ram, *rom;
static u64 r[32], hi, lo, f[32]; static u32 pc, npc, fcr31, cp0[32]; static u64 icount; static int inslot; static u32 curpc;
static int llbit, opt_m; static u64 limit = 200000000ull;
enum { INDEX, RANDOM, ELO0, ELO1, CTX, PMASK, WIRED, BADV = 8, COUNT, EHI, COMPARE, SR, CAUSE, EPC, PRID, CONFIG };
static struct { u32 mask, hi, lo0, lo1; } tlb[64];
static u8 bpmap[RAMSZ / 4 / 8]; static struct sym { u32 a; char *n; } *syms; static int nsyms;
static const char *symname(u32 a, char *b) { int lo = 0, hi = nsyms - 1; while (lo < hi) { int m = (lo + hi + 1) / 2; if (syms[m].a <= a) lo = m; else hi = m - 1; }
    if (nsyms && syms[lo].a <= a && a - syms[lo].a < 0x8000) sprintf(b, a == syms[lo].a ? "%s" : "%s+%x", syms[lo].n, a - syms[lo].a); else sprintf(b, "%08x", a); return b; }
static u32 symaddr(const char *n) { int i; for (i = 0; i < nsyms; i++) if (!strcmp(syms[i].n, n)) return syms[i].a; return strtoul(n, 0, 16); }

/* ---- device registers: plain storage plus a log of first use; models are added in dev_read/dev_write ---- */
#define NREG 65536
static struct reg { u32 a, v; u32 rd, wr; } regs[NREG];
static struct reg *reg(u32 a) { u32 h = (a * 2654435761u) >> 16; while (regs[h].a && regs[h].a != a) h = (h + 1) % NREG; regs[h].a = a; return &regs[h]; }
/* interrupt controller 0xFF1FD400: one byte per source at (n/4)*8 + n%4 (low 3 bits level, 0 = off; 0x40 edge), current
 * request at 0xD500 = n<<2 | level; the CPU sees it on IP2.  VxWorks inum = n + 72. */
static u8 irqline[192]; static int irqcnt;
static void irq(int n, int on) { on = !!on; irqcnt += on - irqline[n]; irqline[n] = on; }
static int irq_cur(void) { int i, best = 0, b = 0, left = irqcnt; for (i = 1; i < 192 && left > 0; i++) if (irqline[i]) { left--; int l = reg(0xff1fd400 + i / 4 * 8)->v >> (8 * (i % 4)) & 7; if (l > best) { best = l; b = i << 2 | (l & 3); } } return b; }
/* serial ports 0xFF1FE900 / EA00: +8 interrupt enable (2000 tx, 1000 rx), +10 status (100 tx empty, 80 rx), +38 tx, +40 rx */
static void sio_irq(int n) { u32 b = 0xff1fe900 + 0x100 * n; irq(n ? 63 : 60, reg(b + 8)->v & 0x2000); }
static void sio_out(int n, u8 c) { static char l[2][300]; static int k[2]; if (c == '\r') return; if (c != '\n') l[n][k[n]++] = c; if (c == '\n' || k[n] > 290) { l[n][k[n]] = 0; fprintf(stderr, "[%llu] CONSOLE%d| %s\n", (unsigned long long)icount, n, l[n]); k[n] = 0; } }
static int vdirty = 1;                                             /* something drew: compose a new picture */

#define SCRSZ 0x11000
static u8 scratch[SCRSZ], *win;                                    /* win: pixel format windows of the memory controller, 0x10000000-0x1AFFFFFF */
#define WINSZ 0x0b000000u
static inline u8 *host(u32 pa) { if (pa < RAMSZ) return ram + pa; if (pa - ROMBASE < ROMSZ) return rom + (pa - ROMBASE); if (pa - 0x10000000u < WINSZ) return win + (pa - 0x10000000u); if (pa - 0x1b000000u < SCRSZ) return scratch + (pa - 0x1b000000u); return NULL; }
#include "ga.h"
#include "gdc.h"
static u32 dev_read(u32 a, int n) {
    struct reg *g = reg(a & ~3u); u32 v;
    switch (a & ~3u) {
    case 0xff1fd500: g->v = irq_cur(); if (g->v && pulse[g->v >> 2]) { irq(g->v >> 2, 0); pulse[g->v >> 2] = 0; } break;
    case 0xff1fca38: case 0xff1fca78: case 0xff1fcab8: case 0xff1fcaf8: case 0xff1fcb38: case 0xff1fcb78: g->v = tmr_count((a - 0xff1fca00) >> 6); break;
    case 0xff1fe910: case 0xff1fea10: g->v = 0x100; break;
    case 0xff1ff438: { static u32 f; u8 *q = host(((u32)r[29] + 32) & 0x1fffffff); u32 ra = 0; if (!f) f = symaddr("sysSupportedHUDTypeGet"); if (q) memcpy(&ra, q, 4); if (ra - f >= 0x80) g->v |= 0x200; break; }
        /* board option "head-up display fitted": yes for the HUD settings of iDrive (sysGetHUDoption called by HudTerminal), no for the driver of the
         * HUD unit (called by sysSupportedHUDTypeGet), which would wait for that unit and keep the picture dark; ipc.h answers in its place */
    case 0xff006078: g->v |= 0x1000; break;                                /* MEP firmware running */
    case 0xff1fdc58: g->v = reg(0xff1fdc50)->v & 0xc0; break;                /* CAN: config/sleep request -> acknowledged */
    }
    v = g->v >> (8 * (a & 3));
    if (!g->rd++ || opt_m) fprintf(stderr, "[%llu] R%d %08x -> %08x pc %08x ra %08x\n", (unsigned long long)icount, n * 8, a, v, curpc, (u32)r[31]);
    return v;
}
static void dev_write(u32 a, u32 v, int n) {
    struct reg *g = reg(a & ~3u); int s = 8 * (a & 3); u32 m = n >= 4 ? 0xffffffffu : ((1u << (8 * n)) - 1) << s;
    if (!g->wr++ || opt_m) fprintf(stderr, "[%llu] W%d %08x <- %08x pc %08x ra %08x\n", (unsigned long long)icount, n * 8, a, v, curpc, (u32)r[31]);
    u32 old = g->v; g->v = (g->v & ~m) | ((v << s) & m);
    if ((a & 0xffeff000u) == 0xff0f0000u) vdirty = 1;
    if (a - 0xff1fd000u < 0x400 && (a & 0x3c) == 0x30 && (g->v & 0x100)) dma_go(a);
    if (a - 0xff1fca00u < 0x180) tmr_write((a - 0xff1fca00u) >> 6, a & 0x3c, g->v);
    switch (a & ~3u) {
    case 0xff1fcd80: ev_aux = 0; ev_next = icount; break;
    case 0xff1f0140: case 0xff0f0140: if ((v << s) & 0x40) { g->v &= ~0x40u; irq((a & ~3u) == 0xff1f0140 ? 15 : 122, 0); } else g->v = (g->v & ~0x40u) | (old & 0x40); break;
    case 0xff1fe908: sio_irq(0); break; case 0xff1fea08: sio_irq(1); break;
    case GA: if (g->v & 1) { reg(GA + 0x18)->v = 8; reg(GA + 0x20)->v = 0; ga_irq(); g->v &= ~1u; } break;
    case GA + 8: reg(GA + 0x18)->v = 0; ga_run(g->v); vdirty = 1; break;
    case GA + 0x20: g->v = old & ~(v << s); ga_irq(); break; case GA + 0x28: ga_irq(); break;
    case 0xff1fe938: sio_out(0, v); break; case 0xff1fea38: sio_out(1, v); break;
    }
}

/* ---- exceptions ---- */
static void exc(int code, u32 vec) {
    if (!(cp0[SR] & 2)) { cp0[EPC] = inslot ? curpc - 4 : curpc; cp0[CAUSE] = (cp0[CAUSE] & ~0x80000000u) | (inslot ? 0x80000000u : 0); } else vec = 0x180;
    cp0[CAUSE] = (cp0[CAUSE] & ~0x7cu) | code << 2; cp0[SR] |= 2;
    npc = ((cp0[SR] & 0x400000) ? 0xBFC00200u : 0x80000000u) + vec; pc = npc; npc += 4; inslot = 0;
}
static int faulted;
static void fault(int code, u32 a, u32 vec) {
    static int cnt; if (cnt++ < 40) fprintf(stderr, "[%llu] fault %d addr %08x pc %08x ra %08x sp %08x\n", (unsigned long long)icount, code, a, curpc, (u32)r[31], (u32)r[29]);
    cp0[BADV] = a; cp0[EHI] = (cp0[EHI] & 0xff) | (a & 0xffffe000u); cp0[CTX] = (cp0[CTX] & 0xff800000u) | ((a >> 9) & 0x7ffff0); faulted = 1; exc(code, vec);
}
/* virtual -> physical; returns 0 on fault */
static int xlat(u32 a, int wr, u32 *pa) {
    if (a >= 0x80000000u && a < 0xC0000000u) { *pa = a & 0x1fffffff; return 1; }
    if (a >= 0xFF000000u) { *pa = a; return 1; }           /* TX49 internal registers (uncached, unmapped) */
    int i; for (i = 0; i < 64; i++) {
        u32 m = tlb[i].mask | 0x1fff;
        if ((a & ~m) == (tlb[i].hi & ~m) && ((tlb[i].lo0 & tlb[i].lo1 & 1) || (tlb[i].hi & 0xff) == (cp0[EHI] & 0xff))) {
            u32 odd = a & ((m + 1) >> 1), l = odd ? tlb[i].lo1 : tlb[i].lo0;
            if (!(l & 2)) { fault(wr ? 3 : 2, a, 0x180); return 0; } if (wr && !(l & 4)) { fault(1, a, 0x180); return 0; }
            *pa = ((l >> 6) << 12) | (a & (m >> 1)); return 1;
        }
    }
    fault(wr ? 3 : 2, a, 0); return 0;
}
/* NOR flash, AMD command set, 16 bit wide, 128 KB sectors */
static void flash_write(u32 o, u16 v) {
    static int st; u32 c = o & 0xffe;
    if (st == 3) { *(u16 *)(rom + o) &= v; st = 0; return; }
    if (st == 6 && v == 0x30) { memset(rom + (o & ~0x1ffffu), 0xff, 0x20000); fprintf(stderr, "[%llu] flash erase %08x\n", (unsigned long long)icount, o & ~0x1ffffu); st = 0; return; }
    if (v == 0xf0 || v == 0xf0f0) st = 0; else if (v == 0xaa && c == 0xaaa) st = st == 4 ? 5 : 1; else if (v == 0x55 && c == 0x554) st = st == 5 ? 6 : 2;
    else if (st == 2 && v == 0xa0) st = 3; else if (st == 2 && v == 0x80) st = 4;
    else { static int k; if (k++ < 20) fprintf(stderr, "[%llu] flash command %04x at %08x state %d pc %08x\n", (unsigned long long)icount, v, o, st, curpc); st = 0; }
}
static u64 load(u32 a, int n) {
    u32 pa; u8 *h; u64 v = 0; if (a & (n - 1)) { fault(4, a, 0x180); return 0; }
    if (!xlat(a, 0, &pa)) return 0;
    if ((h = host(pa))) { memcpy(&v, h, n); return v; }
    if (n == 8) { v = dev_read(pa, 4); return v | (u64)dev_read(pa + 4, 4) << 32; }
    return dev_read(pa, n) & (n == 4 ? 0xffffffffu : (1u << (8 * n)) - 1);
}
static void store(u32 a, u64 v, int n) {
    u32 pa; if (a & (n - 1)) { fault(5, a, 0x180); return; }
    if (!xlat(a, 1, &pa)) return;
    if (pa < RAMSZ) { memcpy(ram + pa, &v, n); return; }
    if (pa - 0x10000000u < WINSZ) { memcpy(win + (pa - 0x10000000u), &v, n); vdirty = 1; return; }
    if (pa - ROMBASE < ROMSZ) { if (n == 2) flash_write(pa - ROMBASE, (u16)v); return; }
    if (n == 8) { dev_write(pa, (u32)v, 4); dev_write(pa + 4, (u32)(v >> 32), 4); } else dev_write(pa, (u32)v, n);
}

/* ---- FPU register access (Status.FR selects 16 pairs or 32 registers) ---- */
#define FR (cp0[SR] & 0x4000000)
static u32 gs(int n) { return FR ? (u32)f[n] : n & 1 ? (u32)(f[n & ~1] >> 32) : (u32)f[n]; }
static void ss(int n, u32 v) { if (FR || !(n & 1)) f[n] = (f[n] & 0xffffffff00000000ull) | v; else f[n & ~1] = (f[n & ~1] & 0xffffffffull) | (u64)v << 32; }
static u64 gd(int n) { return f[FR ? n : n & ~1]; } static void sd(int n, u64 v) { f[FR ? n : n & ~1] = v; }
static float gf(int n) { u32 v = gs(n); float x; memcpy(&x, &v, 4); return x; } static void sf(int n, float x) { u32 v; memcpy(&v, &x, 4); ss(n, v); }
static double gdd(int n) { u64 v = gd(n); double x; memcpy(&x, &v, 8); return x; } static void sdd(int n, double x) { u64 v; memcpy(&v, &x, 8); sd(n, v); }
static double rnd(double x, int m) { switch (m & 3) { case 0: return nearbyint(x); case 1: return trunc(x); case 2: return ceil(x); default: return floor(x); } }
static s32 tow(double x) { return x != x || x >= 2147483648.0 || x < -2147483648.0 ? 0x7fffffff : (s32)x; }
static s64 tol_(double x) { return x != x || x >= 9223372036854775808.0 || x < -9223372036854775808.0 ? INT64_MAX : (s64)x; }

static void ri(u32 op) { static int c; if (c++ < 40) fprintf(stderr, "[%llu] reserved instruction %08x pc %08x ra %08x\n", (unsigned long long)icount, op, curpc, (u32)r[31]); exc(10, 0x180); }
#define SX(x) ((u64)(s64)(s32)(x))
static void branch(int c, u32 t, int likely) { if (c) { npc = t; inslot = 2; } else if (likely) { pc = npc; npc += 4; } else inslot = 2; }

static void cop1(u32 op) {
    int fmt = op >> 21 & 31, ft = op >> 16 & 31, fs = op >> 11 & 31, fd = op >> 6 & 31, fn = op & 63; s32 im = (s16)op;
    if (!(cp0[SR] & 0x20000000)) { cp0[CAUSE] = (cp0[CAUSE] & ~0x30000000u) | 0x10000000; exc(11, 0x180); return; }
    switch (fmt) {
    case 0: if (ft) r[ft] = SX(gs(fs)); return; case 1: if (ft) r[ft] = gd(fs); return;
    case 2: if (ft) r[ft] = SX(fs == 31 ? fcr31 : 0x2d00); return;
    case 4: ss(fs, (u32)r[ft]); return; case 5: sd(fs, r[ft]); return; case 6: if (fs == 31) fcr31 = (u32)r[ft]; return;
    case 8: { int cc = ft >> 2, b = cc ? 24 + cc : 23; branch((fcr31 >> b & 1) == (u32)(ft & 1), curpc + 4 + (im << 2), ft & 2); return; }
    }
    double a, b; if (fmt == 16) a = gf(fs), b = gf(ft); else if (fmt == 17) a = gdd(fs), b = gdd(ft); else if (fmt == 20) a = (s32)gs(fs), b = 0; else if (fmt == 21) a = (double)(s64)gd(fs), b = 0; else { ri(op); return; }
#define OUT(x) do { if (fmt == 16) sf(fd, (float)(x)); else sdd(fd, (x)); } while (0)
    if (fn >= 48) { int un = a != a || b != b, c = (un && (fn & 1)) || (!un && (fn & 2) && a == b) || (!un && (fn & 4) && a < b), cc = op >> 8 & 7, bit = cc ? 24 + cc : 23; fcr31 = (fcr31 & ~(1u << bit)) | (u32)c << bit; return; }
    switch (fn) {
    case 0: if (fmt == 16) sf(fd, gf(fs) + gf(ft)); else sdd(fd, a + b); return; case 1: if (fmt == 16) sf(fd, gf(fs) - gf(ft)); else sdd(fd, a - b); return;
    case 2: if (fmt == 16) sf(fd, gf(fs) * gf(ft)); else sdd(fd, a * b); return; case 3: if (fmt == 16) sf(fd, gf(fs) / gf(ft)); else sdd(fd, a / b); return;
    case 4: OUT(sqrt(a)); return; case 5: if (fmt == 16) ss(fd, gs(fs) & 0x7fffffff); else sd(fd, gd(fs) & INT64_MAX); return;
    case 6: if (fmt == 16) ss(fd, gs(fs)); else sd(fd, gd(fs)); return; case 7: if (fmt == 16) ss(fd, gs(fs) ^ 0x80000000u); else sd(fd, gd(fs) ^ (1ull << 63)); return;
    case 8: case 9: case 10: case 11: sd(fd, (u64)tol_(rnd(a, fn & 3))); return;
    case 12: case 13: case 14: case 15: ss(fd, (u32)tow(rnd(a, fn & 3))); return;
    case 17: if ((fcr31 >> ((ft >> 2) ? 24 + (ft >> 2) : 23) & 1) == (u32)(ft & 1)) { if (fmt == 16) ss(fd, gs(fs)); else sd(fd, gd(fs)); } return;
    case 18: if (!r[ft]) { if (fmt == 16) ss(fd, gs(fs)); else sd(fd, gd(fs)); } return; case 19: if (r[ft]) { if (fmt == 16) ss(fd, gs(fs)); else sd(fd, gd(fs)); } return;
    case 21: OUT(1.0 / a); return; case 22: OUT(1.0 / sqrt(a)); return;
    case 32: sf(fd, fmt == 21 ? (float)(s64)gd(fs) : (float)a); return; case 33: sdd(fd, a); return;
    case 36: ss(fd, (u32)tow(rnd(a, fcr31))); return; case 37: sd(fd, (u64)tol_(rnd(a, fcr31))); return;
    }
    ri(op);
}
static void cop0(u32 op) {
    int rs = op >> 21 & 31, rt = op >> 16 & 31, rd = op >> 11 & 31, i;
    if (rs == 0 || rs == 1) { u32 v = cp0[rd]; if (rd == RANDOM) v = (u32)(icount % 48); if (rt) r[rt] = SX(v); return; }
    if (rs == 4 || rs == 5) {
        u32 v = (u32)r[rt];
        if (rd == COMPARE) cp0[CAUSE] &= ~0x8000u; if (rd == CAUSE) { cp0[CAUSE] = (cp0[CAUSE] & ~0x300u) | (v & 0x300); return; }
        if (rd == PRID) return; cp0[rd] = v; return;
    }
    if (rs == 8) { branch(rt & 1, curpc + 4 + ((s32)(s16)op << 2), rt & 2); return; }                  /* bc0f/bc0t: write buffer empty = true */
    if (rs & 16) switch (op & 63) {
    case 1: i = cp0[INDEX] & 63; cp0[PMASK] = tlb[i].mask; cp0[EHI] = tlb[i].hi; cp0[ELO0] = tlb[i].lo0; cp0[ELO1] = tlb[i].lo1; return;
    case 2: case 6: i = (op & 63) == 2 ? (int)(cp0[INDEX] & 63) : (int)(icount % 48); tlb[i].mask = cp0[PMASK]; tlb[i].hi = cp0[EHI]; tlb[i].lo0 = cp0[ELO0]; tlb[i].lo1 = cp0[ELO1]; return;
    case 8: cp0[INDEX] = 0x80000000u; for (i = 0; i < 64; i++) if (((tlb[i].hi ^ cp0[EHI]) & ~(tlb[i].mask | 0x1fff)) == 0) { cp0[INDEX] = i; break; } return;
    case 24: if (cp0[SR] & 4) { pc = cp0[30]; cp0[SR] &= ~4u; } else { pc = cp0[EPC]; cp0[SR] &= ~2u; } npc = pc + 4; llbit = 0; inslot = 0; return;
    case 32: return;
    }
    ri(op);
}

static u64 mulhu64(u64 a, u64 b) { return (u64)((unsigned __int128)a * b >> 64); }
static void step(void) {
    u32 pa, op; u8 *h; int rs, rt, rd, sa; s64 im; u32 a; u64 v; s64 t;
    curpc = pc;
    if (pc >= 0x80000000u && pc < 0xC0000000u) pa = pc & 0x1fffffff; else if (!xlat(pc, 0, &pa)) { faulted = 0; return; }
    if ((pc & 3) || !(h = host(pa))) { static int c; if (c++ < 20) fprintf(stderr, "[%llu] bad pc %08x ra %08x\n", (unsigned long long)icount, pc, (u32)r[31]); fault(4, pc, 0x180); faulted = 0; if (c > 20) limit = icount; return; }
    memcpy(&op, h, 4); pc = npc; npc += 4; if (inslot) inslot--;
    rs = op >> 21 & 31; rt = op >> 16 & 31; rd = op >> 11 & 31; sa = op >> 6 & 31; im = (s16)op; a = (u32)(r[rs] + im);
    switch (op >> 26) {
    case 0: switch (op & 63) {
        case 0: r[rd] = SX((u32)r[rt] << sa); break; case 2: r[rd] = SX((u32)r[rt] >> sa); break; case 3: r[rd] = SX((s32)r[rt] >> sa); break;
        case 4: r[rd] = SX((u32)r[rt] << (r[rs] & 31)); break; case 6: r[rd] = SX((u32)r[rt] >> (r[rs] & 31)); break; case 7: r[rd] = SX((s32)r[rt] >> (r[rs] & 31)); break;
        case 1: { int cc = rt >> 2; if ((fcr31 >> (cc ? 24 + cc : 23) & 1) == (u32)(rt & 1)) r[rd] = r[rs]; break; }
        case 8: npc = (u32)r[rs]; inslot = 2; inslot = 1; break; case 9: a = (u32)r[rs]; r[rd] = SX(curpc + 8); npc = a; inslot = 1; break;
        case 10: if (!r[rt]) r[rd] = r[rs]; break; case 11: if (r[rt]) r[rd] = r[rs]; break;
        case 12: exc(8, 0x180); break; case 13: { static int c; if (c++ < 20) fprintf(stderr, "[%llu] break %08x pc %08x ra %08x\n", (unsigned long long)icount, op, curpc, (u32)r[31]); exc(9, 0x180); break; }
        case 14: case 15: break;
        case 16: r[rd] = hi; break; case 17: hi = r[rs]; break; case 18: r[rd] = lo; break; case 19: lo = r[rs]; break;
        case 20: r[rd] = r[rt] << (r[rs] & 63); break; case 22: r[rd] = r[rt] >> (r[rs] & 63); break; case 23: r[rd] = (u64)((s64)r[rt] >> (r[rs] & 63)); break;
        case 24: t = (s64)(s32)r[rs] * (s32)r[rt]; lo = SX(t); hi = SX(t >> 32); r[rd] = lo; break;            /* TX49: three-operand mult */
        case 25: v = (u64)(u32)r[rs] * (u32)r[rt]; lo = SX(v); hi = SX(v >> 32); r[rd] = lo; break;
        case 26: if ((s32)r[rt] == -1) { lo = SX(-(s64)(s32)r[rs]); hi = 0; } else if ((s32)r[rt]) { lo = SX((s32)r[rs] / (s32)r[rt]); hi = SX((s32)r[rs] % (s32)r[rt]); } break;
        case 27: if ((u32)r[rt]) { lo = SX((u32)r[rs] / (u32)r[rt]); hi = SX((u32)r[rs] % (u32)r[rt]); } break;
        case 28: { __int128 x = (__int128)(s64)r[rs] * (s64)r[rt]; lo = (u64)x; hi = (u64)(x >> 64); r[rd] = lo; break; }
        case 29: v = r[rs]; hi = mulhu64(v, r[rt]); lo = v * r[rt]; r[rd] = lo; break;
        case 30: if ((s64)r[rt] == -1) { lo = 0 - r[rs]; hi = 0; } else if (r[rt]) { t = (s64)r[rs]; lo = (u64)(t / (s64)r[rt]); hi = (u64)(t % (s64)r[rt]); } break;
        case 31: if (r[rt]) { lo = r[rs] / r[rt]; hi = r[rs] % r[rt]; } break;
        case 32: case 33: r[rd] = SX((u32)r[rs] + (u32)r[rt]); break; case 34: case 35: r[rd] = SX((u32)r[rs] - (u32)r[rt]); break;
        case 36: r[rd] = r[rs] & r[rt]; break; case 37: r[rd] = r[rs] | r[rt]; break; case 38: r[rd] = r[rs] ^ r[rt]; break; case 39: r[rd] = ~(r[rs] | r[rt]); break;
        case 42: r[rd] = (s64)r[rs] < (s64)r[rt]; break; case 43: r[rd] = r[rs] < r[rt]; break;
        case 44: case 45: r[rd] = r[rs] + r[rt]; break; case 46: case 47: r[rd] = r[rs] - r[rt]; break;
        case 48: if ((s64)r[rs] >= (s64)r[rt]) exc(13, 0x180); break; case 49: if (r[rs] >= r[rt]) exc(13, 0x180); break; case 50: if ((s64)r[rs] < (s64)r[rt]) exc(13, 0x180); break;
        case 51: if (r[rs] < r[rt]) exc(13, 0x180); break; case 52: if (r[rs] == r[rt]) exc(13, 0x180); break; case 54: if (r[rs] != r[rt]) exc(13, 0x180); break;
        case 56: r[rd] = r[rt] << sa; break; case 58: r[rd] = r[rt] >> sa; break; case 59: r[rd] = (u64)((s64)r[rt] >> sa); break;
        case 60: r[rd] = r[rt] << (sa + 32); break; case 62: r[rd] = r[rt] >> (sa + 32); break; case 63: r[rd] = (u64)((s64)r[rt] >> (sa + 32)); break;
        default: ri(op); }
        break;
    case 1: { int c = rt & 1 ? (s64)r[rs] >= 0 : (s64)r[rs] < 0;
        if ((rt & 0xc) == 8) { int q = rt & 7; if (q == 0 ? (s64)r[rs] >= im : q == 1 ? r[rs] >= (u64)im : q == 2 ? (s64)r[rs] < im : q == 3 ? r[rs] < (u64)im : q == 4 ? (s64)r[rs] == im : (s64)r[rs] != im) exc(13, 0x180); break; }
        if (rt & 16) r[31] = SX(curpc + 8);
        if (c) { npc = curpc + 4 + ((s32)im << 2); inslot = 1; } else if (rt & 2) { pc = npc; npc += 4; } else inslot = 1; break; }
    case 2: npc = (pc & 0xf0000000u) | (op & 0x3ffffff) << 2; inslot = 1; break;
    case 3: r[31] = SX(curpc + 8); npc = (pc & 0xf0000000u) | (op & 0x3ffffff) << 2; inslot = 1; break;
#define BR(c, l) if (c) { npc = curpc + 4 + ((s32)im << 2); inslot = 1; } else if (l) { pc = npc; npc += 4; } else inslot = 1; break
    case 4: BR(r[rs] == r[rt], 0); case 5: BR(r[rs] != r[rt], 0); case 6: BR((s64)r[rs] <= 0, 0); case 7: BR((s64)r[rs] > 0, 0);
    case 20: BR(r[rs] == r[rt], 1); case 21: BR(r[rs] != r[rt], 1); case 22: BR((s64)r[rs] <= 0, 1); case 23: BR((s64)r[rs] > 0, 1);
    case 8: case 9: r[rt] = SX((u32)r[rs] + (u32)im); break; case 10: r[rt] = (s64)r[rs] < im; break; case 11: r[rt] = r[rs] < (u64)im; break;
    case 12: r[rt] = r[rs] & (op & 0xffff); break; case 13: r[rt] = r[rs] | (op & 0xffff); break; case 14: r[rt] = r[rs] ^ (op & 0xffff); break; case 15: r[rt] = SX(op << 16); break;
    case 16: cop0(op); break;
    case 17: cop1(op); if (inslot == 2) inslot = 1; break;
    case 19: { int fr = rs, ft = rt, fs = rd, fd = sa; u32 x = (u32)(r[rs] + r[rt]);
        switch (op & 63) { case 0: v = load(x, 4); if (!faulted) ss(fd, (u32)v); break; case 1: v = load(x, 8); if (!faulted) sd(fd, v); break; case 8: store(x, gs(fs), 4); break; case 9: store(x, gd(fs), 8); break; case 15: break;
        case 32: sf(fd, gf(fs) * gf(ft) + gf(fr)); break; case 33: sdd(fd, gdd(fs) * gdd(ft) + gdd(fr)); break; case 40: sf(fd, gf(fs) * gf(ft) - gf(fr)); break; case 41: sdd(fd, gdd(fs) * gdd(ft) - gdd(fr)); break;
        case 48: sf(fd, -(gf(fs) * gf(ft) + gf(fr))); break; case 49: sdd(fd, -(gdd(fs) * gdd(ft) + gdd(fr))); break; case 56: sf(fd, -(gf(fs) * gf(ft) - gf(fr))); break; case 57: sdd(fd, -(gdd(fs) * gdd(ft) - gdd(fr))); break; default: ri(op); } break; }
    case 24: case 25: r[rt] = r[rs] + (u64)im; break;
    case 26: { u32 b = a & 7; v = load(a & ~7u, 8); if (!faulted) { int s = 8 * (7 - b); r[rt] = (v << s) | (r[rt] & (s ? (1ull << s) - 1 : 0)); } break; }                          /* ldl */
    case 27: { u32 b = a & 7; v = load(a & ~7u, 8); if (!faulted) { int s = 8 * b; r[rt] = (v >> s) | (r[rt] & (s ? ~(~0ull >> s) : 0)); } break; }                                  /* ldr */
    case 28: switch (op & 63) {                                                                                                                                                   /* TX49 madd/maddu */
        case 0: t = (s64)((u64)(u32)hi << 32 | (u32)lo) + (s64)(s32)r[rs] * (s32)r[rt]; lo = SX(t); hi = SX(t >> 32); r[rd] = lo; break;
        case 1: v = ((u64)(u32)hi << 32 | (u32)lo) + (u64)(u32)r[rs] * (u32)r[rt]; lo = SX(v); hi = SX(v >> 32); r[rd] = lo; break; case 2: r[rd] = SX((s32)r[rs] * (s32)r[rt]); break; default: ri(op); } break;
    case 32: v = load(a, 1); if (!faulted) r[rt] = (u64)(s64)(s8)v; break; case 33: v = load(a, 2); if (!faulted) r[rt] = (u64)(s64)(s16)v; break;
    case 34: { u32 b = a & 3; v = load(a & ~3u, 4); if (!faulted) { int s = 8 * (3 - b); r[rt] = SX(((u32)v << s) | ((u32)r[rt] & (s ? (1u << s) - 1 : 0))); } break; }                 /* lwl */
    case 38: { u32 b = a & 3; v = load(a & ~3u, 4); if (!faulted) { int s = 8 * b; u32 x = ((u32)v >> s) | ((u32)r[rt] & (s ? ~(~0u >> s) : 0)); r[rt] = SX(x); } break; }             /* lwr */
    case 35: v = load(a, 4); if (!faulted) r[rt] = SX(v); break; case 36: v = load(a, 1); if (!faulted) r[rt] = v; break; case 37: v = load(a, 2); if (!faulted) r[rt] = v; break;
    case 39: v = load(a, 4); if (!faulted) r[rt] = v; break; case 55: v = load(a, 8); if (!faulted) r[rt] = v; break;
    case 40: store(a, r[rt], 1); break; case 41: store(a, r[rt], 2); break; case 43: store(a, r[rt], 4); break; case 63: store(a, r[rt], 8); break;
    case 42: { u32 b = a & 3, i; for (i = 0; i <= b && !faulted; i++) store((a & ~3u) + b - i, r[rt] >> (24 - 8 * i), 1); break; }                                                 /* swl */
    case 46: { u32 b = a & 3, i; for (i = 0; b + i < 4 && !faulted; i++) store(a + i, r[rt] >> (8 * i), 1); break; }                                                              /* swr */
    case 44: { u32 b = a & 7, i; for (i = 0; i <= b && !faulted; i++) store((a & ~7u) + b - i, r[rt] >> (56 - 8 * i), 1); break; }                                                 /* sdl */
    case 45: { u32 b = a & 7, i; for (i = 0; b + i < 8 && !faulted; i++) store(a + i, r[rt] >> (8 * i), 1); break; }                                                              /* sdr */
    case 47: case 51: break;                                                                                                                                                      /* cache, pref */
    case 48: v = load(a, 4); if (!faulted) { r[rt] = SX(v); llbit = 1; } break; case 52: v = load(a, 8); if (!faulted) { r[rt] = v; llbit = 1; } break;
    case 56: if (llbit) store(a, r[rt], 4); r[rt] = llbit; break; case 60: if (llbit) store(a, r[rt], 8); r[rt] = llbit; break;
    case 49: v = load(a, 4); if (!faulted) ss(rt, (u32)v); break; case 53: v = load(a, 8); if (!faulted) sd(rt, v); break; case 57: store(a, gs(rt), 4); break; case 61: store(a, gd(rt), 8); break;
    default: ri(op);
    }
    r[0] = 0; faulted = 0;
}

static u32 rd32(u32 a) { u8 *h = host(a & 0x1fffffff); u32 v = 0; if (h && a >= 0x80000000u && a < 0xC0000000u) memcpy(&v, h, 4); return v; }
static const char *str(u32 a, char *b) { int i; u8 *h; if (a < 0x80000000u || a >= 0xC0000000u || !(h = host(a & 0x1fffffff))) return NULL;
    for (i = 0; i < 90 && h[i]; i++) { if ((h[i] < 32 && h[i] != 10 && h[i] != 13 && h[i] != 9) || h[i] > 126) return NULL; b[i] = h[i] < 32 ? ' ' : h[i]; } b[i] = 0; return i > 2 ? b : NULL; }
static u64 trlo, trhi; static u32 curtask;                                        /* address of taskIdCurrent */
static const char *taskname(u32 t, char *b) { const char *s = t ? str(rd32(t + 0x34), b) : NULL; return s ? s : "?"; }
static void showcall(void) {
    char b[200], c[200], d[200]; int i; fprintf(stderr, "[%llu] {%s} %s(", (unsigned long long)icount, taskname(rd32(curtask), d), symname(pc, b));
    for (i = 4; i < 10; i++) { const char *s = str((u32)r[i], c); if (s) fprintf(stderr, "\"%s\"%s", s, i < 9 ? ", " : ""); else fprintf(stderr, "%x%s", (u32)r[i], i < 9 ? ", " : ""); }
    fprintf(stderr, ") from %s\n", symname((u32)r[31], b));
}
#include "grl.h"
#include "ipc.h"
#include "live.h"
/* -P: time profile by task and function */
static int opt_P; static u32 *pf_f; static struct { u32 t; u64 n; } pf_t[64]; static u64 pf_n;
static int sym_i(u32 a) { int lo = 0, hi = nsyms - 1; while (lo < hi) { int m = (lo + hi + 1) / 2; if (syms[m].a <= a) lo = m; else hi = m - 1; } return lo; }
static void prof(void) { u32 t = rd32(curtask); int i; pf_n++; if (!pf_f) pf_f = calloc(4, nsyms + 1); pf_f[sym_i(pc)]++; for (i = 0; i < 64; i++) if (pf_t[i].t == t || !pf_t[i].n) { pf_t[i].t = t; pf_t[i].n++; break; } }
static void prof_out(void) { int i, k; char b[200]; for (i = 0; i < 64 && pf_t[i].n; i++) fprintf(stderr, "task %5.1f%% %s\n", 100.0 * pf_t[i].n / pf_n, taskname(pf_t[i].t, b)); for (k = 0; k < 40; k++) { int m = 0; for (i = 0; i < nsyms; i++) if (pf_f[i] > pf_f[m]) m = i; fprintf(stderr, "func %5.1f%% %s\n", 100.0 * pf_f[m] / pf_n, syms[m].n); pf_f[m] = 0; } }
/* VxWorks idle loop ("while (!workQIsEmpty)"): lui t1 / lw t1 / bne zero,t1,-3 inside reschedule */
static u32 idle_pc(void) { u32 a = symaddr("reschedule"), e = a + 0x400; for (; a >= 0x80000000u && a < e; a += 4) if (rd32(a) >> 16 == 0x3c09 && rd32(a + 4) >> 16 == 0x8d29 && rd32(a + 8) == 0x1409fffd) return a; return 0; }
/* the firmware's own idle task (tIdle): "while (samples < 600);", only an interrupt changes the counter */
static u32 idle_task(void) { u32 a; for (a = 0x80004000u; a < 0x80400000u; a += 4) if (rd32(a) >> 16 == 0x3c02 && rd32(a + 4) >> 16 == 0x8c42 && rd32(a + 8) == 0x2c420258 && rd32(a + 12) == 0x1440fffc) return a; return 0; }
static u32 idle_val(u32 a) { return rd32((rd32(a) << 16) + (s16)rd32(a + 4)); }
static u64 idled;
static void idle_skip(void) {
    u64 t = ev_next; u32 d = cp0[COMPARE] - cp0[COUNT]; if ((irqcnt && irq_cur()) || inslot || !t || t <= icount + 32) return;
    if ((cp0[SR] & 0x8000) && icount + 2 * (u64)d < t) t = icount + 2 * (u64)d; if (t > limit) t = limit; if (t <= icount + 32) return; t -= 2 + ((t ^ icount) & 1);
    if ((t - icount) / 2 >= d) cp0[CAUSE] |= 0x8000; cp0[COUNT] += (u32)((t - icount) / 2); idled += t - icount; icount = t;
}
int main(int c, char **v) {
    int i; const char *dump[16]; int nd = 0; u32 lastring[64]; u32 last = 0; int lr = 0;
    setvbuf(stderr, malloc(1 << 20), _IOFBF, 1 << 20);
    ram = calloc(1, RAMSZ); win = calloc(1, WINSZ); rom = malloc(ROMSZ); memset(rom, 0xff, ROMSZ);
    for (i = 1; i < c; i++) {
        if (!strcmp(v[i], "-P")) opt_P = 1; else if (!strcmp(v[i], "-L")) { live_port = atoi(v[++i]); limit = ~0ull; } else if (!strcmp(v[i], "-w")) live_www = v[++i]; else if (!strcmp(v[i], "-n")) limit = strtoull(v[++i], 0, 0) * 1000000ull; else if (!strcmp(v[i], "-m")) opt_m = 1; else if (!strcmp(v[i], "-g")) opt_g = 1; else if (!strcmp(v[i], "-b")) { u32 a = symaddr(v[++i]); if (a - 0x80000000u < RAMSZ) bpmap[(a & 0x1fffffff) >> 5] |= 1 << ((a >> 2) & 7); else fprintf(stderr, "no symbol %s\n", v[i]); }
        else if (!strcmp(v[i], "-s")) { FILE *fp = fopen(v[++i], "r"); char n[200]; u32 a, y; syms = malloc(40000 * sizeof *syms); while (fp && fscanf(fp, "%x %x %199s", &a, &y, n) == 3 && nsyms < 40000) { syms[nsyms].a = a; syms[nsyms++].n = strdup(n); } if (fp) fclose(fp); curtask = symaddr("taskIdCurrent"); }
        else if (!strcmp(v[i], "-S")) opt_S = v[++i]; else if (!strcmp(v[i], "-Y")) opt_Y = v[++i]; else if (!strcmp(v[i], "-i")) opt_i = 1;
        else if (!strcmp(v[i], "-T")) sscanf(v[++i], "%llu:%llu", (unsigned long long *)&trlo, (unsigned long long *)&trhi);
        else if (!strcmp(v[i], "-d")) dump[nd++] = v[++i];
        else { char *e; u32 a = strtoul(v[i], &e, 16) & 0x1fffffff; FILE *fp = fopen(e + 1, "rb"); u8 *h = host(a); if (!fp || !h) { fprintf(stderr, "cannot load %s\n", v[i]); return 1; } fread(h, 1, a < RAMSZ ? RAMSZ - a : ROMBASE + ROMSZ - a, fp); fclose(fp); }
    }
    if (live_port && !live_start()) return 1;
    u32 idle = 0, idle2 = 0; int fr = 0; vg_init(); ipc_init(); cp0[PRID] = 0x2d30; cp0[SR] = 0x400004; pc = 0xBF400000u; npc = pc + 4;
    while (icount < limit) {
        if ((icount++ & 1) == 0 && ++cp0[COUNT] == cp0[COMPARE]) cp0[CAUSE] |= 0x8000;
        if (icount >= ev_next) { events(); if (frames[0] != fr) { fr = frames[0]; if (!idle) { idle = idle_pc(); idle2 = idle_task(); } if (live_port) live_frame(); } }
        if (opt_P && icount > 300000000 && !(icount % 1009)) prof();
        if ((pc == idle2 || pc == idle) && idle && !(cp0[CAUSE] & cp0[SR] & 0xff00) && (pc == idle ? idle_val(idle) != 0 : idle_val(idle2) < 600 || !idle_val(idle2 + 0x14))) idle_skip();
        if (irqcnt && !(icount & 15)) { if (irq_cur()) cp0[CAUSE] |= 0x400; else cp0[CAUSE] &= ~0x400u; } else if (!irqcnt) cp0[CAUSE] &= ~0x400u;
        if ((cp0[CAUSE] & cp0[SR] & 0xff00) && (cp0[SR] & 7) == 1 && !inslot) { curpc = pc; exc(0, 0x180); }
        if (pc - 0x80000000u < RAMSZ && (bpmap[(pc & 0x1fffffff) >> 5] >> ((pc >> 2) & 7) & 1)) { int k; if (vg_call(pc)) continue; if ((k = ipc_call(pc)) == 1) continue; if (!k) showcall(); }
        if (icount >= trlo && icount < trhi && npc == pc + 4 && !inslot) { char b[200], d[200]; const char *s = symname(pc, b); if (!strchr(s, '+') && strncmp(s, "80", 2)) fprintf(stderr, "[%llu] {%s} > %s %x %x %x\n", (unsigned long long)icount, taskname(rd32(curtask), d), s, (u32)r[4], (u32)r[5], (u32)r[6]); }
        if (npc != pc + 4 && pc != last) { lastring[lr++ & 63] = pc; last = pc; }
        step();
    }
    fprintf(stderr, "== stop after %llu: pc %08x ra %08x sp %08x sr %08x cause %08x epc %08x\nlast branches:", (unsigned long long)icount, pc, (u32)r[31], (u32)r[29], cp0[SR], cp0[CAUSE], cp0[EPC]);
    for (i = 40; i < 64; i++) fprintf(stderr, " %08x", lastring[(lr + i) & 63]); fprintf(stderr, "\n");
    for (i = 0; i < 32; i++) fprintf(stderr, "%s%08x", i % 8 ? " " : "\n ", (u32)r[i]); fprintf(stderr, "\n");
    for (i = 0; i < 0x240; i += 4) { u32 p = reg(0xff1f0000 + i)->v, q = reg(0xff0f0000 + i)->v; if (p | q) fprintf(stderr, "gdc +%03x %08x %08x\n", i, p, q); } fprintf(stderr, "frames %d %d, idle %.0f%%\n", frames[0], frames[1], 100.0 * idled / icount); { FILE *fp = fopen("/tmp/win.bin", "wb"); fwrite(win, 1, 0x6000000, fp); fclose(fp); } gdc_ppm(0, "/tmp/f0.ppm"); gdc_ppm(1, "/tmp/f1.ppm");
    if (opt_P) { prof_out(); fprintf(stderr, "idle loop at %08x\n", idle); }
    for (i = 0; i < nd; i++) { u32 a, l; char fn[256]; if (sscanf(dump[i], "%x:%x:%255s", &a, &l, fn) == 3) { FILE *fp = fopen(fn, "wb"); fwrite(host(a & 0x1fffffff), 1, l, fp); fclose(fp); } }
    return 0;
}
