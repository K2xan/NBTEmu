/* sgl_remote.c - GPU rendering on the Windows host: GLES2 command stream (SGL_REMOTE=1).
 *
 * In remote mode sgl keeps its complete state tracking (so glGet*, glGetError, uniform/attribute locations, ... are
 * answered locally) but does not rasterize: every state change and draw is encoded into a command stream that the
 * live window replays with WebGL2 on the host GPU (runner/ui/glreplay.js).
 *
 * Stream: 32-bit words, little endian.  Command = header word (op << 24 | payload words), then the payload.
 * Byte blobs inside a payload are prefixed by their byte length and padded to 4 bytes.
 * Transport: /dev/shmem/emu-gl = struct glring + data (RING bytes).  The writer (this process) advances wpos, emu-live
 * copies to the live disk and advances rpos.  At every eglSwapBuffers the stream is padded to a 512-byte boundary
 * (NOP) so emu-live can forward whole disk sectors without waiting for more data.
 * Only one process can own the stream (the first one to create the ring, normally HmiMain3D); others render in software.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sched.h>
#include <time.h>
#include <signal.h>
#include <limits.h>
#include <pthread.h>
#include "sgl.h"
#include "sgl_remote.h"

#define RING (8u << 20)          /* shared memory is RAM-backed (no overcommit on QNX): keep it small */
struct glring { char magic[4]; uint32_t session, size; volatile uint32_t wpos, rpos, flags; uint32_t pad[122]; uint8_t data[]; };
static struct glring *R;
int sgl_remote;                              /* 1: remote mode active in this process */
int sgl_remote_sw;
static uint32_t *buf; static size_t bcap, blen;   /* local staging buffer (words), flushed into the ring */

static void rlog(const char *m) { if (sgl_log) sgl_log("%s", m); }
static double tnow(void);
static int rdebug;

int sgl_remote_init(void) {
    static int tried; const char *e; int f; size_t sz = sizeof *R + RING;
    if (tried) return sgl_remote; tried = 1;
    e = getenv("SGL_REMOTE"); if (!e || !*e || *e == '0') return 0;
    if (strcmp(e, "1")) {                     /* SGL_REMOTE=<name>: only the process whose executable path contains it */
        char exe[PATH_MAX] = "";
        extern char *_cmdname(char *);                         /* QNX libc: path of the running program */
        if (!_cmdname(exe)) exe[0] = 0;
        if (!exe[0]) { int x = open("/proc/self/exefile", O_RDONLY); if (x >= 0) { int k = read(x, exe, sizeof exe - 1); if (k > 0) exe[k] = 0; close(x); } }
        if (sgl_log) sgl_log("sgl remote: program '%s', SGL_REMOTE=%s", exe, e);
        if (!strstr(exe, e)) return 0;
        if (sgl_log) sgl_log("sgl remote: %s matches SGL_REMOTE=%s", exe, e);
    }
    f = open("/dev/shmem/emu-gl", O_RDWR | O_CREAT | O_EXCL, 0666);       /* first process wins */
    if (f < 0) {                                                          /* exists: take over only if its owner is gone */
        struct glring h; int o = open("/dev/shmem/emu-gl", O_RDWR);
        if (o >= 0 && read(o, &h, sizeof h) == sizeof h && h.pad[0] && kill((pid_t)h.pad[0], 0) != 0) f = o;
        else { if (o >= 0) close(o); rlog("sgl remote: stream owned by another process, software rendering here"); return 0; }
    }
    if (ftruncate(f, sz)) { close(f); return 0; }
    R = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); close(f);
    if (R == MAP_FAILED) { R = NULL; return 0; }
    { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); R->session = (uint32_t)(t.tv_sec ^ (t.tv_nsec << 8) ^ getpid()); }
    R->size = RING; R->wpos = R->rpos = 0; R->pad[0] = (uint32_t)getpid(); memcpy(R->magic, "NBTG", 4);
    bcap = 1 << 16; buf = malloc(bcap * 4); blen = 0;
    sgl_remote = 1;
    { const char *w = getenv("SGL_REMOTE_SW"); sgl_remote_sw = w && *w == '1'; w = getenv("SGL_REMOTE_DEBUG"); rdebug = w && *w == '1'; }
    if (sgl_log) sgl_log("sgl remote: GL command stream in /dev/shmem/emu-gl (session %08x), host GPU renders", R->session);
    return 1;
}

