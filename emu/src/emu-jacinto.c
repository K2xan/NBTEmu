/*
 * emu-jacinto - stands in for the Jacinto (MOST network side) of the HU's NAL-SIPC link.
 * most-bl on the Intel runs as SIPC client and connects to 160.48.199.253:5555.
 *
 * SIPC telegram:  u32 len (LE) | len bytes payload | pad to 4 bytes
 * payload = DSYSMOSTTypes::MessageType image (all little endian):
 *   +0x00 u32  ?            +0x04 u32 variant index, +0x08 u32 variant value (TX control / TX info)
 *   +0x0c u16  target addr  +0x0e u16 source addr
 *   +0x10 u8   FBlock ID    +0x11 u8 instance   +0x12 u16 function ID   +0x14 u8 op type
 *   +0x18 u32  ?  (0xf0000000 on internal control messages)            +0x1c data...
 * Internal control (FBlock 0x02 inst 0, addr 0x1000): client sends Fkt 0xF02 at connect,
 * server answers Fkt 0xF00 op 0x0C data {u16 1, u8 1} = MOST_COMMUNICATION_OK.
 *
 *   emu-jacinto [-a addr] [-i injectfile] port [port ...]
 * The inject file (default /dev/shmem/emu-sipc-in) is polled; each line
 *   tgt src fblock inst func op [hexdata]       (hex numbers, e.g. "2002 0110 10 01 c00 c 0102")
 * is sent to the client as a MOST message, then the file is truncated.
 */
#include <sys/platform.h>
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>
#include <sys/mman.h>

static const char *addr = "160.48.199.253";
static const char *injfile = "/dev/shmem/emu-sipc-in";
static int client_fd = -1;
static pthread_mutex_t txlock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char ccs_cfg[64]; static uint32_t ccs_cfglen; static unsigned ccs_handle, ccs_pos = 0x7fff; static volatile double ccs_cfg_t;
static volatile unsigned ccs_hmi;   /* MOST address the HMI uses for the controller (2002 or 2003, varies per boot) */
#include <time.h>
static double now_s(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec+t.tv_nsec/1e9; }
/* input is only meaningful once the HMI has a settled encoder config: wait for one and for 6 s without a re-config (its retry is 5 s) */
static void wait_ccs_ready(void){ double t0=now_s(); int said=0; while (now_s()-t0 < 180 && (!ccs_handle || now_s()-ccs_cfg_t < (getenv("EMU_CCS_SETTLE_MS") ? atoi(getenv("EMU_CCS_SETTLE_MS")) / 1000.0 : 6.0))) { if(!said){fprintf(stderr,"jacinto: input held until encoder config settles\n");said=1;} usleep(10000);} if(said) fprintf(stderr,"jacinto: input released (handle %u)\n", ccs_handle); }

static double now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

static void logmsg(const char *dir, const unsigned char *p, uint32_t len) {
    uint16_t tgt, src, fkt; uint32_t vi, vv, x18;
    if (len < 0x1c) { fprintf(stderr, "%8.3f %s short telegram len %u\n", now(), dir, len); return; }
    memcpy(&vi, p + 4, 4); memcpy(&vv, p + 8, 4); memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2);
    memcpy(&fkt, p + 0x12, 2); memcpy(&x18, p + 0x18, 4);
    fprintf(stderr, "%8.3f %s %04x->%04x %02X.%02X.%03X op %X  [v%u/%u x18 %08x] data(%u):", now(), dir,
            src, tgt, p[0x10], p[0x11], fkt, p[0x14], vi, vv, x18, len - 0x1c);
    for (uint32_t i = 0x1c; i < len && i < 0x1c + 64; i++) fprintf(stderr, " %02x", p[i]);
    fprintf(stderr, "\n");
}

static void hud_ring_put(const unsigned char *p, uint32_t len, int tx);
static int send_msg(int fd, uint16_t tgt, uint16_t src, uint8_t fb, uint8_t inst, uint16_t fkt, uint8_t op,
                    uint32_t x18, uint32_t vi, const unsigned char *data, uint32_t dlen) {
    unsigned char b[4 + 0x1c + 1024 + 4]; uint32_t len = 0x1c + dlen, tot = 4 + len + ((4 - len % 4) % 4);
    if (fd < 0 || dlen > 1024) return -1;
    memset(b, 0, sizeof b); memcpy(b, &len, 4);
    unsigned char *p = b + 4;
    memcpy(p + 4, &vi, 4); memcpy(p + 0xc, &tgt, 2); memcpy(p + 0xe, &src, 2);
    p[0x10] = fb; p[0x11] = inst; memcpy(p + 0x12, &fkt, 2); p[0x14] = op; memcpy(p + 0x18, &x18, 4);
    memcpy(p + 0x1c, data, dlen);
    logmsg("TX", p, len); if (fb == 0x15) hud_ring_put(p, len, 1);                       /* steering wheel: visible in hud.log */
    pthread_mutex_lock(&txlock); int r = write(fd, b, tot); pthread_mutex_unlock(&txlock);
    return r == (int)tot ? 0 : -1;
}


/* ---- generic FBlock properties served "on the Jacinto" (ConnectionMaster 03, AudioMaster 20, ...; later HUD/Kombi) ----
 * File EMU_MOST_PROPS (default /boot/bin/emu-most-props.txt): lines "addr fb inst fkt hexdata" (hex, '#' = comment).
 * Notification.Set (fkt 001 op 0, data <ctl> <u16 dev> <u16 fkt>...) for a known property -> its status (op C) at
 * once, and the sender is remembered as subscriber.  Get (op 1) -> status.  Inject "PROP addr fb inst fkt hex" sets a
 * value and notifies the subscribers.  Method calls to these FBlocks are handed to method_hook(). */
struct prop { uint16_t addr; uint8_t fb, inst; uint16_t fkt; uint32_t len; unsigned char d[600]; uint16_t subs[8]; int nsubs; };
static struct prop props[256]; static int nprops; static pthread_mutex_t plock = PTHREAD_MUTEX_INITIALIZER;
static struct prop *find_prop(unsigned addr, unsigned fb, unsigned inst, unsigned fkt, int create) {
    int i; for (i = 0; i < nprops; i++) if (props[i].addr == addr && props[i].fb == fb && props[i].inst == inst && props[i].fkt == fkt) return &props[i];
    if (!create || nprops >= 256) return NULL;
    memset(&props[nprops], 0, sizeof props[0]); props[nprops].addr = addr; props[nprops].fb = fb; props[nprops].inst = inst; props[nprops].fkt = fkt;
    return &props[nprops++];
}
static int fblock_known(unsigned addr, unsigned fb, unsigned inst) {
    int i; for (i = 0; i < nprops; i++) if (props[i].addr == addr && props[i].fb == fb && props[i].inst == inst) return 1; return 0;
}
static int hexbytes(const char *h, unsigned char *out, int max) {
    int k = 0; while (h && h[0] && h[1] && k < max && h[0] != '\n') { char t[3] = {h[0], h[1], 0}; out[k++] = (unsigned char)strtoul(t, NULL, 16); h += 2; } return k;
}
static void set_prop_line(const char *line, int notify) {
    unsigned a, fb, in, fk; char hex[1300] = ""; struct prop *p;
    if (line[0] == '#' || sscanf(line, "%x %x %x %x %1299s", &a, &fb, &in, &fk, hex) < 4) return;
    pthread_mutex_lock(&plock);
    p = find_prop(a, fb, in, fk, 1);
    if (p) {
        p->len = hexbytes(hex, p->d, sizeof p->d);
        if (notify) for (int i = 0; i < p->nsubs; i++) send_msg(client_fd, p->subs[i], p->addr, p->fb, p->inst, p->fkt, 0x0C, p->addr, 2, p->d, p->len);
    }
    pthread_mutex_unlock(&plock);
}
static void load_props(void) {
    const char *fn = getenv("EMU_MOST_PROPS") ? getenv("EMU_MOST_PROPS") : "/boot/bin/emu-most-props.txt";
    FILE *f = fopen(fn, "r"); char line[1400];
    if (!f) { fprintf(stderr, "jacinto: no property file %s\n", fn); return; }
    while (fgets(line, sizeof line, f)) set_prop_line(line, 0);
    fclose(f); fprintf(stderr, "jacinto: %d properties from %s\n", nprops, fn);
}
/* method calls to served FBlocks: logged; answers come from the method table (EMU_MOST_METHODS file lines
 * "fb fkt op_in op_out hexreply" with reply "=" meaning: echo the request data) */
