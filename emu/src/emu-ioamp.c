/*
 * emu-ioamp - stands in for /dev/io-amp, the audio sink of the NBT (in the car it is the USB link to the
 * Jacinto/amplifier, served by devu-cdc_tcm-io_amp).  All audio of the HU (MME media playback via
 * a2i_writer / libNmeAudioDevice, gongs and speech via libasound) goes through liba2i_client.so, which
 * talks to this server:
 *
 *   open("/dev/io-amp/<device>")                       e.g. input_stereo_0, input_mono_3
 *   devctl 0x25 (from, 0x18)  version/device info       {u32 version 0x02xxxxxx, u32, u32 numCh, u32 frameSize, ...}
 *   devctl 0x24 (from, 0x18)  device info                {u32 DevType 0=output, u32 numCh, u32 frameSize}
 *   devctl 0x14 (to/from 0x50) create shared memory     in {u32 size, u32 mode}  out {.., char name[64] @8, u32 id @0x48}
 *   devctl 0x18 (to, 4)       attach shm to device      {u32 id}
 *   devctl 0x17 (to, 0x18)    audio format              {u32 id, devType, numCh, rate?, ...}   (logged)
 *   devctl 0x1c (to, 0x10)    pulse channel             {u32 id, coid, chid, pid}
 *   devctl 0x19 (to, 0x68)    WRITE_TRANSFER            {u32 id, 1, flags, 0, struct sigevent @0x10, .., u32 size @0x28?, u32 offset @0x2c?}
 *   devctl 0x1b/0x1f/0x1e/0x20/0x22/0x16/0x1d/0x23        start/stop, state, drain, pause/resume, clear, free, position
 * Every transfer is played in real time (mixed with the other devices, resampled to 48 kHz stereo) and, once
 * consumed, its sigevent is delivered back to the client (MsgDeliverEvent) so it can reuse the buffer.
 *
 * Output: 48 kHz s16 stereo into the shared ring /dev/shmem/emu-audio (struct ring below); emu-live copies it
 * to the live disk for the Windows viewer.  With EMU_AUDIO_DUMP=file the first EMU_AUDIO_DUMP_SECS seconds
 * are also written to a raw file (for test runs).   Log: EMU_IOAMP_LOG (default /fs/sda1/emu-ioamp.log).
 */
#include <sys/platform.h>
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <sys/procmgr.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <devctl.h>

#define OUT_RATE 48000
#define MAXDEV 16
#define MAXQ 64

static FILE *lf; static double t0;
static pthread_mutex_t loglock = PTHREAD_MUTEX_INITIALIZER;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int verbose = 1;
static void lg(const char *fmt, ...) {
    va_list ap; pthread_mutex_lock(&loglock);
    fprintf(lf, "%9.3f ", now() - t0); va_start(ap, fmt); vfprintf(lf, fmt, ap); va_end(ap); fflush(lf);
    pthread_mutex_unlock(&loglock);
}
static void lghex(const char *tag, const void *pv, int n) {
    const unsigned char *p = pv; char b[3 * 256 + 64]; int o = 0, i;
    for (i = 0; i < n && i < 256; i++) { o += sprintf(b + o, "%02x", p[i]); if (i % 4 == 3) b[o++] = ' '; }
    b[o] = 0; lg("    %s(%d): %s\n", tag, n, b);
}

/* ------------------------------------------------------------ output ring shared with emu-live */
struct ring { uint32_t magic, rate, size, wpos; int16_t data[]; };   /* size = frames (stereo), wpos counts frames */
#define RING_FRAMES (48000 * 2)
static struct ring *ring;
static int pos_frames;
static FILE *dumpf; static long dump_left; static int dump_armed;   /* the dump starts at the first non-silent sample */

