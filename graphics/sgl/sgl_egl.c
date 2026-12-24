/* sgl_egl.c - EGL 1.4 for the NBT emulator: contexts and window surfaces backed by sgl */
#include <EGL/egl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "sgl.h"
#include <time.h>
#include <pthread.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

extern void emu_log(const char *fmt, ...);
extern void (*sgl_log)(const char *fmt, ...);
extern int emu_frame;
#include <sys/neutrino.h>
#include <sys/syspage.h>
extern uint64_t sgl_cyc_draw;
void emu_present(const uint32_t *px, int w, int h, int x, int y, int frame);   /* emu_display.c */

typedef struct { int used; long native; int x, y, w, h; sgl_image img; float *depth; uint8_t *stencil; } surf;
typedef struct { int used; sgl_ctx *c; } ctxt;
#define NS 16
static surf S[NS]; static ctxt X[NS];
static int cur_s, cur_c; static EGLint err = EGL_SUCCESS;

/* window geometry reported by the WAL stand-in (libwal_nvidia): native window handle -> rectangle */
static struct { long native; int x, y, w, h; } geom[NS];
void emu_window_geometry(long native, int x, int y, int w, int h) {
    int i, f = -1;
    for (i = 0; i < NS; i++) if (geom[i].native == native) { f = i; break; }
    if (f < 0) for (i = 0; i < NS; i++) if (!geom[i].native) { f = i; break; }
    if (f < 0) return;
    geom[f].native = native; geom[f].x = x; geom[f].y = y; geom[f].w = w; geom[f].h = h;
    for (i = 1; i < NS; i++) if (S[i].used && S[i].native == native) { S[i].x = x; S[i].y = y; }
}

