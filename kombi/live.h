/* Live mode (-L port): run in real time, serve both displays and take signals over HTTP on 127.0.0.1 only.
 *   GET  /frame?d=0&after=N   waits (max 1 s) for a picture newer than N.  d 0 = instrument cluster, 1 = head-up display
 *                             answer: 5 x u32 little endian {number, width, height, first row, rows} + RGBA rows that changed since N
 *   POST /signal              text, one "<signal> <hex bytes>" per line (names: GET /signals); append "!" to mark it invalid
 *                             "#<address> <hex bytes>" writes to the cluster's memory: own layouts (tools/kombi/scene.py)
 *   GET  /signals             the list of signals the firmware knows: name and number of bytes
 *   POST /most                MOST messages for the cluster (format: ipc.h), one per line in hex; "ring <hex>" = list of FBlocks on the ring
 *   GET  /most?after=N        waits (max 1 s) for messages from the cluster with a number above N: "<number> <hex>" per line ("all=1": both ways, "<"/">")
 *   GET  /mem?a=<hex>&n=N    memory of the cluster in hex (for debugging)
 *   GET  /state               {"run":..,"mips":..,"load":..}
 *   GET  /<file>              a file from the -w folder (the stand-alone page) */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define SOCK SOCKET
#define closesock closesocket
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <time.h>
#define SOCK int
#define closesock close
#endif
#include <pthread.h>
static int live_port; static const char *live_www; static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
#define HIST 64
static struct scr { int w, h; u32 *px, seq; short y0[HIST], y1[HIST]; } scr[2] = { { 1280, 480 }, { 480, 240 } };          /* rows changed by picture seq */
static char inbox[300000]; static int inlen; static double live_load, live_rate;
/* MOST messages of both directions, kept for GET /most */
#define MLOG 1024
static struct { u8 *d; int n, out; } mlog[MLOG]; static u32 mseq; static pthread_cond_t mcv = PTHREAD_COND_INITIALIZER;
static void most_log(int out, const u8 *d, int n) {
    int i; if (opt_i) { fprintf(stderr, "[%llu] MOST %s", (unsigned long long)icount, out ? ">" : "<"); for (i = 0; i < n && i < 60; i++) fprintf(stderr, "%s%02x", i == 10 || i == 4 ? " " : "", d[i]); fputc('\n', stderr); }
    pthread_mutex_lock(&lk); i = ++mseq % MLOG; free(mlog[i].d); mlog[i].d = malloc(n + 1); memcpy(mlog[i].d, d, n); mlog[i].n = n; mlog[i].out = out; pthread_cond_broadcast(&mcv); pthread_mutex_unlock(&lk);
}
static void most_line(const char *l) { static u8 b[65536]; int n = 0, ring = !strncmp(l, "ring", 4), hi = -1; if (ring) l += 4; for (; *l && n < 65535; l++) { int v = *l >= '0' && *l <= '9' ? *l - '0' : (*l | 32) >= 'a' && (*l | 32) <= 'f' ? (*l | 32) - 'a' + 10 : -1; if (v < 0) continue; if (hi < 0) hi = v; else { b[n++] = hi << 4 | v; hi = -1; } }
    if (ring) { if (n > 1020) n = 1020; memcpy(most_reg, b, n); most_nreg = n & ~3; most_ring(); } else if (n) most_in(b, n); }
