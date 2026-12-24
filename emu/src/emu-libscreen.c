/* emu-libscreen: a minimal stand-in for QNX Screen (libscreen.so.1) for processes that only need Screen to "work",
 * e.g. io-media-cinemo, whose playback graph always creates a video renderer (NmeDeviceScreen). The emulator has no
 * Screen server, so the real library fails in screen_create_context() and takes audio playback down with it.
 *
 * Every object is a heap record with an integer property store; buffers are plain heap memory (frames go nowhere).
 * Loaded by name through a private path (see emu-cinemo-wrap), never globally.  EMU_SCREEN_LOG=1 logs calls to stderr. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

enum { P_BUFFER_COUNT = 4, P_BUFFER_SIZE = 5, P_CLASS = 7, P_DISPLAY = 11, P_FORMAT = 14, P_ID_STRING = 20,
       P_PLANAR_OFFSETS = 33, P_POINTER = 34, P_RENDER_BUFFERS = 37, P_SIZE = 40, P_SOURCE_SIZE = 42, P_STRIDE = 44,
       P_TYPE = 47, P_PHYSICAL_ADDRESS = 55, P_DISPLAY_COUNT = 59, P_DISPLAYS = 60, P_ATTACHED = 64,
       P_NATIVE_RESOLUTION = 66 };

#define NPROP 128
#define MAXBUF 8
typedef struct obj {
    int kind;                                    /* 1 ctx 2 win 3 buf 4 disp */
    int iv[NPROP][4];
    char cls[64];
    struct obj *bufs[MAXBUF]; int nbufs;         /* window: render buffers */
    void *mem; size_t memsz;                     /* buffer: pixels */
} obj;

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static obj g_disp = { 4 };
static int dbg = -1;
static void L(const char *f, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void L(const char *f, ...) {
    if (dbg < 0) dbg = getenv("EMU_SCREEN_LOG") && atoi(getenv("EMU_SCREEN_LOG"));
    if (!dbg) return;
    va_list a; va_start(a, f); fprintf(stderr, "emu-libscreen: "); vfprintf(stderr, f, a); va_end(a);
}
static obj *mk(int kind) { obj *o = calloc(1, sizeof *o); o->kind = kind; return o; }
static void disp_init(void) {
    if (g_disp.iv[P_SIZE][0]) return;
    g_disp.iv[P_SIZE][0] = 1280; g_disp.iv[P_SIZE][1] = 480;
    g_disp.iv[P_NATIVE_RESOLUTION][0] = 1280; g_disp.iv[P_NATIVE_RESOLUTION][1] = 480;
    g_disp.iv[P_ATTACHED][0] = 1; g_disp.iv[P_TYPE][0] = 1;
}
static int cnt(int pname) {           /* how many ints a property carries */
    switch (pname) {
    case P_BUFFER_SIZE: case P_SIZE: case P_SOURCE_SIZE: case P_NATIVE_RESOLUTION: case 35 /*POSITION*/:
    case 43 /*SOURCE_POSITION*/: case 13 /*FILL? */: return 2;
    case P_PLANAR_OFFSETS: return 3;
    default: return 1;
    }
}

/* ---- context / display ---- */
int screen_create_context(void **pctx, int type) { disp_init(); *pctx = mk(1); L("create_context(%d)\n", type); return 0; }
int screen_destroy_context(void *ctx) { free(ctx); return 0; }
int screen_flush_context(void *ctx, int flags) { (void)ctx; (void)flags; return 0; }
int screen_get_context_property_iv(void *ctx, int pname, int *param) {
    (void)ctx; if (pname == P_DISPLAY_COUNT) { *param = 1; return 0; }
    *param = 0; return 0;
}
int screen_get_context_property_pv(void *ctx, int pname, void **param) {
    (void)ctx; disp_init(); if (pname == P_DISPLAYS) { param[0] = &g_disp; return 0; }
    param[0] = NULL; return 0;
}
int screen_get_display_property_iv(void *d, int pname, int *param) {
    obj *o = d ? d : &g_disp; int i, n = cnt(pname); disp_init();
    if (pname < 0 || pname >= NPROP) { param[0] = 0; return 0; }
    for (i = 0; i < n; i++) param[i] = o->iv[pname][i];
    return 0;
}
int screen_get_display_property_cv(void *d, int pname, int len, char *param) {
    (void)d; (void)pname; if (len > 0) snprintf(param, len, "emu-display"); return 0;
}

/* ---- windows ---- */
int screen_create_window(void **pwin, void *ctx) { (void)ctx; obj *w = mk(2); w->iv[P_FORMAT][0] = 8; *pwin = w; L("create_window %p\n", (void *)w); return 0; }
int screen_create_window_type(void **pwin, void *ctx, int type) { int r = screen_create_window(pwin, ctx); ((obj *)*pwin)->iv[P_TYPE][0] = type; return r; }
static void free_bufs(obj *w) { int i; for (i = 0; i < w->nbufs; i++) { free(w->bufs[i]->mem); free(w->bufs[i]); } w->nbufs = 0; }
int screen_destroy_window(void *win) { obj *w = win; if (!w) return 0; pthread_mutex_lock(&mx); free_bufs(w); pthread_mutex_unlock(&mx); free(w); return 0; }
int screen_destroy_window_buffers(void *win) { pthread_mutex_lock(&mx); free_bufs(win); pthread_mutex_unlock(&mx); return 0; }
int screen_create_window_buffers(void *win, int count) {
    obj *w = win; int i, bw, bh;
    if (count < 1) count = 1;
    if (count > MAXBUF) count = MAXBUF;
    bw = w->iv[P_BUFFER_SIZE][0] ? w->iv[P_BUFFER_SIZE][0] : (w->iv[P_SIZE][0] ? w->iv[P_SIZE][0] : 64);
    bh = w->iv[P_BUFFER_SIZE][1] ? w->iv[P_BUFFER_SIZE][1] : (w->iv[P_SIZE][1] ? w->iv[P_SIZE][1] : 64);
    pthread_mutex_lock(&mx);
    free_bufs(w);
    for (i = 0; i < count; i++) {
        obj *b = mk(3); size_t stride = ((size_t)bw * 4 + 63) & ~(size_t)63;
        b->memsz = stride * (size_t)bh * 2;              /* room for planar YUV layouts too */
        b->mem = calloc(1, b->memsz);
        b->iv[P_BUFFER_SIZE][0] = bw; b->iv[P_BUFFER_SIZE][1] = bh; b->iv[P_STRIDE][0] = (int)stride;
        b->iv[P_FORMAT][0] = w->iv[P_FORMAT][0];
        b->iv[P_PLANAR_OFFSETS][0] = 0; b->iv[P_PLANAR_OFFSETS][1] = (int)(stride * bh); b->iv[P_PLANAR_OFFSETS][2] = (int)(stride * bh * 5 / 4);
        w->bufs[w->nbufs++] = b;
    }
    pthread_mutex_unlock(&mx);
    L("create_window_buffers(%p, %d) %dx%d\n", win, count, bw, bh);
    return 0;
}
int screen_share_window_buffers(void *win, void *share) { (void)win; (void)share; return 0; }
int screen_create_window_group(void *win, const char *name) { L("create_window_group(%s)\n", name ? name : "-"); (void)win; return 0; }
int screen_join_window_group(void *win, const char *name) { (void)win; (void)name; return 0; }
int screen_leave_window_group(void *win) { (void)win; return 0; }
int screen_post_window(void *win, void *buf, int count, const int *dirty, int flags) { (void)win; (void)buf; (void)count; (void)dirty; (void)flags; return 0; }

int screen_set_window_property_iv(void *win, int pname, const int *param) {
    obj *w = win; int i, n = cnt(pname);
    if (w && pname >= 0 && pname < NPROP) for (i = 0; i < n; i++) w->iv[pname][i] = param[i];
    return 0;
}
int screen_get_window_property_iv(void *win, int pname, int *param) {
    obj *w = win; int i, n = cnt(pname);
    if (pname == P_BUFFER_COUNT || pname == 38 /*RENDER_BUFFER_COUNT*/) { *param = w ? w->nbufs : 0; return 0; }
    if (pname == P_DISPLAY) { *param = 0; return 0; }
    for (i = 0; i < n; i++) param[i] = (w && pname >= 0 && pname < NPROP) ? w->iv[pname][i] : 0;
    return 0;
}
int screen_set_window_property_cv(void *win, int pname, int len, const char *param) {
    obj *w = win; if (w && pname == P_CLASS && param) { snprintf(w->cls, sizeof w->cls, "%.*s", len > 0 ? len : 63, param); L("window class %s\n", w->cls); }
    return 0;
}
int screen_get_window_property_cv(void *win, int pname, int len, char *param) {
    obj *w = win; if (len > 0) snprintf(param, len, "%s", (w && pname == P_CLASS) ? w->cls : "emu"); return 0;
}
int screen_set_window_property_pv(void *win, int pname, void **param) { (void)win; (void)pname; (void)param; return 0; }
int screen_get_window_property_pv(void *win, int pname, void **param) {
    obj *w = win; int i;
    if (pname == P_RENDER_BUFFERS && w) { pthread_mutex_lock(&mx); for (i = 0; i < w->nbufs; i++) param[i] = w->bufs[i]; pthread_mutex_unlock(&mx); return 0; }
    if (pname == P_DISPLAY) { param[0] = &g_disp; return 0; }
    param[0] = NULL; return 0;
}

/* ---- buffers ---- */
int screen_get_buffer_property_iv(void *buf, int pname, int *param) {
    obj *b = buf; int i, n = cnt(pname);
    for (i = 0; i < n; i++) param[i] = (b && pname >= 0 && pname < NPROP) ? b->iv[pname][i] : 0;
    return 0;
}
int screen_set_buffer_property_iv(void *buf, int pname, const int *param) {
    obj *b = buf; int i, n = cnt(pname);
    if (b && pname >= 0 && pname < NPROP) for (i = 0; i < n; i++) b->iv[pname][i] = param[i];
    return 0;
}
int screen_get_buffer_property_llv(void *buf, int pname, long long *param) {
    obj *b = buf; *param = (pname == P_PHYSICAL_ADDRESS && b) ? (long long)(size_t)b->mem : 0; return 0;
}
int screen_get_buffer_property_pv(void *buf, int pname, void **param) {
    obj *b = buf; param[0] = (pname == P_POINTER && b) ? b->mem : NULL; return 0;
}

/* a few more entry points other users might resolve; all succeed */
int screen_create_event(void **pev) { *pev = mk(5); return 0; }
int screen_destroy_event(void *ev) { free(ev); return 0; }
int screen_get_event(void *ctx, void *ev, long long timeout) { (void)ctx; (void)ev; (void)timeout; return 0; }
int screen_get_event_property_iv(void *ev, int pname, int *param) { (void)ev; (void)pname; *param = 0; return 0; }
