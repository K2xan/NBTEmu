/*
 * emu-dsi - stands in for the DSI services that live on the Jacinto in the car
 * (PowerStateController.*, SysetService master, ...).  It is an ordinary LOCAL DSI server:
 * it registers its interfaces with the HU servicebroker, so the HU clients find and attach to it
 * exactly as they would to the Jacinto server (which is registered with a remote Qnet NID).
 *
 * Wire format (reverse engineered from libsys_dsi_colibry.so.3):
 *   colibry/DSI message = 40-byte MessageHeader | 16-byte DSI header | payload
 *   MessageHeader: u32 0x200 | u16 4, u16 0 | SPartyID server {u32 id, u32 broker} | SPartyID client |
 *                  u32 command (7 DataRequest, 8 DataResponse, 9 ConnectRequest, 10 DisconnectRequest) |
 *                  u32 flags (bit0: more fragments follow) | u32 length (DSI header + payload of this chunk) | u32 0
 *   DSI header:    u32 0 | u32 request/result type | u32 id (method / response / attribute 0xC0000000+n) | i32 seq
 *   Request types: 0x100 REQUEST, 0x101 NOTIFY, 0x102 STOP_NOTIFY, 0x104 STOP_ALL_NOTIFY, 0x105 REGISTER_NOTIFY...
 *   Result types:  0x200 OK, 0x201 INVALID, 0x202 DATA_OK, 0x203 DATA_INVALID, 0x204 REQUEST_ERROR, 0x205 BUSY
 *   ConnectRequest payload/reply: {i32 mchid, i32 schid, i32 pid, i32 nd} (reply carries the server's).
 *   Requests are sent without reply data (we MsgReply 0 at once); responses go to the client's channel.
 *   Messages > 0xfd8 bytes: first chunk -> main connection, continuation chunks (header + data, no DSI
 *   header) -> second connection, flag bit0 set on all but the last.
 *
 *   emu-dsi [-l logfile] [-c script]       (log default /fs/sda1/emu-dsi.log)
 */
#include <sys/platform.h>
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/netmgr.h>
#include <sys/iomsg.h>

#define CMD_REQ 7
#define CMD_RESP 8
#define CMD_CONNECT 9
#define CMD_DISCONNECT 10
#define RQ_REQUEST 0x100
#define RQ_NOTIFY 0x101
#define RQ_STOP_NOTIFY 0x102
#define RQ_STOP_ALL 0x104
#define RQ_REGISTER_NOTIFY 0x105
#define RS_OK 0x200
#define RS_INVALID 0x201
#define RS_DATA_OK 0x202
#define RS_DATA_INVALID 0x203
#define RS_REQUEST_ERROR 0x204

typedef struct { uint32_t id, broker; } party_t;
typedef struct __attribute__((packed)) {
    uint32_t type; uint16_t ver, zero; party_t server, client; uint32_t cmd, flags, len, pad;
} mhdr_t;
typedef struct __attribute__((packed)) { uint32_t zero, rtype, id; int32_t seq; } dhdr_t;

static FILE *lf;
static double t0;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static pthread_mutex_t loglock = PTHREAD_MUTEX_INITIALIZER;
static void lg(const char *fmt, ...) {
    va_list ap; pthread_mutex_lock(&loglock);
    fprintf(lf, "%8.3f ", now() - t0); va_start(ap, fmt); vfprintf(lf, fmt, ap); va_end(ap); fflush(lf);
    pthread_mutex_unlock(&loglock);
}
static void lghex(const char *tag, const unsigned char *p, int n) {
    char b[3 * 512 + 64]; int o = 0, i;
    for (i = 0; i < n && i < 512; i++) { o += sprintf(b + o, "%02x", p[i]); if (i % 4 == 3) b[o++] = ' '; }
    b[o] = 0; lg("    %s(%d): %s%s\n", tag, n, b, n > 512 ? " ..." : "");
}

/* ---------------------------------------------------------------- interfaces */
struct iface;
typedef struct client {
    party_t party; int coid_m, coid_s; struct iface *ifc; int used;
    uint32_t notif[64]; int nnotif;      /* attribute/response ids the client asked to be notified about */
} client_t;
typedef void (*req_fn)(struct iface *, client_t *, const dhdr_t *, const unsigned char *, int);
typedef struct iface {
    const char *name; int major, minor; party_t party; req_fn on_request;
    void (*on_connect)(struct iface *, client_t *);
} iface_t;