/* copy the staging buffer into the ring (blocks while emu-live / the host are behind) */
static void ring_put(const void *p, size_t n) {
    const uint8_t *s = p;
    while (n) {
        uint32_t w = R->wpos, free_ = R->size - (w - R->rpos), off = w % R->size, k;
        if (!free_) {
            static double tw; double t = tnow();
            if (t - tw > 2.0) { tw = t; if (sgl_log) sgl_log("sgl remote: ring full (w %u r %u), waiting for emu-live", w, R->rpos); }
            sched_yield(); usleep(500); continue;
        }
        k = n < free_ ? (uint32_t)n : free_;
        if (k > R->size - off) k = R->size - off;
        memcpy(R->data + off, s, k);
        __sync_synchronize();
        R->wpos = w + k; s += k; n -= k;
    }
}
void sgl_rem_flush(void) {
    if (!sgl_remote || !blen) return;
    ring_put(buf, blen * 4); blen = 0;
}
static uint32_t *room(size_t words) {
    if (blen + words > bcap) {
        if (words > bcap / 2) { sgl_rem_flush(); if (words > bcap) { bcap = words + 1024; buf = realloc(buf, bcap * 4); } }
        else sgl_rem_flush();
    }
    { uint32_t *p = buf + blen; blen += words; return p; }
}

/* pad the stream to a 512-byte boundary (emu-live forwards whole sectors only) and hand it over */
static void pad_flush(void) {
    uint32_t total = (R->wpos + (uint32_t)blen * 4) % 512;
    if (total) { uint32_t padw = (512 - total) / 4, *p = room(padw); memset(p, 0, padw * 4); p[0] = (uint32_t)REM_NOP << 24 | (padw - 1); }
    sgl_rem_flush();
}
static double last_flush;
static double tnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

/* ---- encoders ---- */
static unsigned long ncmds; static int lastop;
/* rdebug: SGL_REMOTE_DEBUG=1: log the first commands + a heartbeat every second */
static void heartbeat(void) {             /* once a second: is the HMI still issuing GL calls, is the ring moving? */
    static double t0; double t; if (!rdebug) return; t = tnow();
    if (t - t0 < 1.0) return; t0 = t;
    if (sgl_log) sgl_log("sgl remote: %lu cmds, last op %d, ring w %u r %u, staged %u bytes", ncmds, lastop, R->wpos, R->rpos, (unsigned)blen * 4);
}
void sgl_rem_cmd(int op, int n, const uint32_t *w) {
    uint32_t *p = room(1 + n); p[0] = (uint32_t)op << 24 | (uint32_t)n; if (n) memcpy(p + 1, w, 4 * (size_t)n);
    ncmds++; lastop = op; heartbeat();
    if (rdebug && ncmds <= 150 && sgl_log) sgl_log("sgl remote cmd %lu: op %d n %d tid %d a0 %x a1 %x", ncmds, op, n, (int)pthread_self(), n > 0 ? w[0] : 0, n > 1 ? w[1] : 0);
    if ((blen & 63) == 0) { double t = tnow(); if (t - last_flush > 0.016) { last_flush = t; pad_flush(); } }   /* no long stalls between frames */
}
void sgl_rem_cmdv(int op, int n, ...) {            /* up to 16 32-bit args (ints or floats via sgl_rem_f) */
    uint32_t w[16]; va_list ap; int i; va_start(ap, n);
    for (i = 0; i < n && i < 16; i++) w[i] = va_arg(ap, uint32_t);
    va_end(ap); sgl_rem_cmd(op, n, w);
}
uint32_t sgl_rem_f(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* command with n fixed words followed by a byte blob (u32 byte length + data, padded) */
static void pad_flush(void);
void sgl_rem_blob(int op, int n, const uint32_t *w, const void *data, size_t bytes) {
    size_t bw = (bytes + 3) / 4; uint32_t *p;
    if (bw + n + 2 > 0xffffff) { rlog("sgl remote: blob too large"); return; }
    p = room(2 + n + bw);
    ncmds++; lastop = op;
    if (rdebug && ncmds <= 150 && sgl_log) sgl_log("sgl remote cmd %lu: op %d blob %u bytes tid %d", ncmds, op, (unsigned)bytes, (int)pthread_self());
    p[0] = (uint32_t)op << 24 | (uint32_t)(n + 1 + bw);
    if (n) memcpy(p + 1, w, 4 * (size_t)n);
    p[1 + n] = (uint32_t)bytes;
    if (bytes) { p[1 + n + bw] = 0; memcpy(p + 2 + n, data, bytes); }
}
void sgl_rem_str(int op, int n, const uint32_t *w, const char *s) { sgl_rem_blob(op, n, w, s, strlen(s)); }

/* end of a frame: pad to a sector boundary and hand everything to emu-live */
void sgl_rem_swap(int surface) {
    uint32_t total;
    if (!sgl_remote) return;
    sgl_rem_cmdv(REM_SWAP, 1, (uint32_t)surface);
    (void)total; last_flush = tnow(); pad_flush();
}

/* texture data as RGBA8 bottom-up rows (sgl's own conversion: every GLES format/type, alpha/luminance semantics) */
void sgl_rem_teximage(int op, GLenum target, int level, int xo, int yo, int w, int h, GLenum fmt, GLenum type, const void *px, int align) {
    uint32_t hw[6] = { target, (uint32_t)level, (uint32_t)xo, (uint32_t)yo, (uint32_t)w, (uint32_t)h };
    sgl_image tmp; memset(&tmp, 0, sizeof tmp);
    if (!px || w <= 0 || h <= 0) { sgl_rem_blob(op, 6, hw, NULL, 0); return; }
    sgl_image_alloc(&tmp, w, h, GL_RGBA);
    sgl_image_upload(&tmp, 0, 0, w, h, fmt, type, px, align);
    sgl_rem_blob(op, 6, hw, tmp.px, (size_t)w * h * 4);
    sgl_image_alloc(&tmp, 0, 0, 0);
}

/* link: attribute locations and uniform location table as the guest assigned them */
void sgl_rem_link(GLuint id, const sgl_program *p) {
    static char tmp[8192]; size_t n = 0; int i;      /* static: HMI threads can have small stacks */
    const sgl_sym *a;
    if (!p->linked) { sgl_rem_cmdv(REM_LINK, 2, id, 0u); return; }
    /* text: "A loc name\n" per attribute, "U loc index count name\n" per uniform location (no stdio here) */
    #define PUTS(s) do { const char *s_ = (s); while (*s_ && n < sizeof tmp - 2) tmp[n++] = *s_++; } while (0)
    #define PUTN(v) do { char d_[12]; int k_ = 0; unsigned v_ = (unsigned)(v); do { d_[k_++] = (char)('0' + v_ % 10); v_ /= 10; } while (v_); \
                         while (k_ && n < sizeof tmp - 2) tmp[n++] = d_[--k_]; } while (0)
    for (i = 0; i < SGL_MAX_ATTR; i++) if (p->attr_slot[i] >= 0)
        for (a = p->ve->attrs; a->name; a++) if (a->off == p->attr_slot[i]) { PUTS("A "); PUTN(i); PUTS(" "); PUTS(a->name); PUTS("\n"); break; }
    for (i = 0; i < p->nloc && n < sizeof tmp - 128; i++) {
        PUTS("U "); PUTN(i); PUTS(" "); PUTN(p->loc[i].index); PUTS(" "); PUTN(p->loc[i].count); PUTS(" "); PUTS(p->loc[i].name); PUTS("\n");
    }
    #undef PUTS
    #undef PUTN
    if (sgl_log) { static int nl; if (nl++ < 3) sgl_log("sgl remote: link table %u bytes for program %u", (unsigned)n, id); }
    { uint32_t w[2] = { id, 1 }; sgl_rem_blob(REM_LINK, 2, w, tmp, n); }
}

