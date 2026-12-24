/* sgl_remote.h - GL command stream for host-GPU rendering (see sgl_remote.c, runner/ui/glreplay.js) */
#ifndef SGL_REMOTE_H
#define SGL_REMOTE_H
#include <stdarg.h>
#include <stdint.h>

enum {   /* opcodes - keep in sync with runner/ui/glreplay.js */
    REM_NOP = 0, REM_ENABLE = 1, REM_DISABLE = 2, REM_VIEWPORT = 3, REM_SCISSOR = 4, REM_DEPTHRANGE = 5,
    REM_CLEARCOLOR = 6, REM_CLEARDEPTH = 7, REM_CLEARSTENCIL = 8, REM_CLEAR = 9, REM_COLORMASK = 10, REM_DEPTHMASK = 11,
    REM_DEPTHFUNC = 12, REM_BLENDFUNC = 13, REM_BLENDEQ = 14, REM_BLENDCOLOR = 15, REM_CULLFACE = 16, REM_FRONTFACE = 17,
    REM_LINEWIDTH = 18, REM_POLYOFFSET = 19, REM_STENCILFUNC = 20, REM_STENCILMASK = 21, REM_STENCILOP = 22,
    REM_BINDBUFFER = 30, REM_BUFFERDATA = 31, REM_BUFFERSUBDATA = 32, REM_DELBUFFER = 33,
    REM_ACTIVETEX = 40, REM_BINDTEX = 41, REM_TEXPARAM = 42, REM_TEXIMAGE = 43, REM_TEXSUBIMAGE = 44, REM_DELTEX = 45,
    REM_GENMIPMAP = 46, REM_COPYTEXIMAGE = 47, REM_COPYTEXSUB = 48,
    REM_BINDRB = 50, REM_RBSTORAGE = 51, REM_DELRB = 52, REM_BINDFB = 53, REM_FBTEX = 54, REM_FBRB = 55, REM_DELFB = 56,
    REM_SHADER = 60, REM_SHADERBIN = 61, REM_DELSHADER = 62, REM_PROGRAM = 63, REM_ATTACH = 64, REM_DETACH = 65,
    REM_LINK = 66, REM_USEPROGRAM = 67, REM_DELPROGRAM = 68,
    REM_UNIFORMF = 70, REM_UNIFORMI = 71, REM_UNIFORMMAT = 72,
    REM_VATTRIB = 80, REM_ENABLEVA = 81, REM_DISABLEVA = 82, REM_VAPTR = 83, REM_CLIENTARRAY = 84,
    REM_DRAWARRAYS = 90, REM_DRAWELEMENTS = 91,
    REM_SWAP = 100, REM_SURFACE = 101, REM_MARK = 103
};

extern int sgl_remote;
extern int sgl_remote_sw;     /* SGL_REMOTE_SW=1: also render in software (debug: compare / find missing behaviour) */
struct sgl_ctx; struct sgl_program_s;
int sgl_remote_init(void);
void sgl_rem_cmd(int op, int n, const uint32_t *w);
void sgl_rem_cmdv(int op, int n, ...);
uint32_t sgl_rem_f(float f);
void sgl_rem_blob(int op, int n, const uint32_t *w, const void *data, size_t bytes);
void sgl_rem_str(int op, int n, const uint32_t *w, const char *s);
void sgl_rem_flush(void);
void sgl_rem_swap(int surface);
#define REMF(x) sgl_rem_f((float)(x))
#define REM(...) do { if (sgl_remote) sgl_rem_cmdv(__VA_ARGS__); } while (0)
#endif
