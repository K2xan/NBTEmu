/* emu-prof: sampling profiler for one QNX process (no kernel support needed: /proc debug interface).
 *   emu-prof PID SECONDS INTERVAL_US OUT.bin [MAPS.txt]
 * Every INTERVAL_US the target is stopped (DCMD_PROC_STOP); for every thread that is RUNNING/READY or consumed CPU
 * since the previous sample a record is written; then the target is resumed (DCMD_PROC_RUN).
 *   record: u32 tid, u32 ip, u32 sp, u32 state, u32 cpu_us (CPU time since the last sample), u32 stack[32]
 * MAPS.txt: "vaddr size flags path" for every ELF mapping (DCMD_PROC_MAPDEBUG), for host-side symbolization
 * (tools/emu/profreport.py). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <devctl.h>
#include <sys/procfs.h>
#include <sys/mman.h>
#include <sys/states.h>

#define MAXT 256
#define NSTK 32
struct rec { unsigned tid, ip, sp, state, cpu_us, stk[NSTK]; };

static void dump_maps(int fd, const char *out) {
    FILE *f = fopen(out, "w"); int num = 0, i; procfs_mapinfo *mi;
    if (!f) return;
    if (devctl(fd, DCMD_PROC_MAPINFO, NULL, 0, &num) != EOK || num <= 0) { fprintf(f, "# MAPINFO failed\n"); fclose(f); return; }
    mi = calloc(num + 16, sizeof *mi);
    if (devctl(fd, DCMD_PROC_MAPINFO, mi, (num + 16) * sizeof *mi, &num) != EOK) { fprintf(f, "# MAPINFO failed (2)\n"); fclose(f); return; }
    for (i = 0; i < num; i++) {
        struct { procfs_debuginfo d; char pad[1024]; } dbg;
        memset(&dbg, 0, sizeof dbg); dbg.d.vaddr = mi[i].vaddr;
        if (!(mi[i].flags & MAP_ELF)) continue;
        if (devctl(fd, DCMD_PROC_MAPDEBUG, &dbg, sizeof dbg, 0) != EOK) continue;
        /* vaddr of the mapping, size, flags, link-time address of that segment (dbg.vaddr), object path */
        fprintf(f, "%08llx %08llx %08x %08llx %s\n", (unsigned long long)mi[i].vaddr, (unsigned long long)mi[i].size,
                (unsigned)mi[i].flags, (unsigned long long)dbg.d.vaddr, dbg.d.path);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    char path[64]; int fd, pid, us; double secs; FILE *out; struct timespec t0, t;
    static unsigned long long last[MAXT]; long nsamp = 0, nrec = 0;
    if (argc < 5) { fprintf(stderr, "usage: emu-prof PID SECONDS INTERVAL_US OUT.bin [MAPS.txt]\n"); return 1; }
    pid = atoi(argv[1]); secs = atof(argv[2]); us = atoi(argv[3]);
    snprintf(path, sizeof path, "/proc/%d/as", pid);
    if ((fd = open(path, O_RDWR)) < 0) { perror(path); return 1; }
    if (argc > 5) dump_maps(fd, argv[5]);
    if (!(out = fopen(argv[4], "wb"))) { perror(argv[4]); return 1; }
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        procfs_status st; procfs_run run; pthread_t tid;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if ((t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) * 1e-9 > secs) break;
        memset(&st, 0, sizeof st);
        if (devctl(fd, DCMD_PROC_STOP, &st, sizeof st, 0) != EOK) { perror("STOP"); break; }
        for (tid = 1; tid < MAXT; tid++) {
            struct rec r; unsigned long long cpu;
            memset(&st, 0, sizeof st); st.tid = tid;
            if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, 0) != EOK) break;
            tid = st.tid; if (tid >= MAXT) break;
            cpu = st.sutime - last[tid]; if (!last[tid]) cpu = 0; last[tid] = st.sutime;
            if (secs > 0 && cpu == 0 && st.state != STATE_RUNNING && st.state != STATE_READY && st.nsec_since_block != 0) continue;
            if (secs <= 0) fprintf(stderr, "tid %u state %u ip %08x syscall %d blocked-ns %llu\n", (unsigned)tid, st.state, (unsigned)st.ip, st.syscall, (unsigned long long)st.nsec_since_block);
            memset(&r, 0, sizeof r);
            r.tid = tid; r.ip = (unsigned)st.ip; r.sp = (unsigned)st.sp; r.state = st.state; r.cpu_us = (unsigned)(cpu / 1000);
            if (lseek(fd, (off_t)r.sp, SEEK_SET) != -1) read(fd, r.stk, sizeof r.stk);
            fwrite(&r, sizeof r, 1, out); nrec++;
        }
        memset(&run, 0, sizeof run);
#ifdef _DEBUG_RUN_CLRSIG
        run.flags = _DEBUG_RUN_CLRSIG | _DEBUG_RUN_CLRFLT;
#endif
        devctl(fd, DCMD_PROC_RUN, &run, sizeof run, 0);
        nsamp++;
        if (secs <= 0) break;                            /* SECONDS=0: one snapshot of every thread */
        usleep(us);
    }
    fclose(out); close(fd);
    fprintf(stderr, "emu-prof: %ld samples, %ld thread records\n", nsamp, nrec);
    return 0;
}