/* draw with client-side arrays copied (vertex range [lo, hi]) */
static size_t tsize(GLenum t) { return t == GL_FLOAT || t == GL_FIXED || t == GL_UNSIGNED_INT || t == GL_INT ? 4 : t == GL_SHORT || t == GL_UNSIGNED_SHORT ? 2 : 1; }
void sgl_rem_draw(sgl_ctx *c, GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices) {
    unsigned lo = (unsigned)first, hi = (unsigned)(first + count - 1); int i, nclient = 0;
    const void *iptr = NULL; size_t ibytes = 0;
    if (count <= 0) return;
    if (itype) {               /* index range (client index data, or element buffer contents) */
        const uint8_t *ip = c->elem_buf ? c->buf[c->elem_buf].data + (size_t)indices : (const uint8_t *)indices;
        size_t isz = itype == GL_UNSIGNED_BYTE ? 1 : itype == GL_UNSIGNED_SHORT ? 2 : 4;
        lo = 0xffffffffu; hi = 0;
        if (!ip) return;
        for (i = 0; i < count; i++) {
            unsigned v = isz == 1 ? ip[i] : isz == 2 ? ((const uint16_t *)ip)[i] : ((const uint32_t *)ip)[i];
            if (v < lo) lo = v; if (v > hi) hi = v;
        }
        if (!c->elem_buf) { iptr = ip; ibytes = isz * (size_t)count; }
    }
    for (i = 0; i < SGL_MAX_ATTR; i++) if (c->attr[i].enabled && !c->attr[i].buffer) nclient++;
    /* client arrays: one command per array, data covers vertices lo..hi */
    for (i = 0; i < SGL_MAX_ATTR; i++) {
        const sgl_attrib *a = &c->attr[i]; size_t es, st, bytes;
        if (!a->enabled || a->buffer || !a->ptr) continue;
        es = tsize(a->type) * (size_t)a->size; st = a->stride ? (size_t)a->stride : es;
        bytes = (size_t)(hi - lo) * st + es;
        { uint32_t w[6] = { (uint32_t)i, (uint32_t)a->size, a->type, (uint32_t)a->normalized, (uint32_t)st, lo };
          sgl_rem_blob(REM_CLIENTARRAY, 6, w, (const uint8_t *)a->ptr + (size_t)lo * st, bytes); }
    }
    if (!itype) sgl_rem_cmdv(REM_DRAWARRAYS, 3, mode, (uint32_t)first, (uint32_t)count);
    else {
        uint32_t w[4] = { mode, (uint32_t)count, itype, (uint32_t)(size_t)indices };
        sgl_rem_blob(REM_DRAWELEMENTS, 4, w, iptr, ibytes);        /* bytes 0 = element buffer, offset in w[3] */
    }
    (void)nclient;
}
