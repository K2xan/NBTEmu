/* LD_PRELOAD shim: log every open()/fopen()/stat()/access() and its result to $EMU_OPENTRACE (default /fs/sda1/opentrace.log).
   Used to find which files a process looks for (coding files, persistence, ...). */
#define _GNU_SOURCE
#include <sys/platform.h>   /* QNX libc has no __*_chk: disable fortify */
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/mman.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <share.h>
#include <sys/stat.h>
static int lfd = -1;
static void *real(const char *n) {
    static void *h; void *f;
    if (!h) h = dlopen("libc.so.3", RTLD_LAZY);
    f = h ? dlsym(h, n) : NULL;
    if (!f) f = dlsym(RTLD_NEXT, n);
    return f;
}
static void lg(const char *what, const char *path, int res, int err) {
    char b[600]; int n;
    if (path && !strncmp(path, "/dev/shmem/emu-", 15)) return;   /* emulator control files: polled every frame */
    if (lfd < 0) {
        const char *f = getenv("EMU_OPENTRACE");
        lfd = sopen(f ? f : "/fs/sda1/opentrace.log", O_WRONLY | O_CREAT | O_APPEND, SH_DENYNO, 0666);   /* sopen: not interposed, no dlsym */
        if (lfd < 0) return;
    }
    n = snprintf(b, sizeof b, "%d %s %s -> %d%s%s\n", getpid(), what, path ? path : "(null)", res,
                 res < 0 ? " " : "", res < 0 ? strerror(err) : "");
    write(lfd, b, n > (int)sizeof b ? (int)sizeof b : n);
}
int open(const char *p, int fl, ...) {
    static int (*r)(const char *, int, ...); va_list ap; int m = 0, x, e;
    if (!r) r = (int (*)(const char *, int, ...))real("open");
    va_start(ap, fl); if (fl & O_CREAT) m = va_arg(ap, int); va_end(ap);
    x = r(p, fl, m); e = errno; lg("open", p, x, e); errno = e; return x;
}
FILE *fopen(const char *p, const char *mode) {
    static FILE *(*r)(const char *, const char *); FILE *f; int e;
    if (!r) r = (FILE *(*)(const char *, const char *))real("fopen");
    f = r(p, mode); e = errno; lg("fopen", p, f ? 0 : -1, e); errno = e; return f;
}
int stat(const char *p, struct stat *s) {
    static int (*r)(const char *, struct stat *); int x, e;
    if (!r) r = (int (*)(const char *, struct stat *))real("stat");
    x = r(p, s); e = errno; lg("stat", p, x, e); errno = e; return x;
}
int access(const char *p, int m) {
    static int (*r)(const char *, int); int x, e;
    if (!r) r = (int (*)(const char *, int))real("access");
    x = r(p, m); e = errno; lg("access", p, x, e); errno = e; return x;
}

/* ---- BMW OTF trace capture: enable trace level on every scope that is used and log the messages ----
   EMU_OTF=1 turns it on (warnings/errors are always logged).  Output goes to the same log, capped at 40 MB. */
static long logged;
static void lgs(const char *tag, const void *sc, const char *msg) {
    char b[1100]; int n;
    if (logged > (40L << 20)) return;
    if (lfd < 0) lg("otf-init", "-", 0, 0);
    if (lfd < 0) return;
    n = (tag[0] == 'M') ? snprintf(b, sizeof b, "%s [%s] %s\n", tag, (const char *)sc, msg) : snprintf(b, sizeof b, "%s %p %s\n", tag, sc, msg);
    if (n > (int)sizeof b) n = sizeof b;
    logged += n; write(lfd, b, n);
}
static void *otf(const char *n) {
    static void *h; void *f;
    if (!h) h = dlopen("libBMWOTFapi.so.3", RTLD_LAZY);
    f = h ? dlsym(h, n) : NULL;
    return f;
}
static int otf_on = -1;
void _ZN15OTF_CppScopeUseC1EPK17tagOTF_ScopeEntry(void *self, unsigned char *entry) {
    static void (*r)(void *, unsigned char *);
    if (otf_on < 0) { const char *e = getenv("EMU_OTF"); otf_on = e && *e == '1'; }
    if (otf_on && entry) entry[0x14] |= 0x04;
    if (!r) r = (void (*)(void *, unsigned char *))otf("_ZN15OTF_CppScopeUseC1EPK17tagOTF_ScopeEntry");
    if (r) r(self, entry); else *(void **)self = entry;
}
int OTF_trace(void *sc, const char *fmt, ...) {
    char m[1000]; va_list ap;
    va_start(ap, fmt); vsnprintf(m, sizeof m, fmt ? fmt : "(null)", ap); va_end(ap);
    {   /* EMU_OTF_MATCH="word,word": only messages with one of the words, and those to the console (runner/live/console.log) */
        static const char *w; static int init; if (!init) { w = getenv("EMU_OTF_MATCH"); init = 1; }
        if (w && *w) {
            const char *s = w, *e; char k[64]; int hit = 0; static int con = -1;
            while (*s && !hit) { size_t n; e = strchr(s, ','); n = e ? (size_t)(e - s) : strlen(s); if (n && n < sizeof k) { memcpy(k, s, n); k[n] = 0; hit = strstr(m, k) != NULL; } s = e ? e + 1 : s + n; }
            if (!hit) return 0;
            if (con < 0) con = sopen("/dev/ser1", O_WRONLY, SH_DENYNO);
            if (con >= 0) { size_t n = strlen(m); if (n > 300) n = 300; write(con, "HMI ", 4); write(con, m, n); write(con, "\n", 1); }
        }
    }
    lgs("T", sc, m); return 0;
}
int OTF_warning(void *sc, const char *msg) {
    static int (*r)(void *, const char *);
    lgs("W", sc, msg ? msg : "(null)");
    if (!r) r = (int (*)(void *, const char *))otf("OTF_warning");
    return r ? r(sc, msg) : 0;
}
int OTF_error(void *sc, const char *msg) {
    static int (*r)(void *, const char *);
    lgs("E", sc, msg ? msg : "(null)");
    if (!r) r = (int (*)(void *, const char *))otf("OTF_error");
    return r ? r(sc, msg) : 0;
}
/* std::_Fiopen (Dinkumware ifstream/ofstream) and opendir */
FILE *_ZSt7_FiopenPKcNSt5_IosbIiE9_OpenmodeEi(const char *p, int mode, int prot) {
    static FILE *(*r)(const char *, int, int); static void *h; FILE *f; int e;
    if (!r) { h = dlopen("libcpp-ne.so.4", RTLD_LAZY); if (h) r = (FILE *(*)(const char *, int, int))dlsym(h, "_ZSt7_FiopenPKcNSt5_IosbIiE9_OpenmodeEi"); }
    f = r ? r(p, mode, prot) : NULL; e = errno; lg("fiopen", p, f ? 0 : -1, e); errno = e; return f;
}
#include <dirent.h>
DIR *opendir(const char *p) {
    static DIR *(*r)(const char *); DIR *d; int e;
    if (!r) r = (DIR *(*)(const char *))real("opendir");
    d = r(p); e = errno; lg("opendir", p, d ? 0 : -1, e); errno = e; return d;
}