/* ------------------------------------------------------------ devices */
typedef struct { uint32_t off, size; struct sigevent ev; int rcvid; uint32_t done; int has_ev; } xfer_t;
typedef struct dev {
    char name[64]; int used;
    /* stream state (one client per device at a time) */
    uint32_t shmid; char shmname[64]; void *shm; uint32_t shmsize; int shmfd;
    int ch, bytes, rate; int running, paused;
    xfer_t q[MAXQ]; int qh, qt;            /* queue head (playing) / tail */
    double pos;                            /* fractional read position (input frames) inside q[qh] */
    uint64_t played;                       /* output frames produced from this device (48 kHz) */
    uint64_t consumed;                     /* input bytes consumed (delivered transfers) */
    int last_rcvid;
    iofunc_attr_t attr;
} dev_t_;
static dev_t_ devs[MAXDEV];
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t next_shmid = 1;

static dev_t_ *dev_by_name(const char *n) {
    int i;
    for (i = 0; i < MAXDEV; i++) if (devs[i].used && !strcmp(devs[i].name, n)) return &devs[i];
    for (i = 0; i < MAXDEV; i++) if (!devs[i].used) {
        memset(&devs[i], 0, sizeof devs[i]); devs[i].used = 1; strncpy(devs[i].name, n, 63);
        devs[i].shmfd = -1; devs[i].ch = strstr(n, "mono") ? 1 : 2; devs[i].bytes = 2; devs[i].rate = 44100;
        iofunc_attr_init(&devs[i].attr, S_IFCHR | 0666, NULL, NULL);
        return &devs[i];
    }
    return NULL;
}

static void deliver(xfer_t *x) {
    if (x->has_ev && x->rcvid > 0) {
        if (MsgDeliverEvent(x->rcvid, &x->ev) == -1) lg("    MsgDeliverEvent failed: %s\n", strerror(errno));
    }
}

/* mixer: every 10 ms produce 480 output frames from all running devices */
static void *mixer(void *a) {
    int32_t acc[2 * 480 * 4]; int16_t out[2 * 480 * 4];
    double tnext = now();
    for (;;) {
        int n = 480, i, d;
        tnext += 0.010;
        { double w = tnext - now(); if (w > 0) usleep((useconds_t)(w * 1e6)); else if (w < -0.2) tnext = now(); }
        memset(acc, 0, sizeof acc);
        pthread_mutex_lock(&mx);
        for (d = 0; d < MAXDEV; d++) {
            dev_t_ *v = &devs[d]; double step;
            if (!v->used || !v->running || v->paused || !v->shm || v->qh == v->qt) continue;
            step = (double)v->rate / OUT_RATE;
            for (i = 0; i < n && v->qh != v->qt; i++) {
                xfer_t *x = &v->q[v->qh % MAXQ];
                uint32_t fsz = v->ch * v->bytes, frames = x->size / fsz, k = (uint32_t)v->pos;
                const int16_t *s;
                if (k >= frames) {                       /* transfer consumed: hand the buffer back */
                    v->consumed += x->size; deliver(x); v->qh++; v->pos -= frames; i--; continue;
                }
                s = (const int16_t *)((const char *)v->shm + x->off + k * fsz);
                if (x->off + (k + 1) * fsz <= v->shmsize && v->bytes == 2) {
                    acc[2 * i] += s[0]; acc[2 * i + 1] += v->ch > 1 ? s[1] : s[0];
                } else if (x->off + (k + 1) * fsz <= v->shmsize && v->bytes == 4) {   /* float32 (MME/io-nme) */
                    const float *s4 = (const float *)s; float l = s4[0], r = v->ch > 1 ? s4[1] : s4[0];
                    if (l != l) l = 0;
                    if (r != r) r = 0;                                                    /* NaN guard */
                    acc[2 * i] += (int32_t)(l * 32767.0f); acc[2 * i + 1] += (int32_t)(r * 32767.0f);
                }
                v->pos += step; v->played++;
            }
            /* a transfer that ended exactly at the block end */
            while (v->qh != v->qt) {
                xfer_t *x = &v->q[v->qh % MAXQ]; uint32_t frames = x->size / (v->ch * v->bytes);
                if ((uint32_t)v->pos < frames) break;
                v->consumed += x->size; deliver(x); v->qh++; v->pos -= frames;
            }
        }
        pthread_mutex_unlock(&mx);
        for (i = 0; i < 2 * n; i++) { int32_t s = acc[i]; out[i] = s > 32767 ? 32767 : s < -32768 ? -32768 : s; }
        if (ring) {
            uint32_t w = ring->wpos;
            for (i = 0; i < n; i++) { uint32_t p = (w + i) % RING_FRAMES; ring->data[2 * p] = out[2 * i]; ring->data[2 * p + 1] = out[2 * i + 1]; }
            __sync_synchronize(); ring->wpos = w + n;
        }
        if (dumpf && !dump_armed) for (i = 0; i < 2 * n && !dump_armed; i++) dump_armed = out[i] != 0;   /* skip leading silence */
        if (dumpf && dump_armed && dump_left > 0) { fwrite(out, 4, n, dumpf); dump_left -= n; if (dump_left <= 0) { fclose(dumpf); dumpf = NULL; lg("dump complete\n"); } }
    }
    return NULL;
}

