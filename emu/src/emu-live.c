/* emu-live - live display/input bridge for the NBT emulator (guest side, QNX 6.5).
 *   emu-live [disk] [serial]     defaults: /dev/hd1 /dev/ser2
 * Frames: the HMI's EGL (emu_display.c, EMU_LIVE=1) publishes the composed 1280x480 screen as RGB565 in
 *   /dev/shmem/emu-live.fb  (header struct lfb + pixels).  Every new frame is copied onto the raw "live disk":
 *     sector 0      header: "NBTL" u32 seq, u16 w, u16 h, u32 slot, u32 frames, u32 fmt(565)
 *     0x10000       slot 0 pixels (w*h*2)
 *     0x10000+2MB   slot 1 pixels
 *   pixels first, then the header naming the finished slot, so the Windows viewer never sees a torn frame.
 * Audio: emu-ioamp mixes all audio to 48 kHz s16 stereo in the ring /dev/shmem/emu-audio; new frames are copied
 *   to the live disk:  0x500000 header sector "NBTA" u32 rate, u32 ringframes, u32 wpos (frames written in total)
 *                      +16 u32 n, +20 u16 label[n]: active audio connections (emu-jacinto HSCT labels)
 *                      0x510000 ring data (AUD_FRAMES * 4 bytes), frame i at (i % AUD_FRAMES)
 * Input: text lines from the serial port (QEMU tcp chardev <- viewer) are appended to /dev/shmem/emu-sipc-in,
 *   i.e. they are emu-jacinto commands: ROT n | PUSH | KEY x | TILT d | raw MOST lines.
 */
#include <sys/platform.h>
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <termios.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>

struct lfb { char magic[4]; volatile uint32_t seq; uint16_t w, h; uint32_t pad[5]; };   /* 32 bytes, then pixels */
#define SLOT0 0x10000
#define SLOTSZ 0x200000

void *__memcpy_chk(void *d, const void *s, size_t n, size_t m) { (void)m; return memcpy(d, s, n); }
void *__memset_chk(void *d, int c, size_t n, size_t m) { (void)m; return memset(d, c, n); }

static const char *serdev = "/dev/ser2";
static int dfd = -1;
#define AUD_HDR 0x500000
#define AUD_DATA 0x510000
#define AUD_FRAMES 0x40000            /* 1 MB on the disk, ~5.4 s */
struct ring { uint32_t magic, rate, size, wpos; int16_t data[]; };

static void *audio(void *arg) {
    struct ring *r = NULL; uint32_t rd = 0, out = 0; static unsigned char hdr[512];
    static int16_t blk[2 * 48000];
    (void)arg;
    for (;;) {
        usleep(20000);
        if (!r) {
            int f = shm_open("/emu-audio", O_RDONLY, 0); struct ring h;
            if (f < 0) continue;
            if (read(f, &h, sizeof h) != sizeof h || h.magic != 0x41554431) { close(f); continue; }
            r = mmap(NULL, sizeof h + (size_t)h.size * 4, PROT_READ, MAP_SHARED, f, 0); close(f);
            if (r == MAP_FAILED) { r = NULL; continue; }
            rd = r->wpos; fprintf(stderr, "emu-live: audio ring %u frames @ %u Hz\n", r->size, r->rate);
        }
        uint32_t w = r->wpos, n = w - rd, i;
        if (!n) continue;
        if (n > r->size / 2) { rd = w - r->size / 2; n = r->size / 2; }
        if (n > 48000) n = 48000;
        n &= ~127u;                        /* whole 512-byte sectors only */
        if (!n) continue;
        for (i = 0; i < n; i++) { uint32_t p = (rd + i) % r->size; blk[2 * i] = r->data[2 * p]; blk[2 * i + 1] = r->data[2 * p + 1]; }
        rd += n;
        /* write into the disk ring (sector aligned: write whole 512-byte sectors around the range) */
        {
            uint32_t start = out % AUD_FRAMES, first = AUD_FRAMES - start < n ? AUD_FRAMES - start : n;
            pwrite(dfd, blk, first * 4, AUD_DATA + (off_t)start * 4);
            if (first < n) pwrite(dfd, blk + 2 * first, (n - first) * 4, AUD_DATA);
            out += n;
        }
        memset(hdr, 0, sizeof hdr); memcpy(hdr, "NBTA", 4);
        { uint32_t v = r->rate; memcpy(hdr + 4, &v, 4); v = AUD_FRAMES; memcpy(hdr + 8, &v, 4); memcpy(hdr + 12, &out, 4); }
        {   /* active audio connections (emu-jacinto's HighSyncConnectionTable labels, /dev/shmem/emu-audio-source):
             * +16 u32 count, +20 u16 label[count] (max 16) - the viewer mixes host audio in for the AUX label */
            static uint16_t lab[16]; static uint32_t nlab; static int tick;
            if (tick++ % 10 == 0) {
                FILE *f = fopen("/dev/shmem/emu-audio-source", "r"); char line[256]; nlab = 0;
                if (f) { if (fgets(line, sizeof line, f)) { char *p = line, *e; unsigned long x;
                            while (nlab < 16 && (x = strtoul(p, &e, 0), e != p)) { lab[nlab++] = (uint16_t)x; p = e; } }
                         fclose(f); }
            }
            memcpy(hdr + 16, &nlab, 4); memcpy(hdr + 20, lab, nlab * 2);
        }
        pwrite(dfd, hdr, 512, AUD_HDR);
    }
    return NULL;
}