static double now(void) {
#ifdef _WIN32
    static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (double)t.QuadPart / f.QuadPart;
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9;
#endif
}
static void nap(double s) {
#ifdef _WIN32
    if (s > 0.0005) Sleep((DWORD)(s * 1000 + 0.5));
#else
    if (s > 0) usleep((useconds_t)(s * 1e6));
#endif
}
/* called at every display sync of the instrument cluster (60 Hz of emulated time) */
static void live_frame(void) {
    static double t0, busy, tm; static u64 i0, im; static u32 *tmp; int d; double t = now(), due;
    if (!tmp) { tmp = malloc(4 * 1280 * 480); t0 = t; i0 = icount; tm = t; im = icount; }
    if (vdirty) { vdirty = 0; for (d = 0; d < 2; d++) { struct scr *s = &scr[d]; int y, a = -1, b = -1; gdc_frame(d, tmp, s->w, s->h);
        for (y = 0; y < s->h; y++) if (memcmp(tmp + y * s->w, s->px + y * s->w, 4 * s->w)) { if (a < 0) a = y; b = y; }
        if (a < 0) continue; pthread_mutex_lock(&lk); memcpy(s->px + a * s->w, tmp + a * s->w, 4 * s->w * (b - a + 1)); s->seq++; s->y0[s->seq % HIST] = a; s->y1[s->seq % HIST] = b; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&lk); } }
    if (inlen) { char *box, *l, *e; pthread_mutex_lock(&lk); box = malloc(inlen + 1); memcpy(box, inbox, inlen); box[inlen] = 0; inlen = 0; pthread_mutex_unlock(&lk);
        for (l = box; l && *l; l = e) { char n[160], h[560]; int k = 0, len, id; unsigned v; u8 b[260]; e = strchr(l, '\n'); if (e) *e++ = 0; if (*l == '@') { most_line(l + 1); continue; } if (*l == '#') { poke(l + 1); continue; } if (sscanf(l, "%159s %559s", n, h) != 2) continue;
            while (k < 255 && sscanf(h + 2 * k, "%2x", &v) == 1) { b[k++] = v; if (!h[2 * k]) break; } if (!strcmp(n, "HudOn")) { kss_hud(b[0]); continue; } if (!a_tab || (id = sig_find(n, &len)) < 0 || k != len) continue; b[k] = strchr(h, '!') != NULL; ev_add(icount, 1, id, b, len + 1); }
        free(box); }
    t = now(); due = t0 + (icount - i0) / 240e6; if (due > t) { nap(due - t); } else if (t - due > 0.25) { t0 = t; i0 = icount; }
    busy += due > t ? due - t : 0; if (t - tm > 1) { live_load = 1 - busy / (t - tm); live_rate = (icount - im) / 240e6 / (t - tm); tm = t; im = icount; busy = 0; }
}
static int sendall(SOCK s, const void *p, int n) { const char *b = p; while (n > 0) { int k = send(s, b, n > 1 << 18 ? 1 << 18 : n, 0); if (k <= 0) return 0; b += k; n -= k; } return 1; }
static int reply(SOCK s, const char *type, const void *b, int n) { char h[300]; int k = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Private-Network: true\r\n\r\n", type, n); return sendall(s, h, k) && sendall(s, b, n); }
static int do_frame(SOCK s, int d, u32 after) {
    struct scr *q = &scr[d & 1]; struct timespec to; int a, b, y, n, i, ok; u32 *o, hd[5];
    clock_gettime(CLOCK_REALTIME, &to); to.tv_sec += 1; pthread_mutex_lock(&lk); if (after > q->seq) after = 0; while (q->seq == after && after) if (pthread_cond_timedwait(&cv, &lk, &to)) break;
    a = 0; b = q->h - 1; if (after && q->seq - after < HIST) { u32 k; a = q->h; b = -1; for (k = after + 1; k <= q->seq; k++) { if (q->y0[k % HIST] < a) a = q->y0[k % HIST]; if (q->y1[k % HIST] > b) b = q->y1[k % HIST]; } if (b < 0) a = 0; }
    n = (b - a + 1) * q->w; o = malloc(20 + 4 * n); hd[0] = q->seq; hd[1] = q->w; hd[2] = q->h; hd[3] = a; hd[4] = b - a + 1; memcpy(o, hd, 20);
    for (y = a, i = 5; y <= b; y++) { u32 *p = q->px + y * q->w; int x; for (x = 0; x < q->w; x++) { u32 v = p[x]; o[i++] = 0xff000000u | (v & 0xff00) | (v >> 16 & 255) | (v & 255) << 16; } }
    pthread_mutex_unlock(&lk); ok = reply(s, "application/octet-stream", o, 20 + 4 * n); free(o); return ok;
}
static int do_most(SOCK s, u32 after, int all) {
    struct timespec to; char *o; int w = 0, ok, i; u32 k; size_t sz = 200000; o = malloc(sz); clock_gettime(CLOCK_REALTIME, &to); to.tv_sec += 1; pthread_mutex_lock(&lk); if (after > mseq) after = 0;
    for (;;) { k = after + 1; if (mseq >= MLOG && k < mseq - MLOG + 2) k = mseq - MLOG + 2; for (; k <= mseq; k++) { int j = k % MLOG; if (!mlog[j].out && !all) continue; if (w + 2 * mlog[j].n + 30 > (int)sz) { if (w) break; o = realloc(o, sz = 2 * mlog[j].n + 100); }
            w += sprintf(o + w, all ? "%u %c" : "%u ", k, mlog[j].out ? '>' : '<'); for (i = 0; i < mlog[j].n; i++) w += sprintf(o + w, "%02x", mlog[j].d[i]); o[w++] = '\n'; }
        if (w || pthread_cond_timedwait(&mcv, &lk, &to)) break; }
    if (!w) w = sprintf(o, "%u\n", mseq); pthread_mutex_unlock(&lk); ok = reply(s, "text/plain", o, w); free(o); return ok;
}
static void *client(void *arg) {
    SOCK s = (SOCK)(intptr_t)arg; char *b = malloc(200000); int n = 0, one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (void *)&one, sizeof one);
    for (;;) { char *e, path[300], m[8], *c; int k, cl = 0, hl;
        while (b[n] = 0, !(e = strstr(b, "\r\n\r\n"))) { if (n > 60000 || (k = recv(s, b + n, 199000 - n, 0)) <= 0) goto out; n += k; }
        hl = e + 4 - b; for (c = b; c < e; c++) if (*c == '\n' && !strncmp(c + 1, "Content-Length:", 15)) cl = atoi(c + 16); else if (*c == '\n' && !strncmp(c + 1, "content-length:", 15)) cl = atoi(c + 16);
        if (cl < 0 || hl + cl > 199000 || sscanf(b, "%7s %299s", m, path) != 2) goto out; while (n < hl + cl) { if ((k = recv(s, b + n, 199000 - n, 0)) <= 0) goto out; n += k; }
        if (!strncmp(path, "/frame", 6)) { char *q = strstr(path, "d="), *r_ = strstr(path, "after="); if (!do_frame(s, q ? atoi(q + 2) : 0, r_ ? (u32)strtoul(r_ + 6, 0, 10) : 0)) goto out; }
        else if (!strcmp(path, "/signal") && !strcmp(m, "POST")) { pthread_mutex_lock(&lk); if (inlen + cl + 1 < (int)sizeof inbox) { memcpy(inbox + inlen, b + hl, cl); inlen += cl; inbox[inlen++] = '\n'; } pthread_mutex_unlock(&lk); if (!reply(s, "text/plain", "ok", 2)) goto out; }
        else if (!strcmp(path, "/most") && !strcmp(m, "POST")) { char *l = b + hl, *z = l + cl, sv = *z, *q; *z = 0; pthread_mutex_lock(&lk); for (; l && *l; l = q) { int len; q = strchr(l, '\n'); len = q ? (int)(q++ - l) : (int)strlen(l); if (len > 1 && inlen + len + 2 < (int)sizeof inbox) { inbox[inlen++] = '@'; memcpy(inbox + inlen, l, len); inlen += len; inbox[inlen++] = '\n'; } } pthread_mutex_unlock(&lk); *z = sv; if (!reply(s, "text/plain", "ok", 2)) goto out; }
        else if (!strncmp(path, "/most", 5)) { char *q = strstr(path, "after="); if (!do_most(s, q ? (u32)strtoul(q + 6, 0, 10) : 0, strstr(path, "all=1") != NULL)) goto out; }
        else if (!strncmp(path, "/mem?a=", 7)) { u32 ad = strtoul(path + 7, NULL, 16), i, w = 0; char *q = strstr(path, "n="), *o; u32 cnt = q ? strtoul(q + 2, NULL, 10) : 16; if (cnt > 65536) cnt = 65536; o = malloc(2 * cnt + 2); for (i = 0; i < cnt; i++) { u8 *h = host((ad + i) & 0x1fffffff); w += sprintf(o + w, "%02x", h ? *h : 0); } k = reply(s, "text/plain", o, w); free(o); if (!k) goto out; }
        else if (!strcmp(path, "/state")) { char o[200]; k = snprintf(o, sizeof o, "{\"run\":%d,\"speed\":%.2f,\"load\":%.2f,\"t\":%.1f,\"pc\":\"%08x\",\"hud\":%d,\"adjust\":[%d,%d,%d]}", a_tab != 0, live_rate, live_load, icount / 240e6, pc, k_val[K_HUD][0] >> 6 & 1, k_val[K_ADJ][0], k_val[K_ADJ][1], k_val[K_ADJ][2]); if (!reply(s, "application/json", o, k)) goto out; }
        else if (!strcmp(path, "/signals")) { char *o = malloc(60000), t[200]; int i, w = 0; if (a_tab) for (i = 0; i < 382; i++) { u32 a = gw(a_tab + 20 * i + 16); if (a < 0x80000000u) continue; symname(a, t); if (!strncmp(t, "PDURouter_write_", 16)) w += sprintf(o + w, "%s %u\n", t + 16, gw(a_tab + 20 * i + 4)); } k = reply(s, "text/plain", o, w); free(o); if (!k) goto out; }
        else { char fn[700]; FILE *f = NULL; c = strchr(path, '?'); if (c) *c = 0; const char *x = strrchr(path, '.');
            if (live_www && !strstr(path, "..") && !strchr(path, '\\') && !strchr(path, ':') && !strcmp(m, "GET")) { snprintf(fn, sizeof fn, "%s%s", live_www, strcmp(path, "/") ? path : "/kombi.html"); f = fopen(fn, "rb"); if (!strcmp(path, "/")) x = ".html"; }
            if (f) { long sz; char *o; fseek(f, 0, SEEK_END); sz = ftell(f); rewind(f); o = malloc(sz + 1); sz = (long)fread(o, 1, sz, f); fclose(f); k = reply(s, x && !strcmp(x, ".js") ? "text/javascript" : x && !strcmp(x, ".css") ? "text/css" : "text/html; charset=utf-8", o, (int)sz); free(o); if (!k) goto out; }
            else if (!sendall(s, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nAccess-Control-Allow-Origin: *\r\n\r\n", 80)) goto out; }
        memmove(b, b + hl + cl, n - hl - cl); n -= hl + cl; }
out: free(b); closesock(s); return NULL;
}
static void *server(void *arg) { SOCK l = (SOCK)(intptr_t)arg; for (;;) { SOCK s = accept(l, NULL, NULL); pthread_t t; if (s == (SOCK)-1) continue; pthread_create(&t, NULL, client, (void *)(intptr_t)s); pthread_detach(t); } return NULL; }
static int live_start(void) {
    struct sockaddr_in a; SOCK l; int i, one = 1; pthread_t t;
#ifdef _WIN32
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); timeBeginPeriod(1);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    for (i = 0; i < 2; i++) scr[i].px = calloc(4, scr[i].w * scr[i].h);
    l = socket(AF_INET, SOCK_STREAM, 0); memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(live_port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#ifndef _WIN32
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#else
    (void)one;
#endif
    if (bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 16)) { fprintf(stderr, "port %d is in use\n", live_port); return 0; }
    pthread_create(&t, NULL, server, (void *)(intptr_t)l); return 1;
}