/* ------------------------------------------------------------ resource manager */
static resmgr_connect_funcs_t cfuncs; static resmgr_io_funcs_t iofuncs; static iofunc_attr_t dirattr;

static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra) {
    const char *p = msg->connect.path; dev_t_ *v;
    if (!*p) return iofunc_open_default(ctp, msg, &dirattr, extra);
    pthread_mutex_lock(&mx); v = dev_by_name(p); pthread_mutex_unlock(&mx);
    if (!v) return ENOENT;
    lg("open %s (pid %d)\n", p, ctp->info.pid);
    return iofunc_open_default(ctp, msg, &v->attr, extra);
}
static dev_t_ *dev_of(iofunc_ocb_t *ocb) {
    int i; for (i = 0; i < MAXDEV; i++) if (devs[i].used && ocb->attr == &devs[i].attr) return &devs[i];
    return NULL;
}
static int io_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb) {
    dev_t_ *v = dev_of((iofunc_ocb_t *)ocb);
    if (v) {
        lg("close %s\n", v->name);
        pthread_mutex_lock(&mx);
        v->running = 0; v->qh = v->qt = 0; v->pos = 0;
        if (v->shm) { munmap(v->shm, v->shmsize); v->shm = NULL; }
        if (v->shmfd >= 0) { close(v->shmfd); v->shmfd = -1; }
        if (v->shmname[0]) shm_unlink(v->shmname);
        v->shmname[0] = 0;
        pthread_mutex_unlock(&mx);
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    int st, cmd = msg->i.dcmd & 0xff, nb = msg->i.nbytes; uint32_t *d = _DEVCTL_DATA(msg->i); dev_t_ *v;
    unsigned char in[0x80]; int outn = 0;
    if ((st = iofunc_devctl_default(ctp, msg, ocb)) != _RESMGR_DEFAULT) return st;
    v = dev_of((iofunc_ocb_t *)ocb);
    if (!v) return ENOTTY;
    memcpy(in, d, nb < (int)sizeof in ? nb : (int)sizeof in);
    if (verbose >= 2 || (cmd != 0x19 && cmd != 0x1d && cmd != 0x23)) { lg("devctl %s 0x%08x nb %d\n", v->name, msg->i.dcmd, nb); lghex("in", in, nb < 0x68 ? nb : 0x68); }
    pthread_mutex_lock(&mx);
    v->last_rcvid = ctp->rcvid;
    switch (cmd) {
    case 0x25:                                             /* version info */
        memset(d, 0, 0x18); d[0] = 0x02000000; d[2] = v->ch; d[3] = 1024; outn = 0x18; break;
    case 0x24:                                             /* A2I_Client_GetDeviceInformation (liba2i_client 0x68f8):
                                                            * {u32 DevType (0 = A2I_OUTPUT_DEVICE), u32 uNumChannels,
                                                            *  u32 uFrameSize} (libNmeAudioDevice logs these three) */
        memset(d, 0, 0x18); d[0] = 0; d[1] = v->ch; d[2] = v->ch * v->bytes; outn = 0x18; break;
    case 0x14: {                                           /* create the shared memory object */
        uint32_t size = in[0] | in[1] << 8 | in[2] << 16 | (uint32_t)in[3] << 24, id = next_shmid++;
        char nm[64]; snprintf(nm, sizeof nm, "/emu-ioamp-%u", id);
        if (v->shm) { munmap(v->shm, v->shmsize); v->shm = NULL; }
        if (v->shmfd >= 0) close(v->shmfd);
        v->shmfd = shm_open(nm, O_RDWR | O_CREAT, 0666);
        if (v->shmfd < 0 || ftruncate(v->shmfd, size) < 0) { lg("    shm %s: %s\n", nm, strerror(errno)); pthread_mutex_unlock(&mx); return EIO; }
        v->shm = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, v->shmfd, 0);
        if (v->shm == MAP_FAILED) { v->shm = NULL; pthread_mutex_unlock(&mx); return EIO; }
        v->shmsize = size; v->shmid = id; strcpy(v->shmname, nm); v->consumed = 0; v->played = 0;
        memset((char *)d + 8, 0, 64); strcpy((char *)d + 8, nm); d[0x48 / 4] = id; outn = 0x50;
        lg("    shm %s size %u id %u\n", nm, size, id);
        break; }
    case 0x17:                                             /* audio format: guessing the fields, log them */
        if (nb >= 0x18) {
            uint32_t *f = (uint32_t *)in;
            /* f[4]: bits 8..15 = rate index (seen: 8 = 44100, 9 = 48000), top byte 0x90 = sample format */
            static const int rates[] = { 5512, 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000 };
            unsigned ri = (f[4] >> 8) & 0xff; if (ri < sizeof rates / sizeof rates[0]) v->rate = rates[ri];
            if (f[3] == 1 || f[3] == 2) v->ch = f[3];
            /* f[2] = audioDataBitFormat (liba2i_client A2I_Client_Open 0x80ae: payload {.., bitFormat @+0x11c, numCh @+0x100,
             * rate @+0x108, ..}); io-nme sends 2 with uSizeOfSample 4 = float32 (checked against the decoded test MP3). The sample size itself is not sent. */
            v->bytes = f[2] == 2 ? 4 : 2;
            lg("    format: ch %d rate %d bytes %d (raw %u %u %u %u %u %u)\n", v->ch, v->rate, v->bytes, f[0], f[1], f[2], f[3], f[4], f[5]);
        }
        break;
    case 0x1e: v->running = 1; lg("    start\n"); break;
    case 0x1b: v->running = 0; v->qh = v->qt = 0; v->pos = 0; v->consumed = 0; lg("    stop\n"); break;   /* sent after drain, before close */
    case 0x22: v->paused = *(uint32_t *)in != 0; lg("    pause/resume -> paused %d\n", v->paused); break;
    case 0x19: {                                           /* WRITE_TRANSFER */
        uint32_t *f = (uint32_t *)in; xfer_t *x;
        if (v->qt - v->qh >= MAXQ) { lg("    queue full\n"); pthread_mutex_unlock(&mx); return EAGAIN; }
        x = &v->q[v->qt % MAXQ]; memset(x, 0, sizeof *x);
        x->off = f[0x28 / 4]; x->size = f[0x2c / 4];   /* seen: off = package * size, size = package size */
        memcpy(&x->ev, in + 0x10, sizeof x->ev); x->has_ev = x->ev.sigev_notify != 0; x->rcvid = ctp->rcvid;
        if (x->off >= v->shmsize || x->size > v->shmsize - x->off) {   /* field guess wrong? try the other order */
            uint32_t t = x->off; x->off = x->size; x->size = t;
        }
        if (verbose >= 2 || v->qt < 4) lg("    xfer #%d off 0x%x size %u ev notify %d\n", v->qt, x->off, x->size, x->ev.sigev_notify);
        v->qt++; if (!v->running) v->running = 1;
        break; }
    case 0x20: lg("    drain\n"); break;
    case 0x23: {                                           /* A2I_Client_Out_GetPosition: u64 = frames of the client's stream
                                                            * played (at ITS rate). io-nme's NmeAmr runs its clock from it and
                                                            * drops/skips on drift: 48 kHz output frames ran 8.8% fast and bytes
                                                            * far too fast ("drift 12147 - drop samples", jump to 17.8 s).
                                                            * EMU_IOAMP_POS=frames: old 48 kHz count */
        uint32_t fsz = v->ch * v->bytes; uint64_t p = fsz ? v->consumed / fsz : 0;
        if (v->qh != v->qt) { xfer_t *x = &v->q[v->qh % MAXQ]; uint32_t k = (uint32_t)v->pos;
            if (fsz && k * fsz < x->size) p += k; }
        if (pos_frames) p = v->played;
        memset(d, 0, 8); memcpy(d, &p, 8); outn = 8; break; }
    default: break;
    }
    pthread_mutex_unlock(&mx);
    memset(&msg->o, 0, sizeof msg->o); msg->o.ret_val = 0; msg->o.nbytes = outn;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + outn);
}

