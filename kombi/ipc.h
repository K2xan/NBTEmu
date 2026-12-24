/* The vehicle-side controller ("KSS") as seen by the graphics firmware ("GSS").
 * Messages are exchanged at the function level instead of over the serial block link:
 *   start-up   channel 7: GSS 1 started -> KSS 11 started -> GSS 20 version -> KSS 21 match -> GSS ready -> KSS 10 ready -> GSS 4 -> KSS 18 run
 *   signals    PDURouter_receive_callback(id, data, length): <length> bytes big endian + 1 flag byte (0 = valid)
 * Signal script (-S file): "<million instructions> <signal> <hex bytes>", signal = name of the firmware's PDURouter_write_<signal>,
 * "ring" = list of FBlocks on the MOST ring, "most" = one MOST message. */
#define SCRATCH 0x1b000000u
static const char *opt_S; static int opt_i;
static u32 a_send, a_get, a_tx, a_rx, a_mgr, a_tab; static u64 save_ra, save_a0; static int inj;
struct ev { u64 at; int kind, id, len; u8 d[256]; }; static struct ev evq[4096]; static int evh, evt;
/* the queue stays sorted by time, so the handshake replies overtake later signals */
static void ev_add(u64 at, int kind, int id, const u8 *d, int len) {
    int k = evt, p; if ((evt + 1) % 4096 == evh) return;
    while (k != evh && evq[p = (k + 4095) % 4096].at > at) { evq[k] = evq[p]; k = p; }
    struct ev *e = &evq[k]; memset(e, 0, sizeof *e); e->at = at; e->kind = kind; e->id = id; e->len = len; if (len) memcpy(e->d, d, len); evt = (evt + 1) % 4096;
}
static int sig_find(const char *n, int *len) { char b[160]; int i; snprintf(b, sizeof b, "PDURouter_write_%s", n); u32 a = symaddr(b); if (a < 0x80000000u) return -1; for (i = 0; i < 382; i++) if (gw(a_tab + 20 * i + 16) == a) { *len = gw(a_tab + 20 * i + 4); return i; } return -1; }
/* own layouts: "<address> <hex bytes>" per line; the file of option -Y is taken over once, before the first picture is made */
static const char *opt_Y;
static void poke(const char *l) { char *e; unsigned v; u32 a = strtoul(l, &e, 16); while (*e == ' ') e++; if (a - 0x80000000u >= RAMSZ - 4096) return; for (; sscanf(e, "%2x", &v) == 1 && e[1]; e += 2) *host(a++ & 0x1fffffff) = v; }
static void poke_load(void) { char l[4000]; FILE *f = opt_Y ? fopen(opt_Y, "r") : NULL; opt_Y = NULL; if (!f) return; while (fgets(l, sizeof l, f)) if (l[0] != '#') poke(l); fclose(f); }
static void sig_load(void) {
    static int done; char l[700], n[120], h[560]; double t; FILE *f; if (done || !opt_S || !(f = fopen(opt_S, "r"))) { done = 1; return; } done = 1;
    while (fgets(l, sizeof l, f)) { u8 d[256]; int k = 0, len, id; if (l[0] == '#' || sscanf(l, "%lf %119s %559s", &t, n, h) != 3) continue; unsigned v; while (k < 255 && sscanf(h + 2 * k, "%2x", &v) == 1) { d[k++] = v; if (!h[2 * k]) break; }
        if (!strcmp(n, "ring") || !strcmp(n, "most")) { ev_add((u64)(t * 1e6), *n == 'r' ? 5 : 6, 0, d, k); continue; } if ((id = sig_find(n, &len)) < 0) { fprintf(stderr, "signal %s unknown\n", n); continue; } if (k != len) fprintf(stderr, "signal %s: %d bytes given, %d needed\n", n, k, len); d[k] = 0; ev_add((u64)(t * 1e6), 1, id, d, len + 1); }
    fclose(f);
}
/* CAN: the cluster also hears the gearbox directly and blanks the gear when both ways differ (safety function).  Message 3FD, every
 * 100 ms: checksum, gear << 4 | counter 0..14, position << 5 | program, 0, 0; made from the last pGear_GearData ("show" command). */