static void method_hook(int fd, const unsigned char *p, uint32_t len);

/* ConnectionMaster (03.00) HighSyncConnectionControl C05 StartResultAck {u16 sh, u16 label, u8 ctl 0=build 1=remove}:
 * keep the HighSyncConnectionTableExt (C03) = {u8 0, u8 0, records {u16 label, u8 state}} up to date, answer ResultAck {sh}
 * and publish the active entertainment label in /dev/shmem/emu-audio-source (for the audio side of the emulator). */

/* source activation, like the Jacinto's ConnectionMaster after a connection was built: label -> source FBlock/SrcNr
 * from EMU_MOST_SOURCES (default /boot/bin/emu-most-sources.txt, lines "label fb inst srcnr"), MOST address from the
 * registry the most-bl shim publishes in /dev/shmem/emu-most-registry ("addr fbkey" lines).
 * build:  Allocate 101 + SourceActivity 103 (on) as StartResultAck;  remove: SourceActivity off + DeAllocate 102. */
static char dsiname[120];
static int src_lookup(unsigned label, unsigned *fb, unsigned *inst, unsigned *nr, unsigned *addr) {
    const char *fn = getenv("EMU_MOST_SOURCES") ? getenv("EMU_MOST_SOURCES") : "/boot/bin/emu-most-sources.txt";
    FILE *f = fopen(fn, "r"); char line[200]; int ok = 0;
    if (!f) return 0;
    dsiname[0] = 0;
    while (fgets(line, sizeof line, f)) { unsigned l, a, b, c; char nm[120] = "";
        if (line[0] != '#' && sscanf(line, "%x %x %x %x %119s", &l, &a, &b, &c, nm) >= 4 && l == label) { *fb = a; *inst = b; *nr = c; snprintf(dsiname, sizeof dsiname, "%s", nm); ok = 1; break; } }
    fclose(f);
    if (!ok) return 0;
    if (!strcmp(dsiname, "HOST")) { *addr = 0; return 1; }
    f = fopen("/dev/shmem/emu-most-registry", "r"); ok = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) { unsigned a, k; if (sscanf(line, "%x %x", &a, &k) == 2 && k == ((*fb << 8) | *inst)) { *addr = a; ok = 1; } }
    fclose(f);
    return ok;
}
/* SourceActivity (MOST fkt 103, StartResult op 2 {u8 SrcNr, u8 Activity 0 off/1 pause/2 on}) for DSI-backed sources:
 * sent EMU_SRC_ACT_DELAY_MS after the DSI allocate so the source is allocated by then (EMU_SRC_ACT=0 disables) */
