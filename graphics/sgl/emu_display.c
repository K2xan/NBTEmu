/* emu_display.c - frame output for the emulator: writes presented frames to disk as PPM.
 * Environment:
 *   EMU_FRAMEDUMP=1,5,100   frame numbers to write (default: 1,10,50,200)
 *   /dev/shmem/emu-snap     on-demand: file holding a number N; the next frame is written as frame_9NNN.ppm
 *   EMU_LIVE=1              publish every changed screen as RGB565 in /dev/shmem/emu-live.fb (read by emu-live)
 *   EMU_FRAMEDIR=/fs/sda1   output directory; files are frame_NNNN.ppm (top row first)
 * Frames are composed into a 1280x480 screen image at their window position first.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <time.h>

extern void emu_log(const char *fmt, ...);
#define DW 1280
#define DH 480
static uint32_t screen[DW * DH];

static int wanted(int frame) {
    const char *s = getenv("EMU_FRAMEDUMP");
    char buf[256], *t;
    if (!s) s = "1,10,50,200";
    strncpy(buf, s, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (t = strtok(buf, ","); t; t = strtok(NULL, ",")) if (atoi(t) == frame) return 1;
    return 0;
}

struct lfb { char magic[4]; volatile uint32_t seq; uint16_t w, h; uint32_t pad[5]; };
static uint32_t screen_hash, screen_changes;
static void hash_screen(int frame) {
    static uint32_t last = 1; uint32_t h = 2166136261u; int i;
    for (i = 0; i < DW * DH; i++) h = (h ^ screen[i]) * 16777619u;
    screen_hash = h;
    if (h != last) {
        struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
        screen_changes++;
        if (screen_changes < 400) emu_log("screen changed at %.3f (frame %d)", t.tv_sec + t.tv_nsec * 1e-9, frame);
    }
    last = h;
}
static void live_publish(void) {
    static struct lfb *fb; static int state; static uint32_t lasth = 1;
    if (state < 0) return;
    if (!state) {
        const char *e = getenv("EMU_LIVE"); size_t sz = sizeof *fb + DW * DH * 2; int f;
        if (!e || *e != '1') { state = -1; return; }
        f = open("/dev/shmem/emu-live.fb", O_RDWR | O_CREAT, 0666);
        if (f < 0 || ftruncate(f, sz)) { emu_log("live: shm failed"); state = -1; return; }
        fb = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); close(f);
        if (fb == MAP_FAILED) { state = -1; return; }
        fb->w = DW; fb->h = DH; fb->seq = 0; memcpy(fb->magic, "NBTL", 4); state = 1;
        emu_log("live: publishing frames in /dev/shmem/emu-live.fb");
    }
    {   uint16_t *d = (uint16_t *)(fb + 1); uint32_t h = screen_hash; int i;
        if (h == lasth) return;                                                 /* only publish changed screens */
        lasth = h;
        fb->seq++;                                        /* odd: writing */
        for (i = 0; i < DW * DH; i++) { uint32_t p = screen[i]; d[i] = (uint16_t)(((p & 0xf8) << 8) | ((p >> 5) & 0x7e0) | ((p >> 19) & 0x1f)); }
        fb->seq++;                                        /* even: complete */
    }
}

void emu_present(const uint32_t *px, int w, int h, int x, int y, int frame) {
    int row, col;
    if (frame <= 3) emu_log("emu_present: frame %d %dx%d at %d,%d px=%p EMU_FRAMEDUMP=%s want=%d", frame, w, h, x, y, (void *)px,
                            getenv("EMU_FRAMEDUMP") ? getenv("EMU_FRAMEDUMP") : "(unset)", wanted(frame));
    if (!px) return;
    for (row = 0; row < h; row++) {          /* surface row 0 is the bottom (GL); screen row 0 is the top */
        int sy = y + (h - 1 - row);
        const uint32_t *src = px + (size_t)row * w;
        if (sy < 0 || sy >= DH) continue;
        for (col = 0; col < w; col++) {
            int sx = x + col;
            if (sx >= 0 && sx < DW) screen[sy * DW + sx] = src[col];
        }
    }
    hash_screen(frame);
    live_publish();
    int snap = -1;
    {   FILE *sf = fopen("/dev/shmem/emu-snap", "r");
        if (sf) { if (fscanf(sf, "%d", &snap) != 1) snap = 0; fclose(sf); remove("/dev/shmem/emu-snap"); }
    }
    if (snap >= 0 || wanted(frame)) {
        const char *dir = getenv("EMU_FRAMEDIR");
        if (snap >= 0) { emu_log("snap %d at frame %d", snap, frame); frame = 9000 + snap % 1000; }
        char path[256]; FILE *f; int i;
        snprintf(path, sizeof path, "%s/frame_%04d.ppm", dir ? dir : "/fs/sda1", frame);
        f = fopen(path, "wb");
        if (!f) { emu_log("frame dump %s failed", path); return; }
        fprintf(f, "P6 %d %d 255\n", DW, DH);
        for (i = 0; i < DW * DH; i++) { uint32_t p = screen[i]; fputc(p & 255, f); fputc((p >> 8) & 255, f); fputc((p >> 16) & 255, f); }
        fclose(f);
        emu_log("frame %d written to %s", frame, path);
    }
}