static u32 a_can, a_crc; static int id_gear = -1, can_on; static u8 can_g[2], can_m[16]; static u64 can_t;
static void can_gear(void) {
    static u8 cnt; u8 d[8] = { 0 }, c; int i; u32 T = a_crc; d[1] = can_g[1] << 4 | cnt; d[2] = (can_g[0] & 7) << 5 | (can_g[1] >> 4 & 7); cnt = (cnt + 1) % 15;
    c = *host((T + 0x39) & 0x1fffffff); c = *host((T + c) & 0x1fffffff); for (i = 1; i < 5; i++) c = *host((T + (c ^ d[i])) & 0x1fffffff); d[0] = c; ev_add(icount, 2, 0x3fd, d, 8); ev_add(icount, 3, id_gear, can_m, 11);   /* the gear signal itself is cyclic too */
}
static void can_find(void) { u32 f = symaddr("can_DriverMsgf3"), g = symaddr("can_Driver_DT_DISP_GRDT"); int n; if (f < 0x80000000u || g < 0x80000000u) return; id_gear = sig_find("pGear_GearData", &n);
    a_crc = (gw(f + 0x54) << 16) + (u32)(s32)(s16)gw(f + 0x58); a_can = (gw(g + 0x3c) << 16) + (u32)(s32)(s16)gw(g + 0x40); fprintf(stderr, "can: table %08x buffer %08x\n", a_crc, a_can); }
/* MOST ring: the cluster owns the network chip, which is replaced at the firmware's driver interface ("MAC"/"NHI").
 *   ff, kind, address hi lo, FBlock, instance, function >> 4, function << 4 | operation, length hi lo, data
 *   kind 0 control message, 10 long message, 80 packet; address = the other side.  The cluster is node 0100.
 * most_reg: who offers what: {address hi lo, FBlock, instance}...  Channel 4 of the block link (GSSreq/GSSack, KSSreq/KSSack) lets the
 * vehicle-side controller use the ring as well; it is only answered here. */
struct mmsg { u8 *d; int n; }; static struct mmsg mq[1024]; static int mqh, mqt, most_on; static u8 most_reg[1024]; static int most_nreg; static u64 most_t;
enum { M_UP, M_OK, M_REG, M_MSG, M_SEND, M_LONG, M_PKT, M_FIND, M_LEN, M_LIST, M_ADR, M_OFF, M_BAD, M_N }; static u32 a_m[M_N];
static const char *n_m[M_N] = { "CBIpcReceive", "MAC_OnConfigOk", "MAC_OnDecentralRegistry", "MAC_OnMessage", "NHI_SendMessage", "NHIMH_SendMessage", "nhi_packetizer_send_message", "NWS_FindLogicalAddr",
    "NWS_GetDecentralRegistryLength", "NWS_GetDecentralRegistry", "NHI_GetLogicalNodeAddress", "MAC_OnNetOff", "MAC_OnConfigNotOk" };
static void most_log(int out, const u8 *d, int n);
static void most_in(const u8 *d, int n) { if ((mqt + 1) % 1024 == mqh || n < 1 || n > 65535 || d[0] == 0xff && n < 10) return; mq[mqt].d = malloc(n); memcpy(mq[mqt].d, d, n); mq[mqt].n = n; mqt = (mqt + 1) % 1024; }
static void most_ring(void) { most_in((const u8 *)"\2", 1); }
static void most_boot(void) { if (!most_on) { most_on = 1; most_in((const u8 *)"\1", 1); if (most_nreg) most_ring(); } }
static int most_copy(u8 *b, u32 p, u32 n) { u32 i; if (n > 65500) n = 65500; for (i = 0; i < n; i++) { u8 *h = host((p + i) & 0x1fffffff); b[i] = h ? *h : 0; } return n; }
static void most_out(int k, u32 at) { static u8 b[65536]; u32 sp = r[29], op = gw(sp + 32) & 255, n = gw(sp + 40) & 0xffff, p = gw(sp + 48);
    if (k != M_SEND && p) p = gw(p); n = p ? most_copy(b + 10, p, n) : 0; b[0] = 0xff; b[1] = k == M_SEND ? 0 : k == M_LONG ? 0x10 : 0x80; b[2] = r[4] >> 8; b[3] = r[4]; b[4] = r[5]; b[5] = r[6]; b[6] = r[7] >> 4; b[7] = r[7] << 4 | op & 15; b[8] = n >> 8; b[9] = n; most_log(1, b, n + 10); }