/* ---- MoCCA trace capture (libsys_trace_clienttrace): EMU_MTRACE=1 raises every CHBTraceScopeDef to all levels
   and logs the scope messages; EMU_MTRACE_MATCH=a,b,c limits it to scopes whose name contains one of them. ---- */
static int mtrace_on = -1; static char mmatch[256];
static void *trc(const char *n) {
    static void *h; if (!h) h = dlopen("libsys_trace_clienttrace.so.4", RTLD_LAZY); return h ? dlsym(h, n) : NULL;
}
static int mwant(const char *name) {
    if (mtrace_on < 0) { const char *e = getenv("EMU_MTRACE"), *m = getenv("EMU_MTRACE_MATCH");
        mtrace_on = e && *e == '1'; if (m) snprintf(mmatch, sizeof mmatch, "%s", m); }
    if (!mtrace_on) return 0;
    if (!mmatch[0]) return 1;
    if (!name) return 0;
    { char tmp[256], *t, *sv; snprintf(tmp, sizeof tmp, "%s", mmatch);
      for (t = strtok_r(tmp, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) if (strstr(name, t)) return 1; }
    return 0;
}
#define DEFNAME(def) ((def) ? *(const char **)(def) : "?")
static void raise_def(void *def) { if (def && mwant(DEFNAME(def))) ((unsigned char *)def)[0xe] = 0xff; }
void _ZN16CHBTraceScopeDefC1EPKcS1_(void *self, const char *a, const char *b) {
    static void (*r)(void *, const char *, const char *);
    if (!r) r = (void (*)(void *, const char *, const char *))trc("_ZN16CHBTraceScopeDefC1EPKcS1_");
    r(self, a, b); raise_def(self);
}
void _ZN16CHBTraceScopeDefC1EPKcS1_h(void *self, const char *a, const char *b, unsigned char c) {
    static void (*r)(void *, const char *, const char *, unsigned char);
    if (!r) r = (void (*)(void *, const char *, const char *, unsigned char))trc("_ZN16CHBTraceScopeDefC1EPKcS1_h");
    r(self, a, b, c); raise_def(self);
}
void _ZN16CHBTraceScopeDefC1EPKcS1_hh(void *self, const char *a, const char *b, unsigned char c, unsigned char d) {
    static void (*r)(void *, const char *, const char *, unsigned char, unsigned char);
    if (!r) r = (void (*)(void *, const char *, const char *, unsigned char, unsigned char))trc("_ZN16CHBTraceScopeDefC1EPKcS1_hh");
    r(self, a, b, c, d); raise_def(self);
}
static void mlog(const char *tag, const void *scope, const char *fmt, va_list ap) {
    char m[1000]; const void *def = scope ? *(void * const *)scope : NULL;
    if (!mwant(DEFNAME(def))) return;
    vsnprintf(m, sizeof m, fmt ? fmt : "(null)", ap);
    { char t[1300]; snprintf(t, sizeof t, "%d %s", getpid(), m); lgs(tag, (void *)DEFNAME(def), t); }
}
#define MFMT(sym, tag) void sym(const void *self, const char *fmt, ...) { va_list ap; va_start(ap, fmt); mlog(tag, self, fmt, ap); va_end(ap); }
/* sendFormattedMessage also drives the system on/off state: stage1's OnOffRequester waits for a lifecycle request
 * from Jacinto's PowerStateController (DSI), which the emulator does not have.  EMU_ONOFF_STATE=<operating state>
 * makes us request that state ourselves the first time the requester prints its executor status: the caller is
 * an OnOffRequester method (this at 8(%ebp)), TriggerNewState(this, const CHBString &) is at EMU_ONOFF_TRIGGER. */
static int onoff_done;
static void onoff_trigger(void *req, const char *state) {
    const char *a = getenv("EMU_ONOFF_TRIGGER"); unsigned long fn = a ? strtoul(a, NULL, 0) : 0;
    void *h = dlopen(NULL, RTLD_NOW); void (*ctor)(void *, const char *) = h ? (void (*)(void *, const char *))dlsym(h, "_ZN9CHBStringC1EPKc") : NULL;
    static char str[128] __attribute__((aligned(16)));
    if (!fn || !ctor || !req) { lg("onoff-trigger: missing (fn/ctor/this)", state, -1, 0); return; }
    ctor(str, state);
    lg("onoff-trigger: TriggerNewState", state, (int)(long)req, 0);
    ((void (*)(void *, void *))fn)(req, str);
}
void _ZNK13CHBTraceScope20sendFormattedMessageEPKcz(const void *self, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); mlog("M", self, fmt, ap); va_end(ap);
    /* EMU_ONOFF_STATE=a,b,c: request a once _Init is reached, then b once a is reached, ... */
    if (fmt && !strncmp(fmt, "OnOffRequester: Executor state: Current=%s", 41)) {
        static char expect[64] = "_Init"; static int idx;
        const char *want = getenv("EMU_ONOFF_STATE"), *cur;
        va_start(ap, fmt); cur = va_arg(ap, const char *); va_end(ap);
        lg("onoff-status: current", cur ? cur : "?", idx, 0);
        if (want && *want && cur && !strcmp(cur, expect)) {
            char list[256], *t, *sv2; int k = 0;
            strncpy(list, want, sizeof list - 1); list[sizeof list - 1] = 0;
            for (t = strtok_r(list, ",", &sv2); t && k < idx; t = strtok_r(NULL, ",", &sv2)) k++;
            if (t) {
                char *caller_ebp = *(char **)__builtin_frame_address(0);
                strncpy(expect, t, sizeof expect - 1); idx++;
                onoff_trigger(*(void **)(caller_ebp + 8), t);
            }
        }
    }
}