struct act_job { int fd; unsigned addr, fb, inst, nr, act; };
static void *act_thread(void *a) {
    struct act_job *j = a; int ms = getenv("EMU_SRC_ACT_DELAY_MS") ? atoi(getenv("EMU_SRC_ACT_DELAY_MS")) : 2000;
    usleep(ms * 1000);
    unsigned char d[2] = { j->nr, j->act };
    fprintf(stderr, "jacinto: SourceActivity %02X.%02X SrcNr %u -> %u (op 2) at %04x\n", j->fb, j->inst, j->nr, j->act, j->addr);
    send_msg(j->fd, j->addr, 0x0100, j->fb, j->inst, 0x103, 0x02, 0x0100, 2, d, 2);
    free(j); return NULL;
}
static void source_activity(int fd, unsigned addr, unsigned fb, unsigned inst, unsigned nr, unsigned act) {
    if (getenv("EMU_SRC_ACT") && !atoi(getenv("EMU_SRC_ACT"))) return;
    struct act_job *j = malloc(sizeof *j); pthread_t t;
    j->fd = fd; j->addr = addr; j->fb = fb; j->inst = inst; j->nr = nr; j->act = act;
    pthread_create(&t, NULL, act_thread, j); pthread_detach(t);
}
static void source_activate(int fd, unsigned label, int on) {
    unsigned fb, inst, nr, addr; static unsigned sh = 0x100;
    if (!src_lookup(label, &fb, &inst, &nr, &addr)) { fprintf(stderr, "jacinto: no source mapping/address for label 0x%03x\n", label); return; }
    fprintf(stderr, "jacinto: source %s: label 0x%03x -> %02X.%02X SrcNr %u at %04x%s%s\n", on ? "ON" : "OFF", label, fb, inst, nr, addr,
            dsiname[0] ? " DSI " : "", dsiname);
    if (!strcmp(dsiname, "HOST")) {   /* analog input (AUX): nothing to allocate; emu-live publishes the HSCT labels and
                                       * the Windows viewer mixes host audio in while the label is connected */
        fprintf(stderr, "jacinto: source %s: label 0x%03x is host audio (AUX)\n", on ? "ON" : "OFF", label); return;
    }
    if (dsiname[0]) {   /* DSI source (NBTMediaMainApp AuxIn...): AudioManagement's requestAllocate/Deallocate on DMMAudioSource 2.0
                         * request 0 = alloc, 1 = dealloc; params {u32 srcNr, i32 NetType, i32 SubNetID} (NetType/SubNet: EMU_DSI_NETTYPE/SUBNET) */
        FILE *cf = fopen("/dev/shmem/emu-dsi-cmd", "a");
        int nt = getenv("EMU_DSI_NETTYPE") ? atoi(getenv("EMU_DSI_NETTYPE")) : 0, sn = getenv("EMU_DSI_SUBNET") ? atoi(getenv("EMU_DSI_SUBNET")) : 0;
        if (cf) {
            fprintf(cf, "NOTIFY %s.DMMAudioSource 2 0 80000000\nNOTIFY %s.DMMAudioSource 2 0 80000001\nNOTIFY %s.DMMAudioSource 2 0 80000002\nNOTIFY %s.DMMAudioSource 2 0 c0000000\n", dsiname, dsiname, dsiname, dsiname);
            /* request 0 = allocate: {u8 srcNr (padded to 4), u32 NetType, u32 SubNetID, i32 variant index (0 = empty)};
             * request 1 = deallocate: raw 12-byte struct {u8 srcNr, 3 pad, u32 NetType, u32 SubNetID} */
            if (on) fprintf(cf, "REQ %s.DMMAudioSource 2 0 0 %02x000000%02x%02x%02x%02x%02x%02x%02x%02x00000000\n", dsiname, nr & 0xff,
                            nt & 0xff, (nt >> 8) & 0xff, (nt >> 16) & 0xff, (nt >> 24) & 0xff, sn & 0xff, (sn >> 8) & 0xff, (sn >> 16) & 0xff, (sn >> 24) & 0xff);
            else fprintf(cf, "REQ %s.DMMAudioSource 2 0 1 %02x000000%02x%02x%02x%02x%02x%02x%02x%02x\n", dsiname, nr & 0xff,
                            nt & 0xff, (nt >> 8) & 0xff, (nt >> 16) & 0xff, (nt >> 24) & 0xff, sn & 0xff, (sn >> 8) & 0xff, (sn >> 16) & 0xff, (sn >> 24) & 0xff);
            fclose(cf);
        }
        if (on) source_activity(fd, addr, fb, inst, nr, 2);
        return;
    }
    if (on) {
        unsigned char a[3] = { sh >> 8, sh & 0xff, nr }; sh++;
        send_msg(fd, addr, 0x0100, fb, inst, 0x101, 0x06, 0x0100, 2, a, 3);                 /* Allocate */
        unsigned char b[4] = { sh >> 8, sh & 0xff, nr, 1 }; sh++;
        send_msg(fd, addr, 0x0100, fb, inst, 0x103, 0x06, 0x0100, 2, b, 4);                 /* SourceActivity on */
    } else {
        unsigned char b[4] = { sh >> 8, sh & 0xff, nr, 0 }; sh++;
        send_msg(fd, addr, 0x0100, fb, inst, 0x103, 0x06, 0x0100, 2, b, 4);                 /* SourceActivity off */
        unsigned char a[3] = { sh >> 8, sh & 0xff, nr }; sh++;
        send_msg(fd, addr, 0x0100, fb, inst, 0x102, 0x06, 0x0100, 2, a, 3);                 /* DeAllocate */
    }
}
static uint16_t hsct[16]; static int nhsct;
static void hsct_publish(uint16_t cm_addr, uint8_t inst) {
    unsigned char d[2 + 16 * 3]; int i, n = 2; unsigned st = getenv("EMU_HSCT_STATE") ? (unsigned)atoi(getenv("EMU_HSCT_STATE")) : 0;   /* per-connection Muted flag: 0 = audible */
    d[0] = 0; d[1] = 0;
    for (i = 0; i < nhsct; i++) { d[n++] = hsct[i] >> 8; d[n++] = hsct[i] & 0xff; d[n++] = st; }
    char line[200]; int k = snprintf(line, sizeof line, "%04x 03 %02x C03 ", cm_addr, inst);
    for (i = 0; i < n; i++) k += snprintf(line + k, sizeof line - k, "%02x", d[i]);
    set_prop_line(line, 1);
    FILE *f = fopen("/dev/shmem/emu-audio-source", "w");
    if (f) { for (i = 0; i < nhsct; i++) fprintf(f, "%s0x%03x", i ? " " : "", hsct[i]); fprintf(f, "\n"); fclose(f); }
    fprintf(stderr, "jacinto: HSCT now %d connection(s)%s%s\n", nhsct, nhsct ? ", first label 0x" : "", "");
    for (i = 0; i < nhsct; i++) fprintf(stderr, "jacinto:   label 0x%03x state %u\n", hsct[i], st);
}
static int cm_control(int fd, const unsigned char *p, uint32_t len) {
    uint16_t tgt, src, fkt; memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2); memcpy(&fkt, p + 0x12, 2);
    /* 053 BuildHighSyncConnection {u16 sh, u16 label}, 054 RemoveHighSyncConnection {u16 sh, u16 label},
     * C05 HighSyncConnectionControl {u16 sh, u16 label, u8 ctl 0=build 1=remove}; all StartResultAck -> ResultAck {sh} */
    if (p[0x10] != 0x03 || p[0x14] != 0x06 || len - 0x1c < 4) return 0;
    if (fkt != 0xC05 && fkt != 0x053 && fkt != 0x054) return 0;
    if (fkt == 0xC05 && len - 0x1c < 5) return 0;
    const unsigned char *d = p + 0x1c; uint16_t label = (d[2] << 8) | d[3]; int i, j;
    int ctl = fkt == 0x054 ? 1 : fkt == 0x053 ? 0 : d[4];
    fprintf(stderr, "jacinto: %s %s label 0x%03x (sh %02x%02x)\n", fkt == 0xC05 ? "HighSyncConnectionControl" : "HighSyncConnection",
            ctl ? "REMOVE" : "BUILD", label, d[0], d[1]);
    for (i = j = 0; i < nhsct; i++) if (hsct[i] != label) hsct[j++] = hsct[i];
    nhsct = j;
    if (ctl) source_activate(fd, label, 0);
    if (!ctl) {   /* one entertainment connection at a time: a new build replaces the table (interrupt sources TODO) */
        if (!getenv("EMU_HSCT_KEEP")) { for (i = 0; i < nhsct; i++) source_activate(fd, hsct[i], 0); nhsct = 0; }
        if (nhsct < 16) hsct[nhsct++] = label;
        source_activate(fd, label, 1);
    }
    send_msg(fd, src, tgt, 0x03, p[0x11], fkt, 0x0D, tgt, 2, d, 2);       /* ResultAck {sh} */
    hsct_publish(tgt, p[0x11]);
    return 1;
}


/* ---- virtual HUD / KOMBI terminal (HUD_Terminal FBlock 82, Kombi E0, HUDInterface E1) ----------------------------
 * The navigation (NavNBTHighController, MOST 0x2017) draws the HUD and the freely programmable cluster remotely:
 * CreateInstance, ImageAddBitmap/Polygon/Circle, TextareaSetText, Potentiometer (distance bar), CurrentGuidingStep ...
 * Function IDs from the nav's MOST_HUDTERMINAL_xxxh names.  Every call is logged (stderr + /fs/sda1/emu-hud.bin raw
 * records {u32 len, msg}) and acknowledged; CreateInstance/GetInstanceId/ImageAddBitmap return fresh ids. */
static const struct { uint16_t f; const char *n; } hudfn[] = {
    {0x200,"CreateInstance"},{0x201,"GetInstanceId"},{0x203,"ReleaseInstance"},{0x204,"SetVisibility"},{0x205,"IsVisible"},
    {0x20E,"SwitchVisibility"},{0x210,"TextareaSetText"},{0x211,"KOMBITextareaSetFormat"},{0x215,"ImageSetRotation"},
    {0x218,"ImageSetLineColor"},{0x219,"ImageSetLineWidth"},{0x21B,"ImageSetFillColor"},{0x21C,"ImageSetFillMode"},
    {0x21D,"ImageAddPolygon"},{0x21E,"ImageAddCircle"},{0x21F,"ImageRemoveItem"},{0x220,"ImageRemoveAllItems"},
    {0x226,"PotentiometerSetType"},{0x227,"PotentiometerSetValue"},{0x229,"PotentiometerSetRange"},{0x22B,"FrameAddItem"},
    {0x300,"TerminalInterface"},{0xC03,"ImageSetTextareaFormat"},{0xC04,"ImageGetSize"},{0xC05,"ImageAddBitmap"},
    {0xC06,"ImageSetPositionRotation"},{0xC07,"AnimationSetGuidingStep"},{0xC08,"CurrentGuidingStep"},{0xC09,"ImageAddCircleDiameter"},
    {0x000,"FktIDs"},{0x001,"Notification"},{0x002,"NotificationCheck"} };