static void most_uplink(u32 p, u32 n) { u8 b[8]; if (n != 6) return; most_copy(b, p, 6); if (!memcmp(b, "GSSreq", 6)) { most_in((const u8 *)"GSSack", 6); most_in((const u8 *)"KSSreq", 6); } else if (!memcmp(b, "KSSack", 6)) most_boot(); }
/* 0: not ours, 1: handled */
static void ipc_ret(u64 v);
static int most_call(u32 at) { int k, i; for (k = M_SEND; k < M_N; k++) if (at == a_m[k]) break; if (k == M_N || !at) return 0;
    if (k <= M_PKT) { most_out(k, at); ipc_ret(1); } else if (k == M_LEN) ipc_ret(most_nreg / 4); else if (k == M_ADR) ipc_ret(0x100); else if (k == M_OFF || k == M_BAD) ipc_ret(0);
    else if (k == M_FIND) { for (i = 0; i < most_nreg; i += 4) if (most_reg[i + 2] == (r[4] & 255) && most_reg[i + 3] == (r[5] & 255)) { u8 *h = host((u32)r[6] & 0x1fffffff); h[0] = most_reg[i + 1]; h[1] = most_reg[i]; break; } ipc_ret(i < most_nreg); }
    else { u32 n = r[4] & 0xffff; if (n > (u32)most_nreg) n = most_nreg; for (i = 0; i < (int)n; i++) *host((r[5] + i) & 0x1fffffff) = most_reg[i]; ipc_ret(n); }
    return 1; }
/* one queued message into the firmware: sets up the call, returns the function */
static u32 most_next(void) { struct mmsg m = mq[mqh]; u32 S = 0x80000000u | SCRATCH, f; mqh = (mqh + 1) % 1024;
    if (m.d[0] == 1) f = a_m[M_OK]; else if (m.d[0] == 2) f = a_m[M_REG]; else if (m.d[0] != 0xff) { memcpy(scratch, m.d, m.n); r[4] = 0; r[5] = m.n; r[6] = (u64)(s64)(s32)S; f = a_m[M_UP]; }
    else { u8 *d = m.d, h[16] = { 0 }; int n = m.n - 10; u32 p = S + 16; most_log(0, d, m.n); memcpy(h, &p, 4); h[4] = n; h[5] = n >> 8; h[6] = d[3]; h[7] = d[2]; h[8] = d[6] << 4 | d[7] >> 4; h[9] = d[6] >> 4; h[10] = d[4]; h[11] = d[5]; h[12] = d[7] & 15; memcpy(scratch, h, 16); memcpy(scratch + 16, d + 10, n); r[4] = (u64)(s64)(s32)S; f = a_m[M_MSG]; }
    free(m.d); return f; }