MFMT(_ZNK13CHBTraceScope20sendFormattedWarningEPKcz, "MW")
MFMT(_ZNK13CHBTraceScope18sendFormattedErrorEPKcz, "ME")
MFMT(_ZNK13CHBTraceScope26sendMessageUnconditionallyEPKcz, "M")
MFMT(_ZNK13CHBTraceScope26sendWarningUnconditionallyEPKcz, "MW")
MFMT(_ZNK13CHBTraceScope24sendErrorUnconditionallyEPKcz, "ME")
void _ZNK13CHBTraceScope11sendMessageEPKc(const void *self, const char *s) {
    const void *def = self ? *(void * const *)self : NULL; char t[1100];
    if (mwant(DEFNAME(def))) { snprintf(t, sizeof t, "%d %s", getpid(), s ? s : ""); lgs("M", (void *)DEFNAME(def), t); }
}
void _ZNK13CHBTraceScope11sendWarningEPKc(const void *self, const char *s) {
    const void *def = self ? *(void * const *)self : NULL; char t[1100];
    if (mwant(DEFNAME(def))) { snprintf(t, sizeof t, "%d %s", getpid(), s ? s : ""); lgs("MW", (void *)DEFNAME(def), t); }
}
void _ZNK13CHBTraceScope9sendErrorEPKc(const void *self, const char *s) {
    const void *def = self ? *(void * const *)self : NULL; char t[1100];
    if (mwant(DEFNAME(def))) { snprintf(t, sizeof t, "%d %s", getpid(), s ? s : ""); lgs("ME", (void *)DEFNAME(def), t); }
}
void _ZNK13CHBTraceScope12sendHexArrayEPKhj(const void *self, const unsigned char *p, unsigned n) {
    const void *def = self ? *(void * const *)self : NULL; char t[1100]; int k = snprintf(t, sizeof t, "%d hex(%u):", getpid(), n); unsigned i;
    if (!mwant(DEFNAME(def))) return;
    for (i = 0; i < n && k < (int)sizeof t - 4; i++) k += snprintf(t + k, sizeof t - k, " %02x", p[i]);
    lgs("MH", (void *)DEFNAME(def), t);
}

/* ---- MOST injection inside most-bl (EMU_MOSTINJ=1) ----
   most-bl delivers to each local MOST client (HMI, stage1, ...) through a CDSYSMOSTServerStub (libimp_sys_most_base_nbt).
   We remember the stubs, add our own registry entries (EMU_MOST_REG="dev:fbkey,..." e.g. "0131:E501") and deliver
   messages written to /dev/shmem/emu-most-in:  "tgt src fb inst fkt op [hexdata]"  (hex).  Every message most-bl
   hands to a client or sends out is logged as "X". */
static void *colibry(const char *n);
static void *mostlib(const char *n) {
    static void *h; if (!h) h = dlopen("libimp_sys_most_base_nbt.so.11", RTLD_LAZY); return h ? dlsym(h, n) : NULL;
}
static int mostinj = -1;
static void *stubs[16]; static int nstubs; static pthread_mutex_t stublock = PTHREAD_MUTEX_INITIALIZER;
static void addstub(void *st) {
    int k; pthread_mutex_lock(&stublock);
    for (k = 0; k < nstubs && stubs[k] != st; k++) ;
    if (k == nstubs && nstubs < 16) { static int started; void *most_injector(void *);
        if (!started) { pthread_t th; started = 1; pthread_create(&th, NULL, most_injector, NULL); lgs("X", NULL, "most injector started"); }
        stubs[nstubs++] = st; { char m[64]; snprintf(m, sizeof m, "new client stub #%d", nstubs); lgs("X", st, m); } }
    pthread_mutex_unlock(&stublock);
}
static void logmost(const char *what, const void *st, const unsigned char *mt) {
    char m[600]; int k; uint16_t tgt, src, fkt; const void *buf = mt + 0x1c; unsigned n = 0; const unsigned char *dp = NULL;
    static unsigned (*gsz)(const void *); static const unsigned char *(*gdat)(const void *);
    if (!gsz) { gsz = (unsigned (*)(const void *))colibry("_ZNK9CHBBuffer7getSizeEv"); gdat = (const unsigned char *(*)(const void *))colibry("_ZNK9CHBBuffer7getDataEv"); }
    memcpy(&tgt, mt + 0xc, 2); memcpy(&src, mt + 0xe, 2); memcpy(&fkt, mt + 0x12, 2);
    { const uint32_t *impl = *(const uint32_t * const *)buf; if (impl) { n = impl[1]; dp = (const unsigned char *)(uintptr_t)impl[2]; } (void)gsz; (void)gdat; }
    k = snprintf(m, sizeof m, "%s %04x->%04x %02X.%02X.%03X op %X data(%u):", what, src, tgt, mt[0x10], mt[0x11], fkt, mt[0x14], n);
    for (unsigned i = 0; dp && i < n && i < 48 && k < (int)sizeof m - 4; i++) k += snprintf(m + k, sizeof m - k, " %02x", dp[i]);
    k += snprintf(m + k, sizeof m - k, "  raw:");
    for (unsigned i = 0; i < 0x20 && k < (int)sizeof m - 4; i++) k += snprintf(m + k, sizeof m - k, "%s%02x", i % 4 ? "" : " ", mt[i]);
    lgs("X", st, m);
}
static int inj_on(void) { if (mostinj < 0) { const char *e = getenv("EMU_MOSTINJ"); mostinj = e && *e == '1'; } return mostinj; }
/* Messages of the clients as most-bl unpacks them (tgt 0xc; first word = transmission type, 1..4 = other channels).
 * Without a MOST chip the packet channel leads nowhere: what the clients send the cluster (0100/0101) that way (the
 * rows of the cluster list CA.00.C02, HUD pictures 82.02.C05) goes as a normal message, emu-jacinto takes any length. */
