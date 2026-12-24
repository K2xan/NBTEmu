#include "trace.h"
typedef int (*kdmain_t)(int, const char *const *);
int NvKdLaunch(kdmain_t m, int argc, const char *const *argv){ emu_log("NvKdLaunch(%p, argc=%d)", (void*)m, argc); int r=m(argc, argv); emu_log("kdMain returned %d", r); return r; }

/* ---- OpenKODE windows (navigation viewers create their EGL windows this way) ----
 * A KD window is just a native window handle for our EGL; size/position come from properties and the HMI's WAL. */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
void emu_window_geometry(long native, int x, int y, int w, int h);      /* libEGL (sgl_egl.c) */
typedef struct KDWindow { long native; int w, h, zone, realized; char caption[64]; } KDWindow;
static int kd_err;
static int nwin;
KDWindow *kdCreateWindow(void *dpy, void *cfg, void *userptr) {
    KDWindow *k = calloc(1, sizeof *k);
    k->native = 0x500 + ++nwin; k->w = 1280; k->h = 480; k->zone = -1;
    emu_log("kdCreateWindow(dpy=%p cfg=%p user=%p) -> %p native %#lx", dpy, cfg, userptr, (void *)k, k->native);
    return k;
}
int kdSetWindowPropertyiv(KDWindow *k, int pname, const int *p) {
    emu_log("kdSetWindowPropertyiv(%p native %#lx, pname %d, %d %d %d %d)", (void *)k, k ? k->native : 0, pname, p ? p[0] : 0, p ? p[1] : 0, p ? p[2] : 0, p ? p[3] : 0);
    if (k && p && pname == 66) { k->w = p[0]; k->h = p[1]; }           /* KD_WINDOWPROPERTY_SIZE */
    return 0;
}
int kdSetWindowPropertycv(KDWindow *k, int pname, const char *s) {
    emu_log("kdSetWindowPropertycv(%p native %#lx, pname %d, \"%s\")", (void *)k, k ? k->native : 0, pname, s ? s : "(null)");
    if (k && s && pname == 69) { strncpy(k->caption, s, sizeof k->caption - 1); }   /* KD_WINDOWPROPERTY_CAPTION */
    return 0;
}
int kdRealizeWindow(KDWindow *k, long *native) {
    if (!k) { kd_err = 1; return -1; }
    k->realized = 1;
    emu_window_geometry(k->native, 0, 0, k->w, k->h);
    if (native) *native = k->native;
    emu_log("kdRealizeWindow(%p) -> native %#lx %dx%d \"%s\"", (void *)k, k->native, k->w, k->h, k->caption);
    return 0;
}
int kdDestroyWindow(KDWindow *k) { emu_log("kdDestroyWindow(%p)", (void *)k); free(k); return 0; }
int kdGetError(void) { int e = kd_err; kd_err = 0; return e; }
const void *kdWaitEvent(long long timeout) {          /* no input events from KD; sleep a little and report none */
    long long us = timeout < 0 ? 100000 : timeout / 1000;
    if (us > 100000) us = 100000;
    if (us > 0) usleep((useconds_t)us);
    kd_err = 0;
    return NULL;
}
int kdSetZoneNV(int a, int b, int c, int d) { emu_log("kdSetZoneNV(%d, %d, %d, %d)", a, b, c, d); return 0; }
int kdInitializeNV(void) { emu_log("kdInitializeNV()"); return 0; }
