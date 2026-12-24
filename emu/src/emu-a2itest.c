/* emu-a2itest: plays a test tone through the firmware's own liba2i_client.so (as a2i_writer does), to test
 * emu-ioamp without the whole media stack.   emu-a2itest [device] [seconds] [rate] [freq]          */
#include <sys/platform.h>
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <dlfcn.h>

typedef struct {                       /* A2I_Params as filled by a2i_writer (0x4c bytes) */
    uint32_t version, devType, gapMode, numPackages, sizeOfPackage, numChannels, sizeOfSample, sampleRate,
             muxType; const char *devId; uint32_t bufferFormat, r2c, bitFormat, writeTrigger, timeout, pad[4];
} a2i_params_t;
typedef int (*open_t)(void **, a2i_params_t *);
typedef int (*getbuf_t)(void *, void **, uint32_t *);
typedef int (*notify_t)(void *);
typedef int (*write_t)(void *, void *, uint32_t, uint32_t);
typedef int (*drain_t)(void *);
typedef int (*close_t)(void **);
typedef const char *(*err_t)(int);

int main(int argc, char **argv) {
    const char *dev = argc > 1 ? argv[1] : "input_stereo_0"; int secs = argc > 2 ? atoi(argv[2]) : 3;
    int rate = argc > 3 ? atoi(argv[3]) : 44100; double f = argc > 4 ? atof(argv[4]) : 440, ph = 0;
    void *h = dlopen("liba2i_client.so", RTLD_NOW), *hd = NULL; a2i_params_t p; int r, total, done = 0;
    open_t op; getbuf_t gb; notify_t nt; write_t wr; drain_t dr; close_t cl; err_t er;
    if (!h) { printf("a2itest: dlopen: %s\n", dlerror()); return 1; }
    op = (open_t)dlsym(h, "A2I_Client_Open"); gb = (getbuf_t)dlsym(h, "A2I_Client_GetBuffer");
    nt = (notify_t)dlsym(h, "A2I_Client_GetNotification"); wr = (write_t)dlsym(h, "A2I_Client_Out_Write");
    dr = (drain_t)dlsym(h, "A2I_Client_Out_Drain"); cl = (close_t)dlsym(h, "A2I_Client_Close");
    er = (err_t)dlsym(h, "A2I_Client_GetErrorDescription");
    memset(&p, 0, sizeof p);
    p.version = 0x02000000; p.devType = 0; p.gapMode = 1; p.numPackages = 8; p.sizeOfPackage = 4096;
    p.numChannels = 2; p.sizeOfSample = 2; p.sampleRate = rate; p.devId = dev; p.bufferFormat = 1;
    p.writeTrigger = 0x5555555; p.timeout = p.numPackages * p.sizeOfPackage * 2000 / (rate * 4);
    r = op(&hd, &p);
    printf("a2itest: open %s -> %d (%s) handle %p\n", dev, r, r ? er(r) : "ok", hd);
    if (r) return 1;
    total = secs * rate;
    while (done < total) {
        void *pkg = NULL; uint32_t sz = 0; int16_t *s; int n, i;
        r = gb(hd, &pkg, &sz);
        if (r == 0x14 || (r == 0 && !pkg)) { r = nt(hd); if (r) { printf("a2itest: notify -> %d %s\n", r, er(r)); break; } continue; }
        if (r) { printf("a2itest: getbuffer -> %d %s\n", r, er(r)); break; }
        if (!sz) sz = p.sizeOfPackage;
        n = sz / 4; s = pkg;
        for (i = 0; i < n; i++) { int16_t v = (int16_t)(8000 * sin(ph)); s[2 * i] = v; s[2 * i + 1] = v; ph += 2 * M_PI * f / rate; }
        r = wr(hd, pkg, n * 4, 0);
        if (r) { printf("a2itest: write -> %d %s\n", r, er(r)); break; }
        done += n;
        if (done < 4 * n || done % (rate / 2) < n) printf("a2itest: %d frames written\n", done);
    }
    printf("a2itest: drain -> %d\n", dr(hd));
    printf("a2itest: close -> %d\n", cl(&hd));
    return 0;
}