/* GL command stream (SGL_REMOTE=1 in the HMI, graphics/sgl/sgl_remote.c): /dev/shmem/emu-gl -> live disk ring
 *   GL_HDR   sector: "NBTG" u32 session, u32 wpos (bytes written to the disk ring in this session), u32 ring size
 *   GL_DATA  ring data; byte i of the session at GL_DATA + i % GL_RING
 * The host acknowledges what it has read with "GLACK <bytes>" lines on the serial port; emu-live never gets more than
 * GL_RING - 1 MB ahead of the acknowledged position (the HMI then waits on its own shared-memory ring). */
#define GL_HDR 0x700000
#define GL_DATA 0x1000000
#define GL_RING (96u << 20)
struct glring { char magic[4]; uint32_t session, size; volatile uint32_t wpos, rpos, flags; uint32_t pad[122]; uint8_t data[]; };
static volatile uint32_t gl_ack, gl_ack_session;
static void *glfwd(void *arg) {
    struct glring *r = NULL; uint32_t session = 0, out = 0; static unsigned char hdr[512]; unsigned char *tmp = malloc(1 << 20);
    (void)arg;
    for (;;) {
        if (!r) {
            int f = open("/dev/shmem/emu-gl", O_RDWR); struct glring h;
            if (f < 0) { usleep(200000); continue; }
            if (read(f, &h, sizeof h) != sizeof h || memcmp(h.magic, "NBTG", 4)) { close(f); usleep(200000); continue; }
            r = mmap(NULL, sizeof h + h.size, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); close(f);
            if (r == MAP_FAILED) { r = NULL; usleep(200000); continue; }
            fprintf(stderr, "emu-live: GL stream ring %u bytes\n", r->size);
        }
        if (r->session != session) {                         /* new HMI process: new session on the disk too */
            session = r->session; out = 0; gl_ack = 0; gl_ack_session = session;
            memset(hdr, 0, sizeof hdr); memcpy(hdr, "NBTG", 4); memcpy(hdr + 4, &session, 4); memcpy(hdr + 8, &out, 4);
            { uint32_t v = GL_RING; memcpy(hdr + 12, &v, 4); }
            pwrite(dfd, hdr, 512, GL_HDR);
            fprintf(stderr, "emu-live: GL session %08x\n", session);
        }
        {
            uint32_t w = r->wpos, avail = (w - r->rpos) & ~511u, n, room;
            room = GL_RING - (1u << 20) - (out - gl_ack);
            if ((int32_t)room < 0) room = 0;
            n = avail < (1u << 20) ? avail : (1u << 20);
            if (n > (room & ~511u)) n = room & ~511u;
            if (!n) { usleep(avail ? 1000 : 2000); continue; }
            {   uint32_t ro = r->rpos % r->size, first = r->size - ro < n ? r->size - ro : n;
                memcpy(tmp, r->data + ro, first); if (first < n) memcpy(tmp + first, r->data, n - first); }
            {   uint32_t o = out % GL_RING, first = GL_RING - o < n ? GL_RING - o : n;
                pwrite(dfd, tmp, first, GL_DATA + (off_t)o);
                if (first < n) pwrite(dfd, tmp + first, n - first, GL_DATA); }
            __sync_synchronize();
            r->rpos += n; out += n;
            memcpy(hdr + 8, &out, 4);
            pwrite(dfd, hdr, 512, GL_HDR);
        }
    }
    return NULL;
}