void *_ZN13DSYSMOSTTypes18DSIReadMessageTypeERK13CHBDSIIStreamRNS_11MessageTypeE(const void *s, unsigned char *mt) {
    static void *(*r)(const void *, unsigned char *); uint32_t type; uint16_t tgt; void *x;
    if (!r) {   /* weak symbol: dlsym on the library finds this function again, so take the next one, else by distance from a strong neighbour */
        void *self = (void *)_ZN13DSYSMOSTTypes18DSIReadMessageTypeERK13CHBDSIIStreamRNS_11MessageTypeE, *f = dlsym(RTLD_NEXT, "_ZN13DSYSMOSTTypes18DSIReadMessageTypeERK13CHBDSIIStreamRNS_11MessageTypeE");
        if (!f || f == self) { char *n = mostlib("_ZN14DSYSMOSTServer26deserializeRequestEventDSIERK13CHBDSIIStream"); if (!n) return NULL; f = n + (0x12b12e - 0x12a646); }
        r = (void *(*)(const void *, unsigned char *))f;
    }
    x = r(s, mt); memcpy(&type, mt, 4); memcpy(&tgt, mt + 0xc, 2);
    /* 4 is what mods and the navigation use for most drawing calls.  A picture (82.C05) sent with 4 gets no answer in the
     * car (aacp's measurements), so that one stays lost here too. */
    { uint16_t fkt; memcpy(&fkt, mt + 0x12, 2); if (type == 4 && mt[0x10] == 0x82 && fkt == 0xC05) return x; }
    if (type - 1 < 4 && (tgt == 0x0100 || tgt == 0x0101)) { memset(mt, 0, 4); mt[8] = type;      /* value of the "variant" the clients leave 0: emu-jacinto needs the channel for its speed */
        if (inj_on()) logmost("packet", s, mt); }
    return x;
}
void _ZN19CDSYSMOSTServerStub25informationProcessMessageERKN13DSYSMOSTTypes11MessageTypeE(void *st, const unsigned char *mt) {
    static void (*r)(void *, const unsigned char *);
    if (!r) r = (void (*)(void *, const unsigned char *))mostlib("_ZN19CDSYSMOSTServerStub25informationProcessMessageERKN13DSYSMOSTTypes11MessageTypeE");
    if (inj_on()) { addstub(st); logmost("to-client", st, mt); }
    r(st, mt);
}
void *_ZN15CGMOSTTXMessageC1ERKN13DSYSMOSTTypes11MessageTypeE(void *self, const unsigned char *mt) {
    static void *(*r)(void *, const unsigned char *);
    if (!r) { static void *h; if (!h) h = dlopen(NULL, RTLD_LAZY); r = (void *(*)(void *, const unsigned char *))dlsym(RTLD_NEXT, "_ZN15CGMOSTTXMessageC1ERKN13DSYSMOSTTypes11MessageTypeE"); }
    if (inj_on()) logmost("tx", self, mt);
    return r ? r(self, mt) : self;
}
typedef struct { void *data; int size, cap, grow; } hbvec;
static void reg_patch(const char *what, void *st, hbvec *v, void (*r)(void *, const void *)) {
    const char *e = getenv("EMU_MOST_REG"); char m[300]; int k = 0, i;
    if (inj_on()) {
        addstub(st);
        k = snprintf(m, sizeof m, "%s (%d):", what, v ? v->size : -1);
        for (i = 0; v && i < v->size && k < 280; i++) { uint16_t *re = (uint16_t *)v->data + 2 * i; k += snprintf(m + k, sizeof m - k, " %04x:%04X", re[0], re[1]); }
        lgs("X", st, m);
    }
    if (inj_on() && e && *e && v) {
        uint16_t tmp[2 * 64]; hbvec nv = *v; int n = v->size < 48 ? v->size : 48; char es[200], *t, *sv;
        memcpy(tmp, v->data, 4 * n);
        snprintf(es, sizeof es, "%s", e);
        for (t = strtok_r(es, ",", &sv); t && n < 64; t = strtok_r(NULL, ",", &sv)) {
            unsigned a, b; if (sscanf(t, "%x:%x", &a, &b) == 2) { tmp[2 * n] = a; tmp[2 * n + 1] = b; n++; }
        }
        nv.data = tmp; nv.size = n; nv.cap = 64;
        r(st, &nv); return;
    }
    r(st, v);
}
void _ZN19CDSYSMOSTServerStub19informationRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE(void *st, hbvec *v) {
    static void (*r)(void *, const void *);
    if (!r) r = (void (*)(void *, const void *))mostlib("_ZN19CDSYSMOSTServerStub19informationRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE");
    reg_patch("informationRegistry", st, v, r);
}
void _ZN19CDSYSMOSTServerStub11setRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE(void *st, hbvec *v) {
    static void (*r)(void *, const void *);
    if (!r) r = (void (*)(void *, const void *))mostlib("_ZN19CDSYSMOSTServerStub11setRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE");
    reg_patch("setRegistry", st, v, r);
}
/* most-bl updates each client's registry (CDSYSMOSTServerStub+0x58 = THBVector<RegistryEntry>, i.e. a pointer to
   {u32 count, u32, u32, u32, entries{u16 addr, u16 fbkey}...}) and sends the Registry notification 0xC0000001 directly.
   Before every such notification, add the EMU_MOST_REG entries that are missing (network FBlocks served by
   emu-jacinto + the controller); otherwise a reconfiguration drops them (HMI: "NWM: Invalid FBlock"). */
static volatile int regnote_busy;
void _ZN19CDSYSMOSTServerStub16sendNotificationEN14DSYSMOSTServer12UpdateIdEnumE(void *st, int id) {
    static void (*r)(void *, int); static void (*setreg)(void *, void *);
    const char *e = getenv("EMU_MOST_REG");
    if (!r) { r = (void (*)(void *, int))mostlib("_ZN19CDSYSMOSTServerStub16sendNotificationEN14DSYSMOSTServer12UpdateIdEnumE");
              setreg = (void (*)(void *, void *))mostlib("_ZN19CDSYSMOSTServerStub11setRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE"); }
    if (inj_on() && id == (int)0xC0000001 && !regnote_busy && e && *e && setreg) {
        const uint32_t *cur = *(const uint32_t * const *)((const char *)st + 0x58);
        static uint32_t impl[4 + 128]; void *vec = impl; int n = 0, added = 0, i; char es[300], *t, *sv;
        int cn = cur ? (int)cur[0] : 0;
        if (cn < 0 || cn > 120) cn = 0;
        {   /* publish the registry for emu-jacinto (FBlock -> MOST address lookups), largest list wins */
            static int lastn = -1; static FILE *(*rf)(const char *, const char *);
            if (!rf) rf = (FILE *(*)(const char *, const char *))real("fopen");
            if (cn >= lastn && rf) { FILE *f = rf("/dev/shmem/emu-most-registry", "w"); int q;
                if (f) { for (q = 0; q < cn; q++) { uint16_t e3[2]; memcpy(e3, &cur[4 + q], 4); fprintf(f, "%04x %04x\n", e3[0], e3[1]); } fclose(f); lastn = cn; } }
        }
        memset(impl, 0, sizeof impl);
        for (i = 0; i < cn; i++) impl[4 + n++] = cur[4 + i];
        snprintf(es, sizeof es, "%s", e);
        for (t = strtok_r(es, ",", &sv); t && n < 128; t = strtok_r(NULL, ",", &sv)) {
            unsigned a, b; int k; uint16_t e2[2]; uint32_t w; if (sscanf(t, "%x:%x", &a, &b) != 2) continue;
            e2[0] = a; e2[1] = b; memcpy(&w, e2, 4);
            for (k = 0; k < n && impl[4 + k] != w; k++) ;
            if (k == n) { impl[4 + n++] = w; added++; }
        }
        if (added) {
            char m[100]; snprintf(m, sizeof m, "registry notification: %d entries + %d EMU_MOST_REG", cn, added); lgs("X", st, m);
            impl[0] = n; impl[1] = 128;
            regnote_busy = 1; setreg(st, &vec); regnote_busy = 0;   /* stores the list and sends the notification */
            return;
        }
    }
    r(st, id);
}
#define LOGVEC16(sym, what) void sym(void *st, hbvec *v) { static void (*r)(void *, const void *); char m[400]; int k, i; \
    if (!r) r = (void (*)(void *, const void *))mostlib(#sym); \
    if (inj_on()) { addstub(st); k = snprintf(m, sizeof m, "%s raw %p %d %d %d:", what, v ? v->data : 0, v ? v->size : -1, v ? v->cap : -1, v ? v->grow : -1); \
        for (i = 0; v && v->data && i < 24 && k < 380; i++) k += snprintf(m + k, sizeof m - k, " %02x", ((unsigned char *)v->data)[i]); lgs("X", st, m); } \
    r(st, v); }
