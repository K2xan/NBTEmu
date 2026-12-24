/* sgl_os.h - the few OS services sgl uses: QNX on the target, POSIX shims for the Linux host build */
#ifndef SGL_OS_H
#define SGL_OS_H
#ifdef __QNXNTO__
#include <sys/neutrino.h>
#include <sys/syspage.h>
#define sgl_cycles() ClockCycles()
#define sgl_cps() (SYSPAGE_ENTRY(qtime)->cycles_per_sec)
#define sgl_ncpu() (_syspage_ptr->num_cpu)
#else
#include <time.h>
#include <unistd.h>
static inline uint64_t sgl_cycles(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
#define sgl_cps() 1000000000ull
#define sgl_ncpu() ((int)sysconf(_SC_NPROCESSORS_ONLN))
#endif
#endif