static const char *hud_name(unsigned fb, unsigned f) {
    unsigned i; if (fb != 0x82 && f >= 0x100) return "?";
    for (i = 0; i < sizeof hudfn / sizeof hudfn[0]; i++) if (hudfn[i].f == f) return hudfn[i].n;
    return "?";
}
/* HUD ring for the live viewer: /dev/shmem/emu-hud = struct hring + byte ring; records u32 len + raw telegram
 * (header 0x1c + data), as received from the HU, followed by our replies (dir bit: len | 0x80000000). */
struct hring { uint32_t magic, size, wpos, pad; unsigned char d[]; };
#define HRING_SZ (256u << 10)
static struct hring *hr;
static pthread_mutex_t hrlock = PTHREAD_MUTEX_INITIALIZER;
static void hud_ring_put1(const unsigned char *p, uint32_t len, int tx) {
    uint32_t i, l = len | (tx ? 0x80000000u : 0);
    if (!hr) {
        int f = shm_open("/emu-hud", O_RDWR | O_CREAT, 0666);
        if (f < 0) return;
        ftruncate(f, sizeof *hr + HRING_SZ);
        hr = mmap(NULL, sizeof *hr + HRING_SZ, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); close(f);
        if (hr == MAP_FAILED) { hr = NULL; return; }
        hr->size = HRING_SZ; hr->wpos = 0; hr->magic = 0x31445548;   /* "HUD1" */
    }
    if (len > HRING_SZ / 4) return;
    for (i = 0; i < 4; i++) hr->d[(hr->wpos + i) % HRING_SZ] = (unsigned char)(l >> (8 * i));
    for (i = 0; i < len; i++) hr->d[(hr->wpos + 4 + i) % HRING_SZ] = p[i];
    __sync_synchronize(); hr->wpos += 4 + len;
}
static void hud_ring_put(const unsigned char *p, uint32_t len, int tx) { pthread_mutex_lock(&hrlock); hud_ring_put1(p, len, tx); pthread_mutex_unlock(&hrlock); }
/* the head unit's whole registry (published by the most-bl shim as "address fbkey" lines) -> the cluster, as a telegram
 * 0100 -> 0100 02.00.F02 op C {u16 n, (u16 address, u16 fbkey)...}, again whenever it changed */
static void *kombi_registry(void *arg) {
    static unsigned char b[0x1c + 2 + 4 * 256], old[sizeof b]; int oldn = 0; (void)arg;
    for (;; sleep(2)) {
        FILE *f = fopen("/dev/shmem/emu-most-registry", "r"); unsigned a, k; int n = 0; uint16_t v; if (!f) continue;
        memset(b, 0, 0x1c); v = 0x0100; memcpy(b + 0xc, &v, 2); memcpy(b + 0xe, &v, 2); b[0x10] = 0x02; v = 0xF02; memcpy(b + 0x12, &v, 2); b[0x14] = 0x0C;
        while (n < 256 && fscanf(f, "%x %x", &a, &k) == 2) { unsigned char *q = b + 0x1c + 2 + 4 * n++; q[0] = a; q[1] = a >> 8; q[2] = k; q[3] = k >> 8; }
        fclose(f); b[0x1c] = n; b[0x1d] = 0; n = 0x1c + 2 + 4 * n;
        if (n > 0x1e && (n != oldn || memcmp(b, old, n))) { memcpy(old, b, n); oldn = n; hud_ring_put(b, n, 0); }
    }
    return NULL;
}
/* HUD_Terminal result parameters (after SenderHandle), from the nav's proxy declarations (NavNBTHighController
 * CHBParaNumber/String/Stream members per function, see NOTES 2026-12-19): 200/201 -> u16 InstanceID,
 * 205 -> bool visible, 210 -> u8, C04 -> u16 width, u16 height.  Everything else: no result data. */
static unsigned char hud_vis[1024];
/* Real cluster connected (kombi/ = BMW's 6WB firmware; the live window carries the telegrams both ways): its FBlocks
 * (82 HUD_Terminal, E0 KombiInterface, 06) are answered by the cluster itself, and the status messages the head unit sends
 * to the cluster's subscriptions (CA list, 52 navigation, CD) go to it.  EMU_KOMBI=1 or the command "KOMBI 0|1". */
static int kombi_on = -1;
/* Speed of the MOST bus for the drawings (HUD_Terminal 82), as measured in a car (aacp docs/CLUSTER-HUDTERMINAL.md, its nbt_cluster
 * --bench): control channel (transmission type 0, 4) MOST_US microseconds a byte, and a message above about 6 KB comes back as
 * ErrorAck 0C 01 (segmentation error); asynchronous channel (type 1..3) faster and without that limit.  The shim in most-bl
 * puts the type into p[8].  Each channel keeps its order.  Everything else goes at once. */