int main(int argc, char **argv) {
    dispatch_t *dpp; resmgr_attr_t rattr; dispatch_context_t *ctp; pthread_t th; const char *e;
    lf = fopen(getenv("EMU_IOAMP_LOG") ? getenv("EMU_IOAMP_LOG") : "/fs/sda1/emu-ioamp.log", "w"); if (!lf) lf = stderr;
    t0 = now(); if (getenv("EMU_IOAMP_VERBOSE")) verbose = atoi(getenv("EMU_IOAMP_VERBOSE"));
    {   int fd = shm_open("/emu-audio", O_RDWR | O_CREAT, 0666);
        size_t sz = sizeof(struct ring) + RING_FRAMES * 4;
        if (fd >= 0 && ftruncate(fd, sz) == 0) {
            ring = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (ring == MAP_FAILED) ring = NULL;
            if (ring) { ring->magic = 0x41554431; ring->rate = OUT_RATE; ring->size = RING_FRAMES; ring->wpos = 0; }
        }
    }
    pos_frames = (e = getenv("EMU_IOAMP_POS")) && !strcmp(e, "frames");
    if ((e = getenv("EMU_AUDIO_DUMP")) && *e) {
        dumpf = fopen(e, "wb");
        dump_left = (getenv("EMU_AUDIO_DUMP_SECS") ? atoi(getenv("EMU_AUDIO_DUMP_SECS")) : 20) * OUT_RATE;
    }
    if (!(dpp = dispatch_create())) { lg("dispatch_create failed\n"); return 1; }
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &iofuncs);
    cfuncs.open = io_open; iofuncs.devctl = io_devctl; iofuncs.close_ocb = io_close_ocb;
    iofunc_attr_init(&dirattr, S_IFDIR | 0777, NULL, NULL);
    memset(&rattr, 0, sizeof rattr); rattr.nparts_max = 2; rattr.msg_max_size = 4096;
    if (resmgr_attach(dpp, &rattr, "/dev/io-amp", _FTYPE_ANY, _RESMGR_FLAG_DIR, &cfuncs, &iofuncs, &dirattr) == -1) {
        lg("resmgr_attach: %s\n", strerror(errno)); return 1;
    }
    if (argc > 1 && !strcmp(argv[1], "-d"))      /* started by the starter as DETACHED_DAEMON */
        procmgr_daemon(0, PROCMGR_DAEMON_NOCHDIR | PROCMGR_DAEMON_NOCLOSE | PROCMGR_DAEMON_NODEVNULL);
    pthread_create(&th, NULL, mixer, NULL);
    lg("emu-ioamp ready\n");
    ctp = dispatch_context_alloc(dpp);
    for (;;) { if ((ctp = dispatch_block(ctp))) dispatch_handler(ctp); }
}