/* HUD_Terminal telegrams (emu-jacinto's /dev/shmem/emu-hud ring, records u32 len|tx<<31 + telegram) mirrored 1:1:
 *   HUD_HDR  sector: "NBTH" u32 wpos (bytes written in total), u32 ring size, u32 session
 *   HUD_DATA ring data, byte i at HUD_DATA + i % size (same layout as the shared-memory ring) */
#define HUD_HDR 0x680000
#define HUD_DATA 0x690000
struct hring { uint32_t magic, size; volatile uint32_t wpos; uint32_t pad; unsigned char d[]; };
static void *hudfwd(void *arg) {
    struct hring *r = NULL; uint32_t done = 0, session = 0; static unsigned char hdr[512];
    (void)arg;
    for (;;) {
        usleep(20000);
        if (!r) {
            int f = shm_open("/emu-hud", O_RDONLY, 0); struct hring h;
            if (f < 0) continue;
            if (read(f, &h, sizeof h) != sizeof h || h.magic != 0x31445548 || h.size > (1u << 20)) { close(f); continue; }
            r = mmap(NULL, sizeof h + h.size, PROT_READ, MAP_SHARED, f, 0); close(f);
            if (r == MAP_FAILED) { r = NULL; continue; }
            session = (uint32_t)time(NULL); done = 0;
            fprintf(stderr, "emu-live: HUD ring %u bytes\n", r->size);
        }
        {
            uint32_t w = r->wpos, sz = r->size;
            if (w == done) continue;
            if (w - done > sz) done = w - sz;
            {   uint32_t a = done & ~511u, e = (w + 511) & ~511u, pos;
                static unsigned char sec[512];
                for (pos = a; pos != e; pos += 512) {
                    uint32_t o = pos % sz, i;
                    for (i = 0; i < 512; i++) sec[i] = r->d[(o + i) % sz];
                    pwrite(dfd, sec, 512, HUD_DATA + (off_t)o);
                }
            }
            done = w;
            memset(hdr, 0, sizeof hdr); memcpy(hdr, "NBTH", 4); memcpy(hdr + 4, &w, 4); memcpy(hdr + 8, &sz, 4); memcpy(hdr + 12, &session, 4);
            pwrite(dfd, hdr, 512, HUD_HDR);
        }
    }
    return NULL;
}