#define MOST_MAX 6144
static const double MOST_US[2] = { 115, 37 };
#define MOST_PIC 0.06         /* and this long (seconds) once for each picture (C05), so that the whole time fits the car's */
struct pmsg { struct pmsg *next; double at; uint32_t len; unsigned char d[]; };
static struct pch { pthread_mutex_t m; pthread_cond_t c; struct pmsg *first, *last; int on; double free; } pch[2] = { { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER }, { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER } };
static int hud_send(int fd, uint16_t tgt, uint16_t src, uint8_t fb, uint8_t inst, uint16_t fkt, uint8_t op, const unsigned char *r, int n);
static void *most_channel(void *arg) {
    int k = (int)(intptr_t)arg; struct pch *q = &pch[k];
    for (;;) {
        struct pmsg *e; double w; int bad;
        pthread_mutex_lock(&q->m); while (!q->first) pthread_cond_wait(&q->c, &q->m); e = q->first; if (!(q->first = e->next)) q->last = NULL; pthread_mutex_unlock(&q->m);
        bad = k == 0 && e->len - 0x1c > MOST_MAX;
        if (q->free < e->at) q->free = e->at;
        q->free += (bad ? MOST_MAX : e->len - 0x1c) * MOST_US[k] / 1e6 + (!bad && e->d[0x12] == 0x05 && e->d[0x13] == 0x0c ? MOST_PIC : 0); w = q->free - now(); if (w > 0.0005) usleep((useconds_t)(w * 1e6));
        if (bad) { unsigned char r[4] = { e->d[0x1c], e->d[0x1d], 0x0c, 0x01 }; uint16_t tgt, src, fkt; memcpy(&tgt, e->d + 0xc, 2); memcpy(&src, e->d + 0xe, 2); memcpy(&fkt, e->d + 0x12, 2);
            hud_send(client_fd, src, tgt, 0x82, e->d[0x11], fkt, 9, r, 4); }
        else hud_ring_put(e->d, e->len, 0);
        free(e);
    }
    return NULL;
}
static void most_pace(const unsigned char *p, uint32_t len) {
    int k = p[8] >= 1 && p[8] <= 3; struct pch *q = &pch[k]; struct pmsg *e = malloc(sizeof *e + len);
    if (!e) return;
    e->next = NULL; e->at = now(); e->len = len; memcpy(e->d, p, len);
    pthread_mutex_lock(&q->m); if (!q->on) { pthread_t t; q->on = 1; pthread_create(&t, NULL, most_channel, (void *)(intptr_t)k); }
    if (q->last) q->last->next = e; else q->first = e; q->last = e; pthread_cond_signal(&q->c); pthread_mutex_unlock(&q->m);
}
static int kombi_forward(const unsigned char *p, uint32_t len) {
    uint16_t tgt, fkt; unsigned fb = p[0x10], op = p[0x14]; memcpy(&tgt, p + 0xc, 2); memcpy(&fkt, p + 0x12, 2);
    if (kombi_on < 0) kombi_on = getenv("EMU_KOMBI") ? atoi(getenv("EMU_KOMBI")) : 0;
    if (!kombi_on) return 0;
    if (tgt != 0x0100 && tgt != 0x0101) return 0;
    if (fb == 0x15) hud_ring_put(p, len, 0);
    if (fb == 0x82) { most_pace(p, len); return 1; }
    if (fb == 0xE0 || fb == 0x06) { hud_ring_put(p, len, 0); return 1; }
    if (op >= 0x09 && (fb == 0x52 || fb == 0xCA || fb == 0xCD)) { hud_ring_put(p, len, 0); return 1; }
    return 0;
}
static int hud_send(int fd, uint16_t tgt, uint16_t src, uint8_t fb, uint8_t inst, uint16_t fkt, uint8_t op,
                    const unsigned char *r, int n) {
    unsigned char b[0x1c + 64]; uint16_t v;
    memset(b, 0, 0x1c); memcpy(b + 0xc, &tgt, 2); memcpy(b + 0xe, &src, 2); b[0x10] = fb; b[0x11] = inst;
    v = fkt; memcpy(b + 0x12, &v, 2); b[0x14] = op; memcpy(b + 0x1c, r, n);
    hud_ring_put(b, 0x1c + n, 1);
    return send_msg(fd, tgt, src, fb, inst, fkt, op, src, 2, r, n);
}
static int hud_handle(int fd, const unsigned char *p, uint32_t len) {
    uint16_t tgt, src, fkt; unsigned dl = len > 0x1c ? len - 0x1c : 0, i; const unsigned char *d = p + 0x1c;
    unsigned fb = p[0x10], inst = p[0x11], op = p[0x14]; static unsigned next_id = 1; static FILE *raw;
    char hx[3 * 48 + 8]; int k = 0;
    memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2); memcpy(&fkt, p + 0x12, 2);
    if (tgt == 0x0100 && fb == 0xCA && fkt >= 0xC00) { hud_ring_put(p, len, 0); return 0; }   /* the HMI's cluster list (KIList) */
    if ((tgt != 0x0100 && tgt != 0x0101) || (fb != 0x82 && fb != 0xE0 && fb != 0xE1)) return 0;
    for (i = 0; i < dl && i < 48; i++) k += snprintf(hx + k, sizeof hx - k, "%02x ", d[i]);
    fprintf(stderr, "jacinto: HUD %04x->%04x %02X.%02X.%03X %-24s op %X len %u: %s%s\n", src, tgt, fb, inst, fkt, hud_name(fb, fkt), op, dl, hx, dl > 48 ? "..." : "");
    if (!raw) raw = fopen(getenv("EMU_HUD_RAW") ? getenv("EMU_HUD_RAW") : "/fs/sda1/emu-hud.bin", "ab");
    if (raw) { fwrite(&len, 4, 1, raw); fwrite(p, 1, len, raw); fflush(raw); }
    hud_ring_put(p, len, 0);
    if (fkt == 0x001 && op == 0x00) return !fblock_known(tgt, fb, inst);   /* Notification.Set: answered from the property
                                                                      * table (emu-most-props.txt) when it has this FBlock */
    if (op == 0x01 && fblock_known(tgt, fb, inst)) return 0;          /* Get: property table too */
    if (fb == 0x82 && (op == 0x06 || op == 0x02) && dl >= (op == 0x06 ? 2u : 0u)) {    /* StartResultAck {sh, ..} / StartResult */
        const unsigned char *a = d + (op == 0x06 ? 2 : 0); unsigned al = dl - (op == 0x06 ? 2 : 0);
        unsigned char r[16]; int n = 0;
        if (op == 0x06) { r[n++] = d[0]; r[n++] = d[1]; }
        if (fkt == 0x200 || fkt == 0x201) {
            unsigned id = next_id++; r[n++] = id >> 8; r[n++] = (unsigned char)id;
            if (id < sizeof hud_vis) hud_vis[id] = 0;
            fprintf(stderr, "jacinto: HUD   -> instance %u\n", id);
        }
        if (fkt == 0x204 && al >= 3) { unsigned id = a[0] << 8 | a[1]; if (id < sizeof hud_vis) hud_vis[id] = a[2] != 0; }
        if (fkt == 0x205) { unsigned id = al >= 2 ? (unsigned)(a[0] << 8 | a[1]) : 0; r[n++] = id < sizeof hud_vis ? hud_vis[id] : 0; }
        if (fkt == 0x210) r[n++] = 0;
        if (fkt == 0xC04) {   /* ImageGetSize: virtual HUD/cluster image area (EMU_HUD_W/H, default 400x240) */
            unsigned w = getenv("EMU_HUD_W") ? atoi(getenv("EMU_HUD_W")) : 400, h = getenv("EMU_HUD_H") ? atoi(getenv("EMU_HUD_H")) : 240;
            r[n++] = w >> 8; r[n++] = (unsigned char)w; r[n++] = h >> 8; r[n++] = (unsigned char)h;
        }
        hud_send(fd, src, tgt, fb, inst, fkt, op == 0x06 ? 0x0D : 0x0C, r, n);   /* ResultAck / Result */
        return 1;
    }
    if (op == 0x01) fprintf(stderr, "jacinto: HUD   Get %03X not served\n", fkt);
    return 1;
}
/* HUDIN src tgt fkt op hex: feed a HUD_Terminal telegram into hud_handle as if a HU process had sent it (tests the
 * virtual cluster/HUD path without nav guidance; replies go to client_fd like real ones). */
static void hud_inject(const char *line) {
    unsigned src, tgt, fkt, op; char h[2100]; unsigned char b[0x1c + 1024]; int n = 0; uint16_t v;
    h[0] = 0;
    if (sscanf(line, "%x %x %x %x %2047s", &src, &tgt, &fkt, &op, h) < 4) return;
    memset(b, 0, 0x1c); n = hexbytes(h, b + 0x1c, 1024);
    v = tgt; memcpy(b + 0xc, &v, 2); v = src; memcpy(b + 0xe, &v, 2); b[0x10] = 0x82; b[0x11] = 0;
    v = fkt; memcpy(b + 0x12, &v, 2); b[0x14] = op;
    b[0x11] = kombi_on > 0 ? 2 : 0; if (kombi_forward(b, 0x1c + n)) return;
    hud_handle(client_fd, b, 0x1c + n);
}

