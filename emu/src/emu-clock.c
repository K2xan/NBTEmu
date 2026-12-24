/* emu-clock : real time for the head unit, once it has started.
 * The boot image names only half of the timer's real frequency (runner/live.ps1, Set-Clocks), so the head unit's time runs twice
 * as fast while BMW's software starts with its many fixed waiting times.  This corrects the frequency in the system page and has the
 * kernel program its timer again.   emu-clock [show] */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
int main(int argc, char **argv) {
    struct qtime_entry *q = SYSPAGE_ENTRY(qtime), *w; off64_t pa; struct _clockperiod p, o; char *m; unsigned a;
    printf("emu-clock: rate %u scale %d load %u\n", (unsigned)q->timer_rate, (int)q->timer_scale, (unsigned)q->timer_load);
    if (argc > 1) return 0;
    if (ThreadCtl(1 /* _NTO_TCTL_IO of QNX 6.5 */, 0) == -1) { perror("emu-clock: ThreadCtl"); return 1; }
    if (mem_offset64(q, NOFD, 1, &pa, NULL) == -1) { perror("emu-clock: mem_offset64"); return 1; }
    a = (unsigned)pa & 0xfff; m = mmap_device_memory(0, 0x2000, PROT_READ | PROT_WRITE, 0, pa - a);
    if (m == MAP_FAILED) { perror("emu-clock: mmap"); return 1; }
    w = (struct qtime_entry *)(m + a);
    if (w->timer_rate != q->timer_rate || w->cycles_per_sec != q->cycles_per_sec) { printf("emu-clock: not the system page\n"); return 1; }
    if (w->timer_rate & 1 && w->timer_rate < 800000000) { w->timer_rate = w->timer_rate * 5; w->timer_scale--; }        /* half of it, exactly */
    else w->timer_rate /= 2;
    { int cpu0 = 1; if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(intptr_t)cpu0) == -1) perror("emu-clock: run on processor 0"); }      /* its timer is the clock */
    p.nsec = 2000000; p.fract = 0; if (ClockPeriod(CLOCK_REALTIME, &p, &o, 0) == -1) { perror("emu-clock: ClockPeriod"); return 1; }
    ClockPeriod(CLOCK_REALTIME, &o, NULL, 0);
    printf("emu-clock: rate %u scale %d load %u, tick %u ns\n", (unsigned)q->timer_rate, (int)q->timer_scale, (unsigned)q->timer_load, (unsigned)o.nsec);
    return 0;
}