LOGVEC16(_ZN19CDSYSMOSTServerStub19informationActivateERK9THBVectorItE, "informationActivate")
LOGVEC16(_ZN19CDSYSMOSTServerStub21informationDeactivateERK9THBVectorItE, "informationDeactivate")
LOGVEC16(_ZN19CDSYSMOSTServerStub21informationDisconnectERK9THBVectorItE, "informationDisconnect")
LOGVEC16(_ZN19CDSYSMOSTServerStub18informationConnectERK9THBVectorIN14DSYSMOSTServer10DeviceInfoEE, "informationConnect")

void *most_injector(void *arg) {
    (void)arg;
    void (*mctor)(void *) = (void (*)(void *))mostlib("_ZN13DSYSMOSTTypes11MessageTypeC1Ev");
    void (*mdtor)(void *) = (void (*)(void *))mostlib("_ZN13DSYSMOSTTypes11MessageTypeD1Ev");
    void (*bufcopy)(void *, const void *, unsigned, unsigned) = (void (*)(void *, const void *, unsigned, unsigned))colibry("_ZN9CHBBuffer6copyToEPKvjj");
    void (*deliver)(void *, const unsigned char *) = (void (*)(void *, const unsigned char *))mostlib("_ZN19CDSYSMOSTServerStub25informationProcessMessageERKN13DSYSMOSTTypes11MessageTypeE");
    static int (*ro)(const char *, int, ...);
    if (!ro) ro = (int (*)(const char *, int, ...))real("open");
    for (;;) {
        char line[2300]; FILE *f; int any = 0;
        usleep(50000);
        { static FILE *(*rf)(const char *, const char *); if (!rf) rf = (FILE *(*)(const char *, const char *))real("fopen"); if (!(f = rf("/dev/shmem/emu-most-in", "r"))) continue; }
        while (fgets(line, sizeof line, f)) {
            unsigned a[6]; char d[2100] = ""; unsigned char data[1024], mt[0x40]; int k, dl, s;
            if (!strncmp(line, "REG ", 4) || !strncmp(line, "INFOREG ", 8)) {    /* REG dev:fbkey,dev:fbkey,...  -> setRegistry */
                static uint32_t impl[4 + 64]; void *vec = impl; char *t, *sv; int n = 0, s2;
                const char *sym = line[0] == 'R' ? "_ZN19CDSYSMOSTServerStub11setRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE"
                                                 : "_ZN19CDSYSMOSTServerStub19informationRegistryERK9THBVectorIN13DSYSMOSTTypes13RegistryEntryEE";
                void (*setreg)(void *, void *) = (void (*)(void *, void *))mostlib(sym);
                memset(impl, 0, sizeof impl);
                for (t = strtok_r(strchr(line, ' ') + 1, ", \n", &sv); t && n < 64; t = strtok_r(NULL, ", \n", &sv)) {
                    unsigned dv, fk; if (sscanf(t, "%x:%x", &dv, &fk) == 2) { uint16_t e2[2] = {dv, fk}; memcpy(&impl[4 + n], e2, 4); n++; }
                }
                impl[0] = n; impl[1] = 64;
                pthread_mutex_lock(&stublock);
                for (s2 = 0; s2 < nstubs; s2++) { char m[80]; snprintf(m, sizeof m, "%s %d entries", line[0] == 'R' ? "setRegistry" : "informationRegistry", n); lgs("X", stubs[s2], m); if (setreg) setreg(stubs[s2], &vec); }
                pthread_mutex_unlock(&stublock);
                any = 1; continue;
            }
            if (line[0] == '#' || sscanf(line, "%x %x %x %x %x %x %2099s", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], d) < 6) continue;
            for (dl = 0; d[2 * dl] && d[2 * dl + 1] && dl < 1024; dl++) { char h[3] = {d[2 * dl], d[2 * dl + 1], 0}; data[dl] = (unsigned char)strtoul(h, NULL, 16); }
            any = 1;
            memset(mt, 0, sizeof mt); mctor(mt);
            { uint16_t t = a[0], sr = a[1], fk = a[4]; memcpy(mt + 0xc, &t, 2); memcpy(mt + 0xe, &sr, 2); memcpy(mt + 0x12, &fk, 2); }
            mt[0x10] = a[2]; mt[0x11] = a[3]; mt[0x14] = a[5];
            { uint32_t vi = 2, sdev = a[1]; memcpy(mt + 4, &vi, 4); memcpy(mt + 0x18, &sdev, 4); }   /* RX info variant: +0x18 = sender */
            if (dl) bufcopy(mt + 0x1c, data, dl, 0);
            pthread_mutex_lock(&stublock);
            for (s = 0; s < nstubs; s++) { logmost("inject", stubs[s], mt); deliver(stubs[s], mt); }
            pthread_mutex_unlock(&stublock);
            mdtor(mt);
        }
        fclose(f);
        if (any) { int t = ro("/dev/shmem/emu-most-in", O_WRONLY | O_TRUNC); if (t >= 0) close(t); }
    }
    return NULL;
}

/* ---- coding injection: the HMI reads CAF coding blocks 0x3000..0x3006 through CDsiBinaryStream
   (vtable 0x9642988: +12 getSize, +16 read).  On the car they come from the syset service; here we
   serve them from /proc/boot/emu-coding-XXXX.bin (built by tools/emu/mkcoding.py). ---- */
