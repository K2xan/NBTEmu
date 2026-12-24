/* emu-gldrain: consumes the HMI's GL command stream (/dev/shmem/emu-gl, graphics/sgl/sgl_remote.c) without rendering it.
 * Stand-in for emu-live + the Windows window in headless performance runs (tests/st_perf.sh GPU=1): measures the
 * HMI's own speed in GPU-rendering mode.  Prints the stream rate every 10 s. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
struct glring { char magic[4]; uint32_t session, size; volatile uint32_t wpos, rpos, flags; uint32_t pad[122]; };
int main(void) {
    struct glring *r = NULL; uint32_t last = 0; int tick = 0;
    for (;;) {
        if (!r) {
            int f = open("/dev/shmem/emu-gl", O_RDWR); struct glring h;
            if (f < 0) { usleep(200000); continue; }
            if (read(f, &h, sizeof h) != sizeof h || memcmp(h.magic, "NBTG", 4)) { close(f); usleep(200000); continue; }
            r = mmap(NULL, sizeof h, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); close(f);
            if (r == MAP_FAILED) { r = NULL; continue; }
            fprintf(stderr, "emu-gldrain: draining GL stream (ring %u bytes)\n", r->size);
        }
        r->rpos = r->wpos;
        usleep(1000);
        if (++tick % 10000 == 0) { fprintf(stderr, "emu-gldrain: %u KB in 10 s\n", (r->wpos - last) >> 10); last = r->wpos; }
    }
}