static int props_handle(int fd, const unsigned char *p, uint32_t len) {
    uint16_t tgt, src, fkt; unsigned dl = len - 0x1c; const unsigned char *d = p + 0x1c; int i;
    memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2); memcpy(&fkt, p + 0x12, 2);
    if (hud_handle(fd, p, len)) return 1;
    if (!fblock_known(tgt, p[0x10], p[0x11])) return 0;
    if (fkt == 0x001 && p[0x14] == 0x00 && dl >= 3) {             /* Notification.Set */
        for (i = 3; i + 1 < (int)dl; i += 2) {
            unsigned f = (d[i] << 8) | d[i + 1]; struct prop *pr;
            pthread_mutex_lock(&plock);
            pr = find_prop(tgt, p[0x10], p[0x11], f, 0);
            if (pr) {
                int k; for (k = 0; k < pr->nsubs && pr->subs[k] != src; k++) ;
                if (k == pr->nsubs && k < 8) pr->subs[pr->nsubs++] = src;
                send_msg(fd, src, tgt, pr->fb, pr->inst, pr->fkt, 0x0C, tgt, 2, pr->d, pr->len);
            } else fprintf(stderr, "jacinto: no value for %02X.%02X.%03X (subscription from %04x)\n", p[0x10], p[0x11], f, src);
            pthread_mutex_unlock(&plock);
        }
        return 1;
    }
    if (p[0x14] == 0x01 && fkt >= 0x100) {                             /* Get */
        struct prop *pr; pthread_mutex_lock(&plock); pr = find_prop(tgt, p[0x10], p[0x11], fkt, 0);
        if (pr) send_msg(fd, src, tgt, pr->fb, pr->inst, pr->fkt, 0x0C, tgt, 2, pr->d, pr->len);
        pthread_mutex_unlock(&plock); return 1;
    }
    if (cm_control(fd, p, len)) return 1;
    if (fkt >= 0x100) { method_hook(fd, p, len); return 1; }
    return 1;
}
struct meth { uint8_t fb; uint16_t fkt; uint8_t opin, opout; int echo; uint32_t len; unsigned char d[256]; };
static struct meth meths[64]; static int nmeths;
static void load_methods(void) {
    const char *fn = getenv("EMU_MOST_METHODS") ? getenv("EMU_MOST_METHODS") : "/boot/bin/emu-most-methods.txt";
    FILE *f = fopen(fn, "r"); char line[700];
    if (!f) return;
    while (fgets(line, sizeof line, f) && nmeths < 64) {
        unsigned fb, fk, oi, oo; char hex[600] = "";
        if (line[0] == '#' || sscanf(line, "%x %x %x %x %599s", &fb, &fk, &oi, &oo, hex) < 4) continue;
        meths[nmeths].fb = fb; meths[nmeths].fkt = fk; meths[nmeths].opin = oi; meths[nmeths].opout = oo;
        meths[nmeths].echo = hex[0] == '='; meths[nmeths].len = meths[nmeths].echo ? 0 : hexbytes(hex, meths[nmeths].d, 256); nmeths++;
    }
    fclose(f); fprintf(stderr, "jacinto: %d method replies from %s\n", nmeths, fn);
}
static void method_hook(int fd, const unsigned char *p, uint32_t len) {
    uint16_t tgt, src, fkt; int i; memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2); memcpy(&fkt, p + 0x12, 2);
    for (i = 0; i < nmeths; i++) if (meths[i].fb == p[0x10] && meths[i].fkt == fkt && meths[i].opin == p[0x14]) {
        if (meths[i].echo) send_msg(fd, src, tgt, p[0x10], p[0x11], fkt, meths[i].opout, tgt, 2, p + 0x1c, len - 0x1c);
        else send_msg(fd, src, tgt, p[0x10], p[0x11], fkt, meths[i].opout, tgt, 2, meths[i].d, meths[i].len);
        return;
    }
    fprintf(stderr, "jacinto: unhandled method %02X.%02X.%03X op %X from %04x\n", p[0x10], p[0x11], fkt, p[0x14], src);
}

/* Network part of the MOST registry: most-bl sends its local registry to the Jacinto as internal message
 * 02.00.F02 op C (0x1000 -> 0x1000, data u16 LE 2, then {u16 LE addr, u16 LE fblock<<8|inst} per entry) and takes the
 * same message from the Jacinto as the network's FBlocks, merged into every registry it hands to its clients
 * (most-bl 0x806ffaa).  So the FBlocks "on the Jacinto" (and the controller) survive reconfigurations.
 * EMU_JACINTO_REG="addr:fbkey,..." (default below). */
static void send_netreg(int fd) {
    const char *e = getenv("EMU_JACINTO_REG") ? getenv("EMU_JACINTO_REG") : "0131:E501,0100:0300,0100:2000,0100:240B";
    unsigned char d[2 + 4 * 64]; int n = 2; char es[600], *t, *sv;
    d[0] = 2; d[1] = 0;
    snprintf(es, sizeof es, "%s", e);
    for (t = strtok_r(es, ",", &sv); t && n < (int)sizeof d - 4; t = strtok_r(NULL, ",", &sv)) {
        unsigned a, b; if (sscanf(t, "%x:%x", &a, &b) != 2) continue;
        d[n++] = a & 0xff; d[n++] = a >> 8; d[n++] = b & 0xff; d[n++] = b >> 8;
    }
    send_msg(fd, 0x1000, 0x1000, 0x02, 0x00, 0xF02, 0x0C, 0xf0000000, 0, d, n);
    fprintf(stderr, "jacinto: network registry sent (%d entries)\n", (n - 2) / 4);
}