#define MAXCL 64
static client_t clients[MAXCL];
static int chid;

/* send a DataResponse (command 8) to a client, fragmenting like CDSIOStream::send */
static int send_resp(client_t *c, uint32_t rtype, uint32_t id, int32_t seq, const void *data, int len) {
    mhdr_t h; dhdr_t d; iov_t iov[3]; int r, first = 1, off = 0;
    memset(&h, 0, sizeof h); memset(&d, 0, sizeof d);
    h.type = 0x200; h.ver = 4; h.server = c->ifc->party; h.client = c->party; h.cmd = CMD_RESP;
    d.rtype = rtype; d.id = id; d.seq = seq;
    lg("-> %s c:<%u.%u> %s id=0x%08x seq=%d len=%d\n", c->ifc->name, c->party.broker, c->party.id,
       rtype == RS_DATA_OK ? "DATA_OK" : rtype == RS_DATA_INVALID ? "DATA_INVALID" : rtype == RS_OK ? "OK" : "RESULT",
       id, seq, len);
    if (len) lghex("out", data, len);
    do {
        int room = first ? 0xfd8 - 16 : 0xfd8, n = len - off < room ? len - off : room;
        h.flags = (off + n < len) ? 1 : 0;
        h.len = n + (first ? 16 : 0);
        SETIOV(&iov[0], &h, sizeof h);
        if (first) { SETIOV(&iov[1], &d, sizeof d); SETIOV(&iov[2], (const char *)data + off, n); }
        else SETIOV(&iov[1], (const char *)data + off, n);
        r = MsgSendv(first ? c->coid_m : c->coid_s, iov, first ? 3 : 2, NULL, 0);
        if (r < 0) { lg("   send failed: %s\n", strerror(errno)); return -1; }
        off += n; first = 0;
    } while (off < len);
    return 0;
}

static int wants(client_t *c, uint32_t id) { int i; for (i = 0; i < c->nnotif; i++) if (c->notif[i] == id) return 1; return 0; }
/* notify every client of interface ifc that registered for id */
static void notify_all(iface_t *ifc, uint32_t id, const void *data, int len) {
    int i;
    for (i = 0; i < MAXCL; i++) if (clients[i].used && clients[i].ifc == ifc && wants(&clients[i], id))
        send_resp(&clients[i], RS_DATA_OK, id, 0, data, len);
}

/* --------------------------------------------------------- generic behaviour */
/* attribute values we know; per interface: id -> bytes */
typedef struct { iface_t *ifc; uint32_t id; unsigned char v[256]; int n; } attr_t;
static attr_t attrs[128]; static int nattrs;
static attr_t *attr_find(iface_t *ifc, uint32_t id) { int i; for (i = 0; i < nattrs; i++) if (attrs[i].ifc == ifc && attrs[i].id == id) return &attrs[i]; return NULL; }
static void attr_set(iface_t *ifc, uint32_t id, const void *v, int n) {
    attr_t *a = attr_find(ifc, id);
    if (!a && nattrs < 128) { a = &attrs[nattrs++]; a->ifc = ifc; a->id = id; }
    if (!a) return;
    memcpy(a->v, v, n); a->n = n;
    notify_all(ifc, id, v, n);
}
static void attr_set_i32(iface_t *ifc, uint32_t id, int32_t v) { attr_set(ifc, id, &v, 4); }

static void generic_request(iface_t *ifc, client_t *c, const dhdr_t *d, const unsigned char *p, int n) {
    lg("   (no handler for request 0x%x on %s)\n", d->id, ifc->name);
}


/* ------------------------------------------------------------ DSI client side
 * emu-dsi also acts as a client of HU services (as Jacinto's PowerStateController does), e.g. RequesterIntel.DSYSOnOff.
 * SBAttachInterface(fd, name, major, minor, SConnectionInfo[32]): +4 nd, +8 pid, +12 chid, +16 server party, +24 our party */
