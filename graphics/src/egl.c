#include <EGL/egl.h>
#include <unistd.h>
#include "trace.h"
long emu_draw_count(void);
static EGLSurface cur_draw; static EGLContext cur_ctx;
static void log_attribs(const char *w, const EGLint *a){ char b[512]; int n=0; b[0]=0; while(a && *a!=EGL_NONE && n<480){ n+=sprintf(b+n,"0x%x=%d ",a[0],a[1]); a+=2; } emu_log("%s attribs: %s", w, b); }
EGLAPI EGLint EGLAPIENTRY eglGetError(void){ return EGL_SUCCESS; }
EGLAPI EGLDisplay EGLAPIENTRY eglGetDisplay(EGLNativeDisplayType d){ emu_log("eglGetDisplay(%p)", (void*)d); return (EGLDisplay)1; }
EGLAPI EGLBoolean EGLAPIENTRY eglInitialize(EGLDisplay d, EGLint *ma, EGLint *mi){ if(ma)*ma=1; if(mi)*mi=4; emu_log("eglInitialize"); return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglTerminate(EGLDisplay d){ emu_log("eglTerminate"); return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglBindAPI(EGLenum a){ emu_log("eglBindAPI(0x%x)", a); return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglChooseConfig(EGLDisplay d, const EGLint *al, EGLConfig *c, EGLint cs, EGLint *n){
  log_attribs("eglChooseConfig", al); if(c && cs>0) c[0]=(EGLConfig)1; if(n) *n=1; return EGL_TRUE; }
EGLAPI EGLContext EGLAPIENTRY eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext sh, const EGLint *al){
  static int n; log_attribs("eglCreateContext", al); emu_log("  -> ctx %d (share %p)", n+1, sh); return (EGLContext)(long)(0x100+ ++n); }
EGLAPI EGLBoolean EGLAPIENTRY eglDestroyContext(EGLDisplay d, EGLContext c){ emu_log("eglDestroyContext(%p)", c); return EGL_TRUE; }
EGLAPI EGLSurface EGLAPIENTRY eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *al){
  static int n; log_attribs("eglCreateWindowSurface", al); emu_log("  window %p -> surface %d", (void*)w, n+1); return (EGLSurface)(long)(0x200+ ++n); }
EGLAPI EGLBoolean EGLAPIENTRY eglDestroySurface(EGLDisplay d, EGLSurface s){ emu_log("eglDestroySurface(%p)", s); return EGL_TRUE; }
EGLAPI EGLBoolean EGLAPIENTRY eglMakeCurrent(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c){ emu_log("eglMakeCurrent(draw %p, read %p, ctx %p)", dr, rd, c); cur_draw=dr; cur_ctx=c; return EGL_TRUE; }
EGLAPI EGLContext EGLAPIENTRY eglGetCurrentContext(void){ return cur_ctx; }
EGLAPI EGLDisplay EGLAPIENTRY eglGetCurrentDisplay(void){ return (EGLDisplay)1; }
EGLAPI EGLSurface EGLAPIENTRY eglGetCurrentSurface(EGLint w){ return cur_draw; }
EGLAPI EGLBoolean EGLAPIENTRY eglSwapBuffers(EGLDisplay d, EGLSurface s){
  long dc=emu_draw_count(); emu_frame++;
  if (emu_frame<=5 || emu_frame%50==0) emu_log("eglSwapBuffers(%p) frame %d, %ld draws", s, emu_frame, dc);
  usleep(16000); return EGL_TRUE; }