static int netreg_present(const unsigned char *d, unsigned dl) {
    const char *e = getenv("EMU_JACINTO_REG") ? getenv("EMU_JACINTO_REG") : "0131:E501,0100:0300,0100:2000,0100:240B";
    char es[600], *t, *sv; unsigned i;
    snprintf(es, sizeof es, "%s", e);
    for (t = strtok_r(es, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) {
        unsigned a, b, found = 0; if (sscanf(t, "%x:%x", &a, &b) != 2) continue;
        for (i = 2; i + 3 < dl; i += 4) if ((d[i] | d[i + 1] << 8) == a && (d[i + 2] | d[i + 3] << 8) == b) found = 1;
        if (!found) return 0;
    }
    return 1;
}

static void handle(int fd, const unsigned char *p, uint32_t len) {
    uint16_t fkt; logmsg("RX", p, len);
    if (len < 0x1c) return;
    memcpy(&fkt, p + 0x12, 2);
    if (kombi_forward(p, len)) return;
    if (props_handle(fd, p, len)) return;
    if (p[0x10] == 0x02 && p[0x11] == 0 && fkt == 0xF02) {        /* client hello -> MOST communication OK */
        unsigned char ok[3] = {1, 0, 1};
        /* hello / registry update from most-bl: answer only if our network entries are missing from it
         * (most-bl echoes the merged list back; answering every echo would loop) */
        static int said_ok;
        if (!said_ok) { send_msg(fd, 0x1000, 0x1000, 0x02, 0x00, 0xF00, 0x0C, 0xf0000000, 0, ok, 3); said_ok = 1; }
        if (!netreg_present(p + 0x1c, len - 0x1c)) send_netreg(fd);
        return;
    }
    /* CentralControlSystem: answer Notification.Set (fkt 001 op 0, data 01 ffff FktID) with the current status of that
     * property like a real controller does - the HMI only sends its RotaryEncoderConfig after it has seen a status */
    if (p[0x10] == 0xE5 && fkt == 0x001 && p[0x14] == 0x00 && len - 0x1c >= 5) {
        uint16_t tgt, src; memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2);
        if (ccs_hmi != src) fprintf(stderr, "jacinto: HMI controller address is %04x\n", src);
        ccs_hmi = src;
        unsigned f = (p[0x1c + 3] << 8) | p[0x1c + 4];
        unsigned char st[7] = { 0x01, 0x1d, ccs_handle, ccs_pos >> 8, ccs_pos & 0xff, 0x1e, 0x00 };
        if (f == 0xC10) send_msg(fd, src, tgt, 0xE5, p[0x11], 0xC10, 0x0C, tgt, 2, st, 7);
        if (f == 0xC20) { st[3] = 0; st[4] = 0; st[5] = 0x1e; st[6] = 0; send_msg(fd, src, tgt, 0xE5, p[0x11], 0xC20, 0x0C, tgt, 2, st, 7); }
    }
    /* CentralControlSystem (iDrive controller, FBlock E5): acknowledge RotaryEncoderConfig.Set with its status */
    if (p[0x10] == 0xE5 && fkt == 0xC30 && p[0x14] == 0x00) {
        uint16_t tgt, src; memcpy(&tgt, p + 0xc, 2); memcpy(&src, p + 0xe, 2);
        ccs_hmi = src;
        unsigned char ack[4];
        memcpy(ccs_cfg, p + 0x1c, len - 0x1c < sizeof ccs_cfg ? len - 0x1c : sizeof ccs_cfg); ccs_cfglen = len - 0x1c;
        /* status: sender (ZBE=2), receiver (HMI=0x1c), handle, ack (0 = ok) */
        ccs_handle = p[0x1c + 2]; ccs_cfg_t = now_s();
        if (len - 0x1c >= 8) ccs_pos = (p[0x1c + 6] << 8) | p[0x1c + 7];        /* start position from the config */ ack[0] = p[0x1c + 1]; ack[1] = p[0x1c]; ack[2] = ccs_handle; ack[3] = 0;
        send_msg(fd, src, tgt, 0xE5, p[0x11], 0xC30, 0x0C, tgt, 2, ack, 4);
    }
}

struct conn { int fd, port; };
static void *serve(void *arg) {
    struct conn c = *(struct conn *)arg; free(arg);
    static unsigned char buf[65536]; uint32_t have = 0; int n;
    fprintf(stderr, "jacinto[%d/%d] connected\n", c.port, c.fd);
    client_fd = c.fd;
    while ((n = read(c.fd, buf + have, sizeof buf - have)) > 0) {
        have += n;
        for (;;) {
            uint32_t len, tot;
            if (have < 4) break;
            memcpy(&len, buf, 4); tot = 4 + len + ((4 - len % 4) % 4);
            if (len > sizeof buf - 8) { fprintf(stderr, "bad telegram len %u, resync\n", len); have = 0; break; }
            if (have < tot) break;
            handle(c.fd, buf + 4, len);
            memmove(buf, buf + tot, have - tot); have -= tot;
        }
    }
    fprintf(stderr, "jacinto[%d/%d] closed (%s)\n", c.port, c.fd, n < 0 ? strerror(errno) : "eof");
    if (client_fd == c.fd) client_fd = -1;
    close(c.fd); return NULL;
}

