#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <pthread.h>
#include <time.h>
int emu_frame = 0;
static FILE *lf; static pthread_mutex_t lm = PTHREAD_MUTEX_INITIALIZER;
void emu_log(const char *fmt, ...) {
  va_list ap; pthread_mutex_lock(&lm);
  if (!lf) { const char *p = getenv("EMU_GLTRACE"); lf = fopen(p ? p : "/fs/sda1/gltrace.log", "w"); if (!lf) lf = stderr; }
  fprintf(lf, "[%d|%d] ", emu_frame, (int)pthread_self());
  va_start(ap, fmt); vfprintf(lf, fmt, ap); va_end(ap); fputc('\n', lf); fflush(lf);
  pthread_mutex_unlock(&lm);
}