static void ipc_ret(u64 v) { r[2] = v; pc = (u32)r[31]; npc = pc + 4; inslot = 0; }
static void ipc_table(void);
static int ipc_call(u32 at) {
    if (most_call(at)) return 1;
    if (at == a_send && r[4] == 4) { most_uplink(gw((u32)r[29] + 32), r[7]); ipc_ret(0); return 1; }
    if (at == a_send) { u32 lun = r[4], cid = r[5], len = r[7], p = gw((u32)r[29] + 32), i; u8 one = 1, zero = 0; static u32 seen[32][8]; if (!(seen[lun & 31][cid >> 5 & 7] >> (cid & 31) & 1) || opt_i) {
        fprintf(stderr, "[%llu] GSS->KSS %u.%u len %u:", (unsigned long long)icount, lun, cid, len); for (i = 0; i < len && i < 24; i++) { u8 *h = host((p + i) & 0x1fffffff); fprintf(stderr, " %02x", h ? *h : 0); } fputc('\n', stderr); } seen[lun & 31][cid >> 5 & 7] |= 1u << (cid & 31);
        if (lun == 7) { u64 t = icount + 2000000; if (cid == 1) ev_add(t, 0, 11, &zero, 1); if (cid == 20) ev_add(t, 0, 21, &one, 1); { static int once, n4; if (cid == 22 && !once++) ev_add(t, 0, 10, &one, 1); if (cid != 22 && cid != 1 && cid != 20 && cid < 32 && !n4++) ev_add(t, 0, 18, &one, 1); } }
        ipc_ret(0); return 1; }
    if (at == a_tx) { u32 id = (u32)r[4] & 0xffff, p = r[5]; if (opt_i) { char b[80]; const char *s = "?"; (void)b; fprintf(stderr, "[%llu] signal out %u: %08x %08x\n", (unsigned long long)icount, id, gw(p), gw(p + 4)); } ipc_ret(0); return 1; }
    if (at == a_get) {
        if (!a_tab) { ipc_table(); can_find(); sig_load(); poke_load(); }
        if (can_on && !inj && icount >= can_t) { can_t = icount + 24000000; can_gear(); }
        if (inj) { r[4] = save_a0; r[31] = save_ra; inj = 0; }
        if (evh != evt && evq[evh].at <= icount) { struct ev *e = &evq[evh]; evh = (evh + 1) % 4096; if (e->kind == 5) { memcpy(most_reg, e->d, e->len); most_nreg = e->len; most_ring(); return 2; } if (e->kind == 6) { most_in(e->d, e->len); return 2; } memcpy(scratch, e->d, 256); save_a0 = r[4]; save_ra = r[31]; inj = 1;
            if (e->kind == 1 && e->id == id_gear) { can_on = e->d[2] >> 4 == 3 && a_can; can_g[0] = e->d[2]; can_g[1] = e->d[3]; memcpy(can_m, e->d, 11); }
            if (e->kind == 2) { int i; for (i = 0; i < 8; i++) *host((a_can + i) & 0x1fffffff) = e->d[i]; r[4] = 0; pc = symaddr("can_Driver_DT_DISP_GRDT"); r[31] = (u64)(s64)(s32)a_get; npc = pc + 4; inslot = 0; return 1; }
            if (e->kind != 3) fprintf(stderr, "[%llu] KSS->GSS %s %d len %d: %02x %02x %02x %02x\n", (unsigned long long)icount, e->kind ? "signal" : "control", e->id, e->len, e->d[0], e->d[1], e->d[2], e->d[3]);
            r[4] = e->id; if (e->kind) { r[5] = (u64)(s64)(s32)(0x80000000u | SCRATCH); r[6] = e->len - 1; pc = a_rx; } else { r[5] = e->len; r[6] = (u64)(s64)(s32)(0x80000000u | SCRATCH); pc = a_mgr; }
            r[31] = (u64)(s64)(s32)a_get; npc = pc + 4; inslot = 0; return 1; }
        if (mqh != mqt && a_m[M_MSG] && icount >= most_t) { most_t = icount + 240000; save_a0 = r[4]; save_ra = r[31]; inj = 1; pc = most_next(); r[31] = (u64)(s64)(s32)a_get; npc = pc + 4; inslot = 0; return 1; }
        return 2; }
    return at == a_rx || at == a_mgr ? 2 : 0;
}
static void ipc_init(void) { u32 *a[5] = { &a_send, &a_get, &a_tx, &a_rx, &a_mgr }; const char *n[5] = { "ipcSendReq", "ipcGetEvent", "PDURouter_transmit_callback", "PDURouter_receive_callback", "GSSManager_ipcCallback_Lun_v" }; int i;
    for (i = 0; i < 5; i++) { *a[i] = symaddr(n[i]); bpmap[(*a[i] & 0x1fffffff) >> 5] |= 1 << ((*a[i] >> 2) & 7); } for (i = 0; i < M_N; i++) { a_m[i] = symaddr(n_m[i]); if (a_m[i] < 0x80000000u) a_m[i] = 0; else if (i >= M_SEND) bpmap[(a_m[i] & 0x1fffffff) >> 5] |= 1 << ((a_m[i] >> 2) & 7); }
}
static void ipc_table(void) { u32 h = gw(a_rx + 0x38), l = gw(a_rx + 0x3c); a_tab = (h << 16) + (u32)(s32)(s16)l; }