typedef struct remote {
    const char *name; int major, minor;
    party_t server, me; int nd, pid, chid, coid_m, coid_s; volatile int connected;
    void (*on_resp)(struct remote *, const dhdr_t *, const unsigned char *, int);
    void *(*run)(void *);                 /* thread started after connecting */
    volatile int nresp; int seq;
} remote_t;
static int sbfd = -1;
typedef int (*sbattach_t)(int, const char *, int, int, void *);
static sbattach_t sbattach;
static int send_req(remote_t *r, uint32_t rtype, uint32_t id, const void *data, int len) {
    mhdr_t h; dhdr_t d; iov_t iov[3]; int k;
    memset(&h, 0, sizeof h); memset(&d, 0, sizeof d);
    h.type = 0x200; h.ver = 4; h.server = r->server; h.client = r->me; h.cmd = CMD_REQ; h.len = 16 + len;
    d.rtype = rtype; d.id = id; d.seq = (rtype == RQ_REQUEST) ? ++r->seq : 0;
    lg("=> %s %s id=0x%08x seq=%d len=%d\n", r->name, rtype == RQ_REQUEST ? "REQUEST" : rtype == RQ_NOTIFY ? "NOTIFY" : "REQ?", id, d.seq, len);
    if (len) lghex("out", data, len);
    SETIOV(&iov[0], &h, sizeof h); SETIOV(&iov[1], &d, sizeof d); SETIOV(&iov[2], data, len);
    k = MsgSendv(r->coid_m, iov, len ? 3 : 2, NULL, 0);
    if (k < 0) lg("   send failed: %s\n", strerror(errno));
    return k;
}
/* CHBString on the wire: u32 length incl. NUL, bytes, NUL, padded to 4 */
static int put_str(unsigned char *o, const char *s) {
    uint32_t n = strlen(s) + 1; int t = 4 + ((n + 3) & ~3u);
    memset(o, 0, t); memcpy(o, &n, 4); memcpy(o + 4, s, n - 1); return t;
}
static void *remote_thread(void *arg) {
    remote_t *r = arg; unsigned char ci[32];
    for (;;) {
        int k = sbattach(sbfd, r->name, r->major, r->minor, ci);
        if (k == 0) break;
        usleep(500000);
    }
    memcpy(&r->nd, ci + 4, 4); memcpy(&r->pid, ci + 8, 4); memcpy(&r->chid, ci + 12, 4);
    memcpy(&r->server, ci + 16, 8); memcpy(&r->me, ci + 24, 8);
    lg("attached %s %d.%d: nd %d pid %d chid %d server <%u.%u> me <%u.%u>\n", r->name, r->major, r->minor, r->nd, r->pid,
       r->chid, r->server.broker, r->server.id, r->me.broker, r->me.id);
    {
        int coid = ConnectAttach(r->nd, r->pid, r->chid, _NTO_SIDE_CHANNEL, 0);
        mhdr_t h; struct { int32_t mchid, schid, pid, nd; } info, rep; iov_t s[2], rr[1];
        memset(&h, 0, sizeof h); h.type = 0x200; h.ver = 4; h.server = r->server; h.client = r->me; h.cmd = CMD_CONNECT; h.len = 16;
        info.mchid = chid; info.schid = chid; info.pid = getpid(); info.nd = 0;
        SETIOV(&s[0], &h, sizeof h); SETIOV(&s[1], &info, sizeof info); SETIOV(&rr[0], &rep, sizeof rep);
        if (coid < 0 || MsgSendv(coid, s, 2, rr, 1) < 0) { lg("   connect to %s failed: %s\n", r->name, strerror(errno)); return NULL; }
        ConnectDetach(coid);
        r->coid_m = ConnectAttach(r->nd, rep.pid, rep.mchid, _NTO_SIDE_CHANNEL, 0);
        r->coid_s = ConnectAttach(r->nd, rep.pid, rep.schid, _NTO_SIDE_CHANNEL, 0);
        lg("   connected: server mchid %d schid %d pid %d\n", rep.mchid, rep.schid, rep.pid);
        r->connected = 1;
    }
    return r->run ? r->run(r) : NULL;
}
#define MAXREM 8
static remote_t *remotes[MAXREM]; static int nremotes;
static void remote_start(remote_t *r) { pthread_t t; remotes[nremotes++] = r; pthread_create(&t, NULL, remote_thread, r); }
static int remote_resp(mhdr_t *h, unsigned char *msg, int n) {
    int i;
    for (i = 0; i < nremotes; i++) if (remotes[i]->me.id == h->client.id && remotes[i]->me.broker == h->client.broker) {
        remote_t *r = remotes[i]; dhdr_t *d = (dhdr_t *)(msg + sizeof(mhdr_t));
        const unsigned char *p = msg + sizeof(mhdr_t) + sizeof(dhdr_t); int pl = (int)h->len - 16;
        if (pl < 0) pl = 0; if (pl > n - 56) pl = n - 56;
        lg("<= %s type 0x%x id=0x%08x seq=%d len=%d\n", r->name, d->rtype, d->id, d->seq, pl);
        if (pl) lghex("in", p, pl);
        r->nresp++;
        if (r->on_resp) r->on_resp(r, d, p, pl);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------- interface handlers */
#include "emu-dsi-ifaces.h"

/* ------------------------------------------------------------- main loop */
static client_t *find_client(party_t *p) {
    int i; for (i = 0; i < MAXCL; i++) if (clients[i].used && clients[i].party.id == p->id && clients[i].party.broker == p->broker) return &clients[i];
    return NULL;
}
static iface_t *find_iface(party_t *p) {
    int i; for (i = 0; ifaces[i].name; i++) if (ifaces[i].party.id == p->id && ifaces[i].party.broker == p->broker) return &ifaces[i];
    return NULL;
}

static void handle(int rcvid, unsigned char *msg, int n) {
    mhdr_t *h = (mhdr_t *)msg; iface_t *ifc; client_t *c;
    if (n < (int)sizeof(mhdr_t) || h->type != 0x200) {
        lg("?? non-DSI message type 0x%x len %d\n", n >= 4 ? *(uint32_t *)msg : 0, n);
        MsgError(rcvid, ENOSYS); return;
    }
    ifc = find_iface(&h->server);
    if (h->cmd == CMD_CONNECT) {
        struct { int32_t mchid, schid, pid, nd; } ci, me;
        memcpy(&ci, msg + sizeof(mhdr_t), sizeof ci);
        lg("<- CONNECT %s c:<%u.%u> client pid %d nd %d mchid %d schid %d\n", ifc ? ifc->name : "?", h->client.broker,
           h->client.id, ci.pid, ci.nd, ci.mchid, ci.schid);
        if (!ifc) { MsgError(rcvid, ENOENT); return; }
        c = find_client(&h->client);
        if (!c) { int i; for (i = 0; i < MAXCL && clients[i].used; i++); if (i == MAXCL) { MsgError(rcvid, ENOMEM); return; } c = &clients[i]; }
        memset(c, 0, sizeof *c);
        c->party = h->client; c->ifc = ifc;
        c->coid_m = ConnectAttach(ci.nd, ci.pid, ci.mchid, _NTO_SIDE_CHANNEL, 0);
        c->coid_s = ConnectAttach(ci.nd, ci.pid, ci.schid, _NTO_SIDE_CHANNEL, 0);
        if (c->coid_m < 0 || c->coid_s < 0) { lg("   ConnectAttach failed: %s\n", strerror(errno)); MsgError(rcvid, EIO); return; }
        c->used = 1;
        me.mchid = chid; me.schid = chid; me.pid = getpid(); me.nd = 0;
        MsgReply(rcvid, 0, &me, sizeof me);
        if (ifc->on_connect) ifc->on_connect(ifc, c);
        return;
    }
    MsgReply(rcvid, 0, NULL, 0);                 /* DSI data messages are one-way */
    c = find_client(&h->client);
    if (h->cmd == CMD_DISCONNECT) {
        lg("<- DISCONNECT %s c:<%u.%u>\n", ifc ? ifc->name : "?", h->client.broker, h->client.id);
        if (c) { ConnectDetach(c->coid_m); ConnectDetach(c->coid_s); c->used = 0; }
        return;
    }
    if (h->cmd == CMD_REQ && ifc && c) {
        dhdr_t *d = (dhdr_t *)(msg + sizeof(mhdr_t)); const unsigned char *p = msg + sizeof(mhdr_t) + sizeof(dhdr_t);
        int pl = (int)h->len - (int)sizeof(dhdr_t);
        if (h->flags & 1) lg("   WARNING: fragmented request not supported\n");
        if (pl < 0) pl = 0; if (pl > n - (int)(sizeof(mhdr_t) + sizeof(dhdr_t))) pl = n - (int)(sizeof(mhdr_t) + sizeof(dhdr_t));
        lg("<- %s c:<%u.%u> %s id=0x%08x seq=%d len=%d\n", ifc->name, c->party.broker, c->party.id,
           d->rtype == RQ_REQUEST ? "REQUEST" : d->rtype == RQ_NOTIFY ? "NOTIFY" : d->rtype == RQ_STOP_NOTIFY ? "STOP_NOTIFY" :
           d->rtype == RQ_STOP_ALL ? "STOP_ALL_NOTIFY" : d->rtype == RQ_REGISTER_NOTIFY ? "REGISTER_NOTIFY" : "REQ?",
           d->id, d->seq, pl);
        if (pl) lghex("in", p, pl);
        if (d->rtype == RQ_NOTIFY) {
            attr_t *a;
            if (!wants(c, d->id) && c->nnotif < 64) c->notif[c->nnotif++] = d->id;
            if (d->id >= 0xc0000000u) {
                a = attr_find(ifc, d->id);
                if (a) send_resp(c, RS_DATA_OK, d->id, 0, a->v, a->n);
                else lg("   (attribute 0x%08x has no value yet)\n", d->id);
            }
        } else if (d->rtype == RQ_STOP_NOTIFY) {
            int i; for (i = 0; i < c->nnotif; i++) if (c->notif[i] == d->id) c->notif[i] = c->notif[--c->nnotif];
        } else if (d->rtype == RQ_STOP_ALL) {
            c->nnotif = 0;
        } else if (d->rtype == RQ_REQUEST) {
            (ifc->on_request ? ifc->on_request : generic_request)(ifc, c, d, p, pl);
        }
        return;
    }
    if (h->cmd == CMD_RESP && remote_resp(h, msg, n)) return;
    lg("<- cmd %u for %s c:<%u.%u> ignored\n", h->cmd, ifc ? ifc->name : "?", h->client.broker, h->client.id);
}

typedef int (*sbopen_t)(const char *);
typedef int (*sbreg_t)(int, const char *, int, int, int, party_t *);

int main(int argc, char **argv) {
    const char *logf = "/fs/sda1/emu-dsi.log"; int i, sb; void *h; sbopen_t sbopen; sbreg_t sbreg;
    static unsigned char buf[65536]; struct _msg_info info;
    for (i = 1; i < argc; i++) if (!strcmp(argv[i], "-l") && i + 1 < argc) logf = argv[++i];
    lf = fopen(logf, "a"); if (!lf) lf = stderr;
    t0 = now();
    h = dlopen("libsys_dsi_servicebroker.so.2", RTLD_NOW);
    if (!h) { lg("dlopen servicebroker lib: %s\n", dlerror()); return 1; }
    sbopen = (sbopen_t)dlsym(h, "SBOpen"); sbreg = (sbreg_t)dlsym(h, "SBRegisterInterface");
    sbattach = (sbattach_t)dlsym(h, "SBAttachInterface");
    chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK);
    if (chid < 0) { lg("ChannelCreate: %s\n", strerror(errno)); return 1; }
    sb = sbopen("/srv/servicebroker");
    if (sb < 0) { lg("SBOpen: %s\n", strerror(errno)); return 1; }
    sbfd = sb;
    ifaces_init();
    for (i = 0; ifaces[i].name; i++) {
        int r = sbreg(sb, ifaces[i].name, ifaces[i].major, ifaces[i].minor, chid, &ifaces[i].party);
        lg("register %s %d.%d -> %d party <%u.%u>%s%s\n", ifaces[i].name, ifaces[i].major, ifaces[i].minor, r,
           ifaces[i].party.broker, ifaces[i].party.id, r ? " errno " : "", r ? strerror(errno) : "");
    }
    remotes_init();
    for (;;) {
        int rcvid = MsgReceive(chid, buf, sizeof buf, &info);
        if (rcvid < 0) { lg("MsgReceive: %s\n", strerror(errno)); usleep(100000); continue; }
        if (rcvid == 0) {
            struct _pulse *p = (struct _pulse *)buf;
            if (p->code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(p->scoid);      /* a client went away; its DSI state is dropped on DISCONNECT */
            }
            continue;
        }
        handle(rcvid, buf, info.msglen < sizeof buf ? (int)info.msglen : (int)sizeof buf);
    }
}