#include <sys/mman.h>
#include <stdint.h>
#define CODING_VT   0x9642988u
#define CODING_SIZE 0x8a0d550u
#define CODING_READ 0x8a0d34cu
static unsigned (*orig_size)(void *); static int (*orig_read)(void *, void *, unsigned);
static int coding_load(unsigned id, unsigned char *buf, unsigned max) {
    char p[64]; int fd, n; static int (*ro)(const char *, int, ...);
    if (!ro) ro = (int (*)(const char *, int, ...))real("open");
    snprintf(p, sizeof p, "/proc/boot/emu-coding-%04x.bin", id);
    fd = ro(p, O_RDONLY);
    if (fd < 0) { snprintf(p, sizeof p, "/boot/bin/emu-coding-%04x.bin", id); fd = ro(p, O_RDONLY); }
    if (fd < 0) return -1;
    n = read(fd, buf, max); close(fd); return n;
}
static unsigned my_size(void *self) {
    unsigned id = *(uint16_t *)((char *)self + 4); unsigned char b[1024]; int n = coding_load(id, b, sizeof b);
    char m[80]; snprintf(m, sizeof m, "coding size %04x -> %d", id, n); lgs("C", self, m);
    return n >= 0 ? (unsigned)n : orig_size(self);
}
static int my_read(void *self, void *buf, unsigned len) {
    unsigned id = *(uint16_t *)((char *)self + 4); unsigned char b[1024]; int n = coding_load(id, b, sizeof b);
    char m[80]; snprintf(m, sizeof m, "coding read %04x len %u -> %d", id, len, n); lgs("C", self, m);
    if (n < 0) return orig_read(self, buf, len);
    memcpy(buf, b, (unsigned)n < len ? (unsigned)n : len); return 1;
}
/* The vtable can't be patched (read-only image mapping), so hook the two libsys_colibry calls those
   functions make and recognise them by return address:  getSize() inside CODING_SIZE..CODING_READ+0x3f4,
   copyFrom() inside CODING_READ..CODING_SIZE.  The CDsiBinaryStream object is the caller's first argument. */
static void *colibry(const char *n) {
    static void *h; if (!h) h = dlopen("libsys_colibry.so.4", RTLD_LAZY); return h ? dlsym(h, n) : NULL;
}
static int coding_on = -1;
__attribute__((noinline, optimize("no-omit-frame-pointer")))
unsigned _ZNK9CHBBuffer7getSizeEv(void *self) {
    static unsigned (*r)(void *); uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!r) r = (unsigned (*)(void *))colibry("_ZNK9CHBBuffer7getSizeEv");
    if (coding_on < 0) coding_on = getenv("EMU_CODING") && atoi(getenv("EMU_CODING")) != 0;
    if (coding_on && ra >= CODING_SIZE && ra < 0x8a0d740u) {
        void **cebp = *(void ***)__builtin_frame_address(0); void *obj = cebp[2];
        unsigned id = *(uint16_t *)((char *)obj + 4); unsigned char b[1024]; int n = coding_load(id, b, sizeof b);
        char m[80]; snprintf(m, sizeof m, "coding size %04x -> %d", id, n); lgs("C", obj, m);
        if (n >= 0) return (unsigned)n;
    }
    return r(self);
}
__attribute__((noinline, optimize("no-omit-frame-pointer")))
unsigned _ZNK9CHBBuffer8copyFromEPvjj(void *self, void *dst, unsigned len, unsigned off) {
    static unsigned (*r)(void *, void *, unsigned, unsigned); uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!r) r = (unsigned (*)(void *, void *, unsigned, unsigned))colibry("_ZNK9CHBBuffer8copyFromEPvjj");
    if (coding_on < 0) coding_on = getenv("EMU_CODING") && atoi(getenv("EMU_CODING")) != 0;
    if (coding_on && ra >= CODING_READ && ra < CODING_SIZE) {
        void **cebp = *(void ***)__builtin_frame_address(0); void *obj = cebp[2];
        unsigned id = *(uint16_t *)((char *)obj + 4); unsigned char b[1024]; int n = coding_load(id, b, sizeof b);
        char m[80]; snprintf(m, sizeof m, "coding read %04x len %u -> %d", id, len, n); lgs("C", obj, m);
        if (n >= 0) { memcpy(dst, b, (unsigned)n < len ? (unsigned)n : len); return (unsigned)n < len ? (unsigned)n : len; }
    }
    return r(self, dst, len, off);
}
/* The coding service only hands out blocks once its syset client signalled "ready" (event waited for with a
   10 s timeout at 0x89eb2d9).  Our syset has no CAF data, so fake the signal: when pthread_cond_wait is
   called from the event wait (0x89a9b26) on behalf of that call site, mark the event set and return. */
#include <pthread.h>
__attribute__((noinline, optimize("no-omit-frame-pointer")))
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *mx) {
    static int (*r)(pthread_cond_t *, pthread_mutex_t *);
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!r) r = (int (*)(pthread_cond_t *, pthread_mutex_t *))real("pthread_cond_wait");
    if (coding_on < 0) coding_on = getenv("EMU_CODING") && atoi(getenv("EMU_CODING")) != 0;
    if (coding_on && ra > 0x89a9b26u && ra < 0x89a9c40u) {
        void **cebp = *(void ***)__builtin_frame_address(0);       /* frame of the event wait */
        uintptr_t ra2 = (uintptr_t)cebp[1];
        if (ra2 == 0x89eb2deu || ra2 == 0x89eb48cu) {
            *(int *)((char *)c + 8) = 1;                              /* event +0x14 (cond is at +0xc) */
            lgs("C", c, "coding service ready forced");
            return 0;
        }
    }
    return r(c, mx);
}
#if 0
__attribute__((constructor)) static void hooks_init(void) {
    uint32_t *vt = (uint32_t *)CODING_VT; uintptr_t pg = CODING_VT & ~0xfffu;
    char m[120];
    if (!getenv("EMU_CODING") || !atoi(getenv("EMU_CODING"))) return;
    if (msync((void *)pg, 4096, MS_ASYNC) && errno == ENOMEM) return;     /* not mapped: not the HMI */
    if (vt[3] != CODING_SIZE || vt[4] != CODING_READ) { lgs("C", vt, "coding vtable mismatch, not hooked"); return; }
    orig_size = (unsigned (*)(void *))vt[3]; orig_read = (int (*)(void *, void *, unsigned))vt[4];
    {   /* the vtable is in a read-only mapping and QNX refuses mprotect; write through /proc/self/as like a debugger */
        static int (*ro)(const char *, int, ...); uint32_t nv[2]; int fd;
        if (!ro) ro = (int (*)(const char *, int, ...))real("open");
        nv[0] = (uint32_t)my_size; nv[1] = (uint32_t)my_read;
        char asp[40]; int st = 0;
        snprintf(asp, sizeof asp, "/proc/%d/as", getpid());
        fd = ro(asp, O_RDWR); if (fd < 0) st = 1;
        if (fd >= 0 && lseek(fd, (off_t)(uintptr_t)&vt[3], SEEK_SET) == -1) st = 2;
        if (fd < 0 || lseek(fd, (off_t)(uintptr_t)&vt[3], SEEK_SET) == -1 || write(fd, nv, 8) != 8) {
            snprintf(m, sizeof m, "%s write failed st %d errno %d", asp, st, errno); lgs("C", vt, m); if (fd >= 0) close(fd); return;
        }
        close(fd);
        if (vt[3] != (uint32_t)my_size) { lgs("C", vt, "vtable write did not stick"); return; }
    }
    lgs("C", vt, "coding hooks installed");
}