static void *input(void *arg) {
    (void)arg;
    for (;;) {
        int fd = open(serdev, O_RDWR);
        if (fd < 0) { sleep(1); continue; }
        struct termios t;
        if (tcgetattr(fd, &t) == 0) {
            t.c_iflag &= ~(IXON | IXOFF | ICRNL | INLCR | IGNCR | ISTRIP | BRKINT);
            t.c_oflag &= ~OPOST;
            t.c_lflag &= ~(ICANON | ECHO | ECHOE | ECHOK | ECHONL | ISIG | IEXTEN);
            t.c_cflag &= ~(IHFLOW | OHFLOW);
            t.c_cc[VMIN] = 1; t.c_cc[VTIME] = 0;
            tcsetattr(fd, TCSANOW, &t);
        }
        fprintf(stderr, "emu-live: input on %s\n", serdev);
        char line[2200]; int n = 0; char c;
        while (read(fd, &c, 1) == 1) {
            if (c == '\r') continue;
            if (c != '\n') { if (n < (int)sizeof line - 2) line[n++] = c; continue; }
            if (!n) continue;
            if (n > 6 && !memcmp(line, "GLACK ", 6)) {           /* host has read this many GL stream bytes */
                line[n] = 0; gl_ack = (uint32_t)strtoul(line + 6, NULL, 10); n = 0; continue;
            }
            if (n == 4 && !memcmp(line, "TONE", 4)) {       /* viewer's sound check: 2 s 440 Hz through liba2i/emu-ioamp */
                system("LD_LIBRARY_PATH=/opt/sys/lib:/boot/lib:/lib /boot/bin/emu-a2itest input_stereo_9 2 48000 440 >/dev/null 2>&1 &");
                n = 0; continue;
            }
            line[n++] = '\n';
            int o = open("/dev/shmem/emu-sipc-in", O_WRONLY | O_CREAT | O_APPEND, 0666);
            if (o >= 0) { write(o, line, n); close(o); }
            line[n - 1] = 0; fprintf(stderr, "emu-live: cmd %s\n", line);
            n = 0;
        }
        close(fd); sleep(1);
    }
    return NULL;
}

int main(int argc, char **argv) {
    const char *disk = argc > 1 ? argv[1] : "/dev/hd1";
    if (argc > 2) serdev = argv[2];
    pthread_t th; pthread_create(&th, NULL, input, NULL);
    dfd = open(disk, O_RDWR | O_SYNC);
    if (dfd < 0) { fprintf(stderr, "emu-live: %s: %s\n", disk, strerror(errno)); return 1; }
    struct lfb *fb = NULL; size_t fbsz = 0; uint32_t last = 0, frames = 0, slot = 0;
    unsigned char *buf = NULL; static unsigned char hdr[512];
    fprintf(stderr, "emu-live: frames -> %s\n", disk);
    { pthread_t ta; pthread_create(&ta, NULL, audio, NULL); }
    { pthread_t tg; pthread_create(&tg, NULL, glfwd, NULL); }
    { pthread_t th2; pthread_create(&th2, NULL, hudfwd, NULL); }
    for (;;) {
        usleep(8000);
        if (!fb) {
            int f = open("/dev/shmem/emu-live.fb", O_RDONLY);
            if (f < 0) continue;
            struct lfb h; if (read(f, &h, sizeof h) != sizeof h || memcmp(h.magic, "NBTL", 4)) { close(f); continue; }
            fbsz = sizeof h + (size_t)h.w * h.h * 2;
            fb = mmap(NULL, fbsz, PROT_READ, MAP_SHARED, f, 0); close(f);
            if (fb == MAP_FAILED) { fb = NULL; continue; }
            buf = malloc(((size_t)h.w * h.h * 2 + 511) & ~511u);
            fprintf(stderr, "emu-live: frame buffer %ux%u\n", h.w, h.h);
        }
        uint32_t s = fb->seq;
        if (s == last || (s & 1)) continue;                  /* odd = being written */
        size_t px = (size_t)fb->w * fb->h * 2;
        memcpy(buf, (const char *)fb + sizeof *fb, px);
        if (fb->seq != s) continue;                          /* changed while copying: take the next one */
        last = s; slot ^= 1; frames++;
        if (pwrite(dfd, buf, (px + 511) & ~511u, SLOT0 + (off_t)slot * SLOTSZ) < 0) { perror("emu-live: write"); continue; }
        memset(hdr, 0, sizeof hdr); memcpy(hdr, "NBTL", 4);
        memcpy(hdr + 4, &frames, 4); memcpy(hdr + 8, &fb->w, 2); memcpy(hdr + 10, &fb->h, 2);
        memcpy(hdr + 12, &slot, 4); memcpy(hdr + 16, &frames, 4); { uint32_t fmt = 565; memcpy(hdr + 20, &fmt, 4); }
        pwrite(dfd, hdr, 512, 0); fsync(dfd);
    }
}
