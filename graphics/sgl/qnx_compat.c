/* qnx_compat.c - C library functions gcc may emit that QNX 6.5's libm lacks.
 * gcc turns "sinf(x); cosf(x)" back into a sincosf() call even with -fno-builtin,
 * so these use the x87 fsincos instruction directly. */
void sincosf(float x, float *s, float *c) {
    long double sv, cv;
    __asm__("fsincos" : "=t"(cv), "=u"(sv) : "0"((long double)x));
    *s = (float)sv; *c = (float)cv;
}
void sincos(double x, double *s, double *c) {
    long double sv, cv;
    __asm__("fsincos" : "=t"(cv), "=u"(sv) : "0"((long double)x));
    *s = (double)sv; *c = (double)cv;
}