#endif

/* this toolchain may emit fortified calls that QNX 6.5's libc lacks */
static void *mv_(void *d, const void *s, size_t n) {
    unsigned char *dp = d; const unsigned char *sp = s;
    if (dp < sp) while (n--) *dp++ = *sp++; else { dp += n; sp += n; while (n--) *--dp = *--sp; }
    return d;
}
__attribute__((visibility("hidden"))) void *__memcpy_chk(void *d, const void *s, size_t n, size_t dl) { (void)dl; return mv_(d, s, n); }

/* ---- QNX message trace (EMU_MSGTRACE=prog1,prog2: only in processes whose name contains one of them) ----
 * Logs MsgSendv/MsgSend/MsgReceivev/MsgReceive/MsgReply/MsgRead payloads (first 384 bytes) as hex, to learn the
 * DSI wire protocol.  Calls made inside libc itself are not seen (no PLT), library calls (colibry, DSI) are. */
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <stdint.h>
#include <sys/uio.h>
extern char *__progname;

static void *colibry(const char *n);
/* ---- stage1 OnOff transition timeouts (EMU_ONOFF_TIMEOUT_SCALE, default 1) ----
 * stage1's component wrappers (NaviWrapper, ...) arm a one-shot CHBTimer per state transition (2.5..60 s, call sites
 * 0x8129d00..0x812d000 calling CHBTimer::start@plt 0x8063cd8).  The emulated CPU is much slower than the real HU, so
 * the navigation (11 MB NavNBTHighController) misses its EarlyOperable window -> ErrTransitionTimeout.  Scale only
 * those timers; the call site is recognised by return address + the rel32 target of the call. */
__attribute__((noinline, optimize("no-omit-frame-pointer")))
void _ZN8CHBTimer5startEjj(void *self, unsigned ms, unsigned rep) {
    static void (*r)(void *, unsigned, unsigned); static int scale = -1;
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    if (!r) { void *h = dlopen("libSysMoCCAFrameworkSharedSo.so.6", RTLD_LAZY);    /* CHBTimer lives in MoCCA */
              if (h) r = (void (*)(void *, unsigned, unsigned))dlsym(h, "_ZN8CHBTimer5startEjj"); }
    if (!r) r = (void (*)(void *, unsigned, unsigned))dlsym(RTLD_NEXT, "_ZN8CHBTimer5startEjj");
    if (!r) return;
    if (scale < 0) scale = getenv("EMU_ONOFF_TIMEOUT_SCALE") ? atoi(getenv("EMU_ONOFF_TIMEOUT_SCALE")) : 1;
    if (scale > 1 && ra >= 0x8120000u && ra < 0x8150000u && *(unsigned char *)(ra - 5) == 0xe8 &&
        ra + *(int32_t *)(ra - 4) == 0x8063cd8u) {
        char m[96]; snprintf(m, sizeof m, "onoff transition timer %u ms -> %u ms", ms, ms * scale); lgs("O", self, m);
        ms *= scale;
    }
    r(self, ms, rep);
}

