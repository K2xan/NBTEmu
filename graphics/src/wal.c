/* Harman WAL (window abstraction layer) client API, C implementation of the C++ methods (i386 Itanium ABI: this = 1st arg). */
#include "trace.h"
#include <EGL/egl.h>
#include <unistd.h>
#include <stdlib.h>
struct walapp { int zone; };
void emu_window_geometry(long native, int x, int y, int w, int h);   /* libEGL (sgl_egl.c) */
static struct { unsigned long id; long native; unsigned long x, y, w, h; int have; } win[16];
static int slot(unsigned long id){ int i; for(i=0;i<16;i++) if(win[i].have && win[i].id==id) return i; for(i=0;i<16;i++) if(!win[i].have){ win[i].have=1; win[i].id=id; return i; } return 0; }
void _ZN3wal15WalHmiInterfaceC1ERNS_11WalListenerE(void **self, void *listener){ *self=listener; emu_log("WalHmiInterface(listener=%p)", listener); }
void _ZN3wal15WalHmiInterfaceD1Ev(void **self){ emu_log("~WalHmiInterface"); }
int _ZN3wal15WalHmiInterface10setVisibleEmb(void **self, unsigned long id, int vis){ emu_log("WalHmi::setVisible(%lu, %d)", id, vis&0xff); return 0; }
int _ZN3wal15WalHmiInterface12processEventEv(void **self){ static int n; if(n++<3) emu_log("WalHmi::processEvent"); usleep(20000); return 0; }
int _ZN3wal15WalHmiInterface24setWindowPositionAndSizeEmmmmm(void **self, unsigned long id, unsigned long x, unsigned long y, unsigned long w, unsigned long h){ int k=slot(id); emu_log("WalHmi::setWindowPositionAndSize(%lu: %lu,%lu %lux%lu)", id,x,y,w,h);
  win[k].x=x; win[k].y=y; win[k].w=w; win[k].h=h; if(win[k].native) emu_window_geometry(win[k].native,x,y,w,h); return 0; }
int _ZN3wal15WalHmiInterface8setAlphaEmh(void **self, unsigned long id, int a){ emu_log("WalHmi::setAlpha(%lu, %d)", id, a&0xff); return 0; }
int _ZN3wal15WalHmiInterface9setZOrderEPKNS0_12OrderTypeDefEm(void **self, const unsigned long *order, unsigned long n){ emu_log("WalHmi::setZOrder(%p, n=%lu) first=%lu", order, n, n&&order?order[0]:0); return 0; }
void _ZN3wal23WalApplicationInterfaceC1Ev(void **self){ *self=calloc(1,sizeof(struct walapp)); emu_log("WalApplicationInterface()"); }
void _ZN3wal23WalApplicationInterfaceD1Ev(void **self){ emu_log("~WalApplicationInterface"); }
int _ZN3wal23WalApplicationInterface10selectZoneEm(void **self, unsigned long z){ ((struct walapp*)*self)->zone=z; emu_log("WalApp::selectZone(%lu)", z); return 0; }
int _ZN3wal23WalApplicationInterface12createWindowEmPvS1_PP8KDWindowPS1_PNS_11WalListenerE(void **self, unsigned long id, void *dpy, void *cfg, void **kdwin, void **out, void *listener){
  static int n; emu_log("WalApp::createWindow(id=%lu, dpy=%p, cfg=%p, listener=%p)", id, dpy, cfg, listener);
  *kdwin = (void*)(long)(0x300+ ++n);
  { int k=slot(id); win[k].native=(long)*kdwin; if(win[k].w) emu_window_geometry(win[k].native,win[k].x,win[k].y,win[k].w,win[k].h);
    else emu_window_geometry(win[k].native,0,0,1280,480); }
  *out = eglCreateWindowSurface((EGLDisplay)dpy, (EGLConfig)cfg, (EGLNativeWindowType)*kdwin, 0);
  return 0; }