EGLAPI EGLint EGLAPIENTRY eglGetError(void) { EGLint e = err; err = EGL_SUCCESS; return e; }
EGLAPI EGLDisplay EGLAPIENTRY eglGetDisplay(EGLNativeDisplayType d) { (void)d; return (EGLDisplay)1; }
EGLAPI EGLBoolean EGLAPIENTRY eglInitialize(EGLDisplay d, EGLint *ma, EGLint *mi) { (void)d; sgl_log = emu_log; if (ma) *ma = 1; if (mi) *mi = 4; emu_log("eglInitialize (sgl)"); return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglTerminate(EGLDisplay d) { (void)d; return EGL_TRUE; }
EGLAPI const char *EGLAPIENTRY eglQueryString(EGLDisplay d, EGLint n) {
    (void)d;
    return n == EGL_VENDOR ? "NBTemu" : n == EGL_VERSION ? "1.4 sgl" : n == EGL_CLIENT_APIS ? "OpenGL_ES" : "";
}
EGLAPI EGLBoolean EGLAPIENTRY eglBindAPI(EGLenum a) { (void)a; return EGL_TRUE; }
EGLAPI EGLenum EGLAPIENTRY eglQueryAPI(void) { return EGL_OPENGL_ES_API; }
EGLAPI EGLBoolean EGLAPIENTRY eglGetConfigs(EGLDisplay d, EGLConfig *c, EGLint cs, EGLint *n) { (void)d; if (c && cs > 0) c[0] = (EGLConfig)1; if (n) *n = 1; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglChooseConfig(EGLDisplay d, const EGLint *al, EGLConfig *c, EGLint cs, EGLint *n) {
    (void)d; (void)al; if (c && cs > 0) c[0] = (EGLConfig)1; if (n) *n = 1; return EGL_TRUE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint a, EGLint *v) {
    (void)d; (void)c;
    switch (a) {
    case EGL_RED_SIZE: case EGL_GREEN_SIZE: case EGL_BLUE_SIZE: case EGL_ALPHA_SIZE: case EGL_STENCIL_SIZE: *v = 8; break;
    case EGL_DEPTH_SIZE: *v = 24; break; case EGL_BUFFER_SIZE: *v = 32; break;
    case EGL_SURFACE_TYPE: *v = EGL_WINDOW_BIT | EGL_PBUFFER_BIT; break;
    case EGL_RENDERABLE_TYPE: *v = EGL_OPENGL_ES2_BIT; break; case EGL_CONFIG_ID: *v = 1; break;
    case EGL_NATIVE_VISUAL_ID: *v = 0; break; default: *v = 0;
    }
    return EGL_TRUE;
}
EGLAPI EGLContext EGLAPIENTRY eglCreateContext(EGLDisplay d, EGLConfig cf, EGLContext share, const EGLint *al) {
    int i; (void)d; (void)cf; (void)share; (void)al;
    for (i = 1; i < NS && X[i].used; i++);
    if (i >= NS) { err = EGL_BAD_ALLOC; return EGL_NO_CONTEXT; }
    X[i].c = sgl_create(1, 1); X[i].used = 1;
    emu_log("eglCreateContext -> %d", i);
    return (EGLContext)(long)i;
}
EGLAPI EGLBoolean EGLAPIENTRY eglDestroyContext(EGLDisplay d, EGLContext c) { (void)d; (void)c; return EGL_TRUE; }

static EGLSurface mksurf(long native, int w, int h) {
    int i, k; size_t n;
    for (i = 1; i < NS && S[i].used; i++);
    if (i >= NS) { err = EGL_BAD_ALLOC; return EGL_NO_SURFACE; }
    memset(&S[i], 0, sizeof S[i]); S[i].used = 1; S[i].native = native; S[i].w = w; S[i].h = h;
    for (k = 0; k < NS; k++) if (native && geom[k].native == native) { S[i].x = geom[k].x; S[i].y = geom[k].y; if (geom[k].w) { S[i].w = geom[k].w; S[i].h = geom[k].h; } }
    sgl_image_alloc(&S[i].img, S[i].w, S[i].h, GL_RGBA);
    n = (size_t)S[i].w * S[i].h;
    S[i].depth = malloc(n * sizeof(float)); S[i].stencil = calloc(n, 1);
    for (k = 0; k < (int)n; k++) S[i].depth[k] = 1.0f;
    emu_log("eglCreate*Surface native %ld -> %d (%dx%d at %d,%d)", native, i, S[i].w, S[i].h, S[i].x, S[i].y);
    return (EGLSurface)(long)i;
}
EGLAPI EGLSurface EGLAPIENTRY eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *al) {
    (void)d; (void)c; (void)al; return mksurf((long)w, 1280, 480);
}
EGLAPI EGLSurface EGLAPIENTRY eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint *al) {
    int w = 1, h = 1; (void)d; (void)c;
    while (al && *al != EGL_NONE) { if (al[0] == EGL_WIDTH) w = al[1]; if (al[0] == EGL_HEIGHT) h = al[1]; al += 2; }
    return mksurf(0, w, h);
}
EGLAPI EGLBoolean EGLAPIENTRY eglDestroySurface(EGLDisplay d, EGLSurface s) { (void)d; (void)s; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglQuerySurface(EGLDisplay d, EGLSurface s, EGLint a, EGLint *v) {
    long i = (long)s; (void)d;
    if (i <= 0 || i >= NS || !S[i].used) { err = EGL_BAD_SURFACE; return EGL_FALSE; }
    *v = a == EGL_WIDTH ? S[i].w : a == EGL_HEIGHT ? S[i].h : 0;
    return EGL_TRUE;
}
EGLAPI EGLBoolean EGLAPIENTRY eglMakeCurrent(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c) {
    long si = (long)dr, ci = (long)c; (void)d; (void)rd;
    { static int nlog; if (nlog++ < 3) emu_log("eglMakeCurrent(surface %ld, ctx %ld) tid %d", si, ci, (int)pthread_self()); }
    if (ci <= 0 || ci >= NS || !X[ci].used) { sgl_make_current(NULL); cur_c = cur_s = 0; return EGL_TRUE; }
    cur_c = ci; cur_s = (si > 0 && si < NS && S[si].used) ? si : 0;
    if (cur_s) {      /* the context renders into the surface's buffers (shared pointers, not copies) */
        sgl_ctx *x = X[ci].c;
        x->win = S[cur_s].img; x->win_depth = S[cur_s].depth; x->win_stencil = S[cur_s].stencil;
    }
    sgl_make_current(X[ci].c);
    if (sgl_remote) {      /* host: which surface the default framebuffer (0) means from now on */
        static int lastc = -1, lasts = -1;
        if (ci != lastc || cur_s != lasts) {
            if (ci != lastc && lastc > 0) emu_log("sgl remote: context switch %d -> %d (contexts share one host GL namespace)", lastc, (int)ci);
            lastc = ci; lasts = cur_s;
            sgl_rem_cmdv(REM_SURFACE, 7, (uint32_t)ci, (uint32_t)cur_s, (uint32_t)(cur_s ? S[cur_s].w : 0), (uint32_t)(cur_s ? S[cur_s].h : 0),
                         (uint32_t)(cur_s ? S[cur_s].x : 0), (uint32_t)(cur_s ? S[cur_s].y : 0), (uint32_t)(cur_s && S[cur_s].native ? 1 : 0));
        }
    }
    return EGL_TRUE;
}
EGLAPI EGLContext EGLAPIENTRY eglGetCurrentContext(void) { return (EGLContext)(long)cur_c; }
EGLAPI EGLDisplay EGLAPIENTRY eglGetCurrentDisplay(void) { return (EGLDisplay)1; }
EGLAPI EGLSurface EGLAPIENTRY eglGetCurrentSurface(EGLint w) { (void)w; return (EGLSurface)(long)cur_s; }
EGLAPI EGLBoolean EGLAPIENTRY eglQueryContext(EGLDisplay d, EGLContext c, EGLint a, EGLint *v) { (void)d; (void)c; *v = a == EGL_CONTEXT_CLIENT_VERSION ? 2 : 0; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglWaitClient(void) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglWaitGL(void) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglWaitNative(EGLint e) { (void)e; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglSwapInterval(EGLDisplay d, EGLint i) { (void)d; (void)i; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglReleaseThread(void) { return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglSurfaceAttrib(EGLDisplay d, EGLSurface s, EGLint a, EGLint v) { (void)d; (void)s; (void)a; (void)v; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglBindTexImage(EGLDisplay d, EGLSurface s, EGLint b) { (void)d; (void)s; (void)b; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglReleaseTexImage(EGLDisplay d, EGLSurface s, EGLint b) { (void)d; (void)s; (void)b; return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglCopyBuffers(EGLDisplay d, EGLSurface s, EGLNativePixmapType p) { (void)d; (void)s; (void)p; return EGL_TRUE; }
EGLAPI __eglMustCastToProperFunctionPointerType EGLAPIENTRY eglGetProcAddress(const char *n) { (void)n; return NULL; }

EGLAPI EGLBoolean EGLAPIENTRY eglSwapBuffers(EGLDisplay d, EGLSurface s) {
    long i = (long)s; (void)d;
    if (i <= 0 || i >= NS || !S[i].used) return EGL_TRUE;
    emu_frame++;
    if (sgl_remote) {      /* host GPU renders: end the frame in the command stream */
        static uint64_t last_sw; uint64_t t = ClockCycles(), cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
        static int swaplog = -1; if (swaplog < 0) swaplog = getenv("EMU_SWAPLOG") != NULL;   /* every frame (perf runs) */
        if (swaplog || emu_frame <= 40 || emu_frame % 50 == 0)
            emu_log("eglSwapBuffers(%ld) frame %d at %.3fs (remote): %ld draws | frame %.0f ms", i, emu_frame, now(),
                    sgl_cur ? sgl_cur->draws : 0, last_sw ? (t - last_sw) * 1000.0 / cps : 0.0);
        last_sw = t;
        if (S[i].native) sgl_rem_cmdv(REM_SURFACE, 7, (uint32_t)cur_c, (uint32_t)i, (uint32_t)S[i].w, (uint32_t)S[i].h, (uint32_t)S[i].x, (uint32_t)S[i].y, 1u);
        sgl_rem_swap((int)i);
        if (!sgl_remote_sw) return EGL_TRUE;
    }
    {   /* per-frame profile: time in GL draws vs. whole frame interval (the rest is the HMI itself) */
        static uint64_t last_sw, last_draw, last_frags; uint64_t t = ClockCycles(), cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
        uint64_t pres0;
        if (sgl_cur && (emu_frame <= 40 || emu_frame % 10 == 0))
            emu_log("eglSwapBuffers(%ld) frame %d at %.1fs: %ld draws %ld tris %ld frags total | frame %.0f ms, draw %.0f ms, %ld frags",
                    i, emu_frame, now(), sgl_cur->draws, sgl_cur->tris, sgl_cur->frags,
                    last_sw ? (t - last_sw) * 1000.0 / cps : 0.0, (sgl_cyc_draw - last_draw) * 1000.0 / cps, sgl_cur->frags - (long)last_frags);
        last_sw = t; last_draw = sgl_cyc_draw; if (sgl_cur) last_frags = sgl_cur->frags;
        if (sgl_cur && sgl_cur->win.px == S[i].img.px) sgl_cache_frame_end(sgl_cur);   /* apply any skipped prefix */
        pres0 = ClockCycles();
        if (S[i].native) emu_present(S[i].img.px, S[i].w, S[i].h, S[i].x, S[i].y, emu_frame);
        if (emu_frame <= 40 || emu_frame % 10 == 0) emu_log("  present %.1f ms", (ClockCycles() - pres0) * 1000.0 / cps);
    }
    {   /* SGL_TEXDUMP=FRAME:id,id,...  write those textures (RGB + separate alpha image) at that frame */
        const char *e = getenv("SGL_TEXDUMP");
        if (e && sgl_cur && atoi(e) == emu_frame && strchr(e, ':')) {
            char buf[256], *t; strncpy(buf, strchr(e, ':') + 1, 255); buf[255] = 0;
            for (t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
                int id = atoi(t), x, y, k; sgl_image *im; char path[128]; FILE *f;
                if (id <= 0 || id >= SGL_MAX_OBJ) continue;
                im = &sgl_cur->tex[id].img; if (!im->px) continue;
                for (k = 0; k < 2; k++) {
                    snprintf(path, sizeof path, "/fs/sda1/frame_tex%d%s.ppm", id, k ? "_alpha" : "");
                    if (!(f = fopen(path, "wb"))) continue;
                    fprintf(f, "P6 %d %d 255\n", im->w, im->h);
                    for (y = im->h - 1; y >= 0; y--) for (x = 0; x < im->w; x++) {
                        uint32_t p = im->px[(size_t)y * im->w + x];
                        if (k) { fputc(p >> 24, f); fputc(p >> 24, f); fputc(p >> 24, f); }
                        else { fputc(p & 255, f); fputc((p >> 8) & 255, f); fputc((p >> 16) & 255, f); }
                    }
                    fclose(f);
                }
                emu_log("texture %d (%dx%d fmt 0x%x) dumped", id, im->w, im->h, im->ifmt);
            }
        }
    }
    return EGL_TRUE;
}

/* NV_system_time (navigation viewers) */
EGLAPI unsigned long long EGLAPIENTRY eglGetSystemTimeFrequencyNV(void) { return 1000000000ull; }
EGLAPI unsigned long long EGLAPIENTRY eglGetSystemTimeNV(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned long long)t.tv_sec * 1000000000ull + t.tv_nsec; }