#ifdef EMU_MSGTRACE_HOOKS
static int mt_on = -1;
static volatile int mt_busy = 0;   /* re-entrancy guard: logging itself does Msg* calls */
static int mt_enabled(void) {
    if (mt_busy) return 0;
    if (mt_on < 0) {
        const char *e = getenv("EMU_MSGTRACE"); char buf[256], *t;
        mt_on = 0;
        if (e && __progname) { char *sv; strncpy(buf, e, 255); buf[255] = 0; for (t = strtok_r(buf, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) if (strstr(__progname, t)) mt_on = 1; }   /* strtok_r: the loader uses strtok() while parsing LD_LIBRARY_PATH */
    }
    return mt_on;
}
static void mt_dump(const char *what, int id, const void *const *base, const int *len, int n, int total) {
    char line[1400]; int o, k, cnt = 0;
    o = snprintf(line, sizeof line, "%s %s id=%d len=%d:", __progname ? __progname : "?", what, id, total);
    for (k = 0; k < n && cnt < 384; k++) {
        const unsigned char *b = base[k]; int i;
        for (i = 0; i < len[k] && cnt < 384 && o < (int)sizeof line - 4; i++, cnt++) o += snprintf(line + o, sizeof line - o, " %02x", b[i]);
        if (k + 1 < n && o < (int)sizeof line - 4) o += snprintf(line + o, sizeof line - o, " |");
    }
    mt_busy++;
    lg("MSG", line, 0, 0);
    mt_busy--;
}
static void mt_iov(const char *what, int id, const iov_t *v, int n, int total) {
    const void *b[8]; int l[8], k, left = total < 0 ? 1 << 30 : total;
    if (n > 8) n = 8;
    for (k = 0; k < n; k++) { b[k] = GETIOVBASE(&v[k]); l[k] = GETIOVLEN(&v[k]); if (l[k] > left) l[k] = left; left -= l[k]; }
    mt_dump(what, id, b, l, n, total);
}
/* The wrappers forward to the NEXT definition (dlsym RTLD_NEXT, resolved once in a constructor):
   libsys_colibry.so overrides Msg* to route colibry (remote/Jacinto) connections, so calling libc's
   kernel calls directly would bypass it.  Fallback: the *_r kernel-call variants. */
typedef int (*msgsendv_t)(int, const iov_t *, int, const iov_t *, int);
typedef int (*msgsend_t)(int, const void *, int, void *, int);
typedef int (*msgrecvv_t)(int, const iov_t *, int, struct _msg_info *);
typedef int (*msgrecv_t)(int, void *, int, struct _msg_info *);
typedef int (*msgreply_t)(int, int, const void *, int);
typedef int (*msgread_t)(int, void *, int, int);
static msgsendv_t n_sendv; static msgsend_t n_send; static msgrecvv_t n_recvv; static msgrecv_t n_recv;
static msgreply_t n_reply; static msgread_t n_read;
typedef int (*devctl_t)(int, int, void *, size_t, int *);
static devctl_t n_devctl;
static void mt_resolve(void) {
    static int done;
    if (done) return;
    mt_busy++;
    {   /* libc's own definitions (nobody else in the process defines Msg*) */
        void *h = dlopen("libc.so.3", RTLD_LAZY | RTLD_NOLOAD);
        if (!h) h = dlopen("libc.so.3", RTLD_LAZY);
        if (h) {
            n_sendv = (msgsendv_t)dlsym(h, "MsgSendv");     n_send = (msgsend_t)dlsym(h, "MsgSend");
            n_recvv = (msgrecvv_t)dlsym(h, "MsgReceivev");  n_recv = (msgrecv_t)dlsym(h, "MsgReceive");
            n_reply = (msgreply_t)dlsym(h, "MsgReply");     n_read = (msgread_t)dlsym(h, "MsgRead");
            n_devctl = (devctl_t)dlsym(h, "devctl");
        }
    }
    done = 1;
    mt_busy--;
}
__attribute__((constructor)) static void mt_ctor(void) { mt_resolve(); }
#define RET_R(x) do { int _v = (x); if (_v < 0) { errno = -_v; return -1; } return _v; } while (0)
#define FWD(np, rcall, ncall) do { /* never dlsym here: may run inside the loader (dlopen) */ if (np) ret = ncall; else { ret = rcall; if (ret < 0 && ret > -4096) { errno = -ret; ret = -1; } } } while (0)   /* _r: only -1..-4095 are errors (connect replies may have the high bit set) */
#ifndef NO_MSGSENDV
int MsgSendv(int coid, const iov_t *siov, int sparts, const iov_t *riov, int rparts) {
    int ret, tot = 0, k;
    if (mt_enabled()) { for (k = 0; k < sparts; k++) tot += GETIOVLEN(&siov[k]); mt_iov("SENDV", coid, siov, sparts, tot); }
    FWD(n_sendv, MsgSendv_r(coid, siov, sparts, riov, rparts), n_sendv(coid, siov, sparts, riov, rparts));
#ifdef MT_DEBUG
    { static int cnt; if (!mt_busy && cnt < 60) { char b[200]; int n, e = errno; cnt++; mt_busy++;
        n = snprintf(b, sizeof b, "[mtdbg] sendv coid=%x sp=%d rp=%d n=%p ret=%d errno=%d first=%08x\n", coid, sparts, rparts, (void *)n_sendv, ret, ret < 0 ? e : 0, sparts > 0 && GETIOVLEN(&siov[0]) >= 4 ? *(unsigned *)GETIOVBASE(&siov[0]) : 0);
        write(2, b, n); mt_busy--; errno = e; } }
#endif
    if (mt_enabled() && ret >= 0) { int rt = 0, e = errno; for (k = 0; k < rparts; k++) rt += GETIOVLEN(&riov[k]); mt_iov("SENDV-REPLY", ret, riov, rparts, rt > 64 ? 64 : rt); errno = e; }
    return ret;
}
#endif
/* devctl(): libc calls the kernel internally, so the Msg* hooks never see it */
int devctl(int fd, int dcmd, void *data, size_t nbytes, int *info) {
    int ret; uint64_t t0 = ClockCycles();
    if (!n_devctl) { errno = ENOSYS; return ENOSYS; }
    ret = n_devctl(fd, dcmd, data, nbytes, info);
    if (mt_enabled()) {
        char line[400]; int o, i, e = errno; double ms = (double)(ClockCycles() - t0) * 1000.0 / SYSPAGE_ENTRY(qtime)->cycles_per_sec;
        o = snprintf(line, sizeof line, "%s DEVCTL fd=%d dcmd=0x%08x nbytes=%u -> %d (%.1f ms):", __progname ? __progname : "?", fd, dcmd, (unsigned)nbytes, ret, ms);
        for (i = 0; data && i < (int)nbytes && i < 48 && o < (int)sizeof line - 4; i++) o += snprintf(line + o, sizeof line - o, " %02x", ((unsigned char *)data)[i]);
        mt_busy++; lg("MSG", line, 0, 0); mt_busy--; errno = e;
    }
    return ret;
}
#ifndef NO_MSGSEND
int MsgSend(int coid, const void *smsg, int sbytes, void *rmsg, int rbytes) {
    int ret;
    if (mt_enabled()) { const void *b[1] = { smsg }; int l[1] = { sbytes }; mt_dump("SEND", coid, b, l, 1, sbytes); }
    FWD(n_send, MsgSend_r(coid, smsg, sbytes, rmsg, rbytes), n_send(coid, smsg, sbytes, rmsg, rbytes));
    if (mt_enabled() && ret >= 0 && rmsg) { int e = errno; const void *b[1] = { rmsg }; int l[1] = { rbytes > 64 ? 64 : rbytes }; mt_dump("SEND-REPLY", ret, b, l, 1, rbytes); errno = e; }
    return ret;
}
#endif
#ifndef NO_MSGRECEIVEV
int MsgReceivev(int chid, const iov_t *riov, int rparts, struct _msg_info *info) {
    int ret;
    FWD(n_recvv, MsgReceivev_r(chid, riov, rparts, info), n_recvv(chid, riov, rparts, info));
    if (mt_enabled() && ret >= 0) { int e = errno; mt_iov(ret == 0 ? "RECV-PULSE" : "RECVV", ret, riov, rparts, info ? (int)info->msglen : 64); errno = e; }
    return ret;
}
#endif
#ifndef NO_MSGRECEIVE
int MsgReceive(int chid, void *msg, int bytes, struct _msg_info *info) {
    int ret;
    FWD(n_recv, MsgReceive_r(chid, msg, bytes, info), n_recv(chid, msg, bytes, info));
    if (mt_enabled() && ret >= 0) { int e = errno; const void *b[1] = { msg }; int n = info ? (int)info->msglen : 64; int l[1] = { n < bytes ? n : bytes }; mt_dump(ret == 0 ? "RECV-PULSE" : "RECV", ret, b, l, 1, n); errno = e; }
    return ret;
}
#endif
#ifndef NO_MSGREPLY
int MsgReply(int rcvid, int status, const void *msg, int bytes) {
    int ret;
    if (mt_enabled()) { const void *b[1] = { msg }; int l[1] = { msg ? bytes : 0 }; char w[32]; snprintf(w, sizeof w, "REPLY st=%d", status); mt_dump(w, rcvid, b, l, 1, bytes); }
    FWD(n_reply, MsgReply_r(rcvid, status, msg, bytes), n_reply(rcvid, status, msg, bytes));
    return ret;
}
#endif
#ifndef NO_MSGREAD
int MsgRead(int rcvid, void *msg, int bytes, int offset) {
    int ret;
    FWD(n_read, MsgRead_r(rcvid, msg, bytes, offset), n_read(rcvid, msg, bytes, offset));
    if (mt_enabled() && ret > 0) { int e = errno; const void *b[1] = { msg }; int l[1] = { ret }; char w[32]; snprintf(w, sizeof w, "READ off=%d", offset); mt_dump(w, rcvid, b, l, 1, ret); errno = e; }
    return ret;
}
#endif
#endif /* EMU_MSGTRACE_HOOKS */