static unsigned hx(const char *s) { return (unsigned)strtoul(s, NULL, 16); }
static void *injector(void *arg) {
    (void)arg;
    for (;;) {
        usleep(5000);
        /* the command file is only ever appended to (by scripts, emu-live): read complete lines from where we
         * stopped last time; never truncate or rename it (/dev/shmem has no rename, truncating loses appends) */
        static long consumed = 0;
        FILE *f = fopen(injfile, "r"); char line[2200];
        if (!f) continue;
        if (fseek(f, consumed, SEEK_SET)) { fclose(f); continue; }
        int any = 0;
        static char pend[256][600]; int np = 0, ip = 0;
        while (np < 256 && fgets(pend[np], sizeof pend[0], f)) {
            size_t L = strlen(pend[np]);
            if (!L || pend[np][L - 1] != '\n') break;           /* incomplete line: take it next time */
            consumed += (long)L;
            /* fast scrolling: merge consecutive "ROT n" lines into one */
            if (np && !strncmp(pend[np], "ROT ", 4) && !strncmp(pend[np - 1], "ROT ", 4)) {
                snprintf(pend[np - 1], sizeof pend[0], "ROT %d\n", atoi(pend[np - 1] + 4) + atoi(pend[np] + 4));
                continue;
            }
            np++;
        }
        fclose(f);
        while (ip < np && (strcpy(line, pend[ip++]), 1)) {
            char a[7][16], d[2100] = ""; unsigned char data[1024]; int k, dl = 0;
            /* sequencing: WAIT <ms> | SNAP <n> (next HMI frame -> frame_9NNN.ppm, see emu_display.c) */
            /* POWER <mode>: SimplePowerMode to the HMI's address (from the other HMI address), once it is known */
            if (!strncmp(line, "POWER ", 6)) {
                unsigned char pm = (unsigned char)atoi(line + 6); unsigned h;
                for (k = 0; k < 1800 && !ccs_hmi; k++) usleep(100000);
                h = ccs_hmi ? ccs_hmi : 0x2002;
                send_msg(client_fd, h, h == 0x2002 ? 0x2003 : 0x2002, 0xD1, 0x02, 0x430, 0x0C, h == 0x2002 ? 0x2003 : 0x2002, 2, &pm, 1);
                fprintf(stderr, "jacinto: power mode %u -> %04x\n", pm, h);
                any = 1; continue;
            }
            if (!strncmp(line, "NETREG", 6)) { send_netreg(client_fd); any = 1; continue; }
            if (!strncmp(line, "PROP ", 5)) { set_prop_line(line + 5, 1); any = 1; continue; }
            if (!strncmp(line, "KOMBI ", 6)) { kombi_on = atoi(line + 6); fprintf(stderr, "jacinto: real cluster %s\n", kombi_on ? "connected" : "not connected"); any = 1; continue; }
            if (!strncmp(line, "HUDIN ", 6)) { hud_inject(line + 6); any = 1; continue; }
            if (!strncmp(line, "WAIT ", 5)) { usleep(atoi(line + 5) * 1000); any = 1; continue; }
            if (!strncmp(line, "SNAP ", 5)) {
                wait_ccs_ready();
                FILE *sf = fopen("/dev/shmem/emu-snap", "w"); if (sf) { fprintf(sf, "%d\n", atoi(line + 5)); fclose(sf); }
                fprintf(stderr, "jacinto: snap %d requested\n", atoi(line + 5));
                for (k = 0; k < 600 && access("/dev/shmem/emu-snap", F_OK) == 0; k++) usleep(100000);   /* until taken */
                any = 1; continue;
            }
            /* controller convenience commands: PUSH | KEY <bit|name> | TILT <dir 1/2/4/8>, each optionally followed by
             * DOWN (press only) or UP (release only) - like the real controller, the HMI times long presses itself;
             * without a suffix: press, 60 ms, release */
            if (!strncmp(line, "PUSH", 4) || !strncmp(line, "KEY ", 4) || !strncmp(line, "TILT ", 5)) {
                unsigned sc = 0x1e, sn = 1, x = 0, st, st_from = 1, st_to = 2; unsigned char pb[7];
                { char *e = line + strlen(line); while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
                  if (e - line > 5 && !strcmp(e - 5, " DOWN")) { st_to = 1; e[-5] = 0; }
                  else if (e - line > 3 && !strcmp(e - 3, " UP")) { st_from = 2; e[-3] = 0; } }
                wait_ccs_ready();
                if (line[0] == 'K') {          /* KEY <bit> or a name; bit -> HMI keyCode: 1->1 2->2 4->3 8->5 10->4 20->7 40->6 */
                    static const struct { const char *n; unsigned b; } kn[] = { {"MENU",1}, {"BACK",2}, {"OPTION",4}, {"K5",8}, {"K4",0x10}, {"K7",0x20}, {"K6",0x40} };
                    sc = 0x00; sn = (unsigned)strtoul(line + 4, NULL, 0);
                    for (k = 0; k < 7; k++) if (!strncasecmp(line + 4, kn[k].n, strlen(kn[k].n))) sn = kn[k].b;
                }
                if (line[1] == 'I') { sc = 0x1d; sn = 0; x = (unsigned)strtoul(line + 5, NULL, 0); }
                for (st = st_from; st <= st_to; st++) {      /* 1 = pressed, then 0 = released */
                    pb[0] = 0x01; pb[1] = 0x1d; pb[2] = ccs_handle; pb[3] = st == 1 ? 1 : 0; pb[4] = x; pb[5] = sc; pb[6] = sn;
                    send_msg(client_fd, ccs_hmi ? ccs_hmi : 0x2002, 0x0131, 0xE5, 0x01, 0xC20, 0x0C, 0x0131, 2, pb, 7);
                    if (st == 1 && st_to == 2) usleep(60000);
                }
                any = 1; continue;
            }
            if (!strncmp(line, "ROT ", 4) || !strncmp(line, "T ", 2)) {
                /* "T tgt src fb inst fkt op template [delta]": HH -> config handle, PPPP -> position BE, pppp -> LE */
                char tpl[200]; int delta = 0, n2;
                if (line[0] == 'R') wait_ccs_ready();
                if (line[0] == 'R') { delta = atoi(line + 4); snprintf(line, sizeof line, "T %04x 0131 E5 01 C10 C %s %d", ccs_hmi ? ccs_hmi : 0x2002, getenv("EMU_ROT_TPL") ? getenv("EMU_ROT_TPL") : "011dHHPPPP1e00", delta); }
                n2 = sscanf(line + 2, "%15s %15s %15s %15s %15s %15s %199s %d", a[0], a[1], a[2], a[3], a[4], a[5], tpl, &delta);
                if (n2 < 7) continue;
                ccs_pos = (ccs_pos + delta) & 0xffff;
                for (k = 0; tpl[k]; k++) {
                    char hv[5];
                    if (!strncmp(tpl + k, "HH", 2)) { snprintf(hv, 3, "%02x", ccs_handle & 0xff); memcpy(tpl + k, hv, 2); k++; }
                    else if (!strncmp(tpl + k, "PPPP", 4)) { snprintf(hv, 5, "%04x", ccs_pos); memcpy(tpl + k, hv, 4); k += 3; }
                    else if (!strncmp(tpl + k, "pppp", 4)) { snprintf(hv, 5, "%02x%02x", ccs_pos & 0xff, ccs_pos >> 8); memcpy(tpl + k, hv, 4); k += 3; }
                }
                snprintf(d, sizeof d, "%s", tpl);
            } else
            if (line[0] == '#' || sscanf(line, "%15s %15s %15s %15s %15s %15s %2099s", a[0], a[1], a[2], a[3], a[4], a[5], d) < 6) continue;
            for (k = 0; d[2 * k] && d[2 * k + 1] && k < 1024; k++) { char h[3] = {d[2 * k], d[2 * k + 1], 0}; data[k] = (unsigned char)strtoul(h, NULL, 16); }
            dl = k; any = 1;
            send_msg(client_fd, hx(a[0]), hx(a[1]), hx(a[2]), hx(a[3]), hx(a[4]), hx(a[5]), hx(a[1]), 2, data, dl);
        }
        (void)any;
    }
    return NULL;
}

static void *listener(void *arg) {
    int port = (int)(intptr_t)arg, one = 1;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa; memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET; sa.sin_port = htons(port); sa.sin_addr.s_addr = inet_addr(addr);
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) || listen(s, 8)) {
        fprintf(stderr, "jacinto: port %d: %s\n", port, strerror(errno)); return NULL;
    }
    fprintf(stderr, "jacinto: listening on %s:%d\n", addr, port);
    for (;;) {
        int fd = accept(s, NULL, NULL);
        if (fd < 0) continue;
        setsockopt(fd, IPPROTO_TCP, 1 /* TCP_NODELAY */, &one, sizeof one);
        struct conn *c = malloc(sizeof *c); c->fd = fd; c->port = port;
        pthread_t t; pthread_create(&t, NULL, serve, c); pthread_detach(t);
    }
}

int main(int argc, char **argv) {
    int i = 1;
    for (; i + 1 < argc && argv[i][0] == '-'; i += 2) {
        if (!strcmp(argv[i], "-a")) addr = argv[i + 1];
        else if (!strcmp(argv[i], "-i")) injfile = argv[i + 1];
    }
    if (i >= argc) { fprintf(stderr, "usage: emu-jacinto [-a addr] [-i injectfile] port...\n"); return 1; }
    setvbuf(stderr, NULL, _IOLBF, 0);
    load_props(); load_methods();
    pthread_t it; pthread_create(&it, NULL, injector, NULL); pthread_create(&it, NULL, kombi_registry, NULL);
    for (; i < argc; i++) { pthread_t t; pthread_create(&t, NULL, listener, (void *)(intptr_t)atoi(argv[i])); }
    for (;;) pause();
}

/* this toolchain sometimes emits fortified calls that QNX 6.5's libc lacks */
static void *mv(void *d, const void *s, size_t n) {
    unsigned char *dp = d; const unsigned char *sp = s;
    if (dp < sp) while (n--) *dp++ = *sp++; else { dp += n; sp += n; while (n--) *--dp = *--sp; }
    return d;
}
void *__memcpy_chk(void *d, const void *s, size_t n, size_t dl) { (void)dl; return mv(d, s, n); }
void *__memmove_chk(void *d, const void *s, size_t n, size_t dl) { (void)dl; return mv(d, s, n); }
void *__memset_chk(void *d, int c, size_t n, size_t dl) { unsigned char *p = d; (void)dl; while (n--) *p++ = (unsigned char)c; return d; }
