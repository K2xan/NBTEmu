/* interface table + per-interface behaviour for emu-dsi (versions as the HU clients request them) */

/* SysetService.DSYSSystemSettingsProxy (master side of stage1's syset proxy, CSysetSyncClient)
 *   requests 0..3 (0 = sent right after connect, no params)
 *   0x80000000 informationProxySync: u32 operationID, SyncParam {i32 which; 1: CHBBuffer(u32 len, bytes) | 2: i32 LastStoredChangeID}
 *   0x80000001 responseProxyStore:   u32 ChangeID                                                                        */
static void syset_proxy_req(iface_t *ifc, client_t *c, const dhdr_t *d, const unsigned char *p, int n) {
    if (d->id == 0) {
        /* answer with the stored settings tree (CSysetRootMeta binary stream); empty = all defaults */
        const char *f = getenv("EMU_DSI_SYNC_FILE");
        static unsigned char out[1 << 20]; uint32_t len = 0, v;
        FILE *fp = f ? fopen(f, "rb") : NULL;
        if (fp) { len = fread(out + 12, 1, sizeof out - 12, fp); fclose(fp); }
        if (getenv("EMU_DSI_SYNC_CHANGEID")) {      /* old behaviour: only a change id */
            uint32_t m[3] = { 1, 2, strtoul(getenv("EMU_DSI_SYNC_CHANGEID"), NULL, 0) };
            send_resp(c, RS_OK, 0x80000000u, d->seq, m, sizeof m); return;
        }
        v = 1; memcpy(out, &v, 4);                 /* operationID */
        v = 1; memcpy(out + 4, &v, 4);             /* SyncParam: buffer */
        memcpy(out + 8, &len, 4);
        lg("   sync buffer %s: %u bytes\n", f ? f : "(none)", len);
        send_resp(c, RS_OK, 0x80000000u, d->seq, out, 12 + len);
        return;
    }
    if (d->id == 2 && n >= 4) {                    /* doStore: u32 seqNr, CHBBuffer appData, CHBString appId */
        static uint32_t changeid = 1;
        uint32_t cid = changeid++;
        send_resp(c, RS_OK, 0x80000001u, d->seq, &cid, 4);
    }
    if (n > 0) {                                   /* keep whatever the proxy stores (doStore) for analysis */
        char fn[64]; FILE *fp; static int k;
        snprintf(fn, sizeof fn, "/fs/sda1/emu-dsi-store%d-req%u.bin", k++, d->id);
        if ((fp = fopen(fn, "wb"))) { fwrite(p, 1, n, fp); fclose(fp); lg("   saved %s\n", fn); }
    }
    if (d->id != 2) generic_request(ifc, c, d, p, n);
}


/* AudioRouter.DMMRouting 2.1 (the Jacinto's audio router), as seen from NBTMediaMainApp's DSI audio sources:
 *   request 0 srcInit {u32 srcID, ...}  -> 0x80000000 {u32 srcID, u32 NetID, u8 SubNetID, u32, variant(i32 0 = empty),
 *                                                       u32 Stat, CHBBuffer StatusInfo}   (fields 4-aligned)
 *   request 1 srcDestroy {u32 srcID, ...} -> 0x80000001 {u32 srcID, u32 NetID, u8 SubNetID, u32 Stat, CHBBuffer}
 * Every request is accepted (Stat 0, StatusInfo {0}); the audio itself goes through emu-ioamp. */
static void audiorouter_req(iface_t *ifc, client_t *c, const dhdr_t *d, const unsigned char *p, int n) {
    uint32_t srcid = 0, o[16]; int k = 0;
    if (n >= 4) memcpy(&srcid, p, 4);
    memset(o, 0, sizeof o);
    if (d->id == 0) {
        o[k++] = srcid; o[k++] = 0; o[k++] = 0 /* u8 SubNetID + pad */; o[k++] = 0; o[k++] = 0 /* variant: empty */;
        o[k++] = 0 /* Stat */; o[k++] = 1 /* StatusInfo len */; o[k++] = 0 /* StatusInfo[0] */;
        lg("   srcInit srcID %u -> OK\n", srcid);
        send_resp(c, RS_OK, 0x80000000u, d->seq, o, 4 * (k - 1) + 1);
        return;
    }
    if (d->id == 1) {
        o[k++] = srcid; o[k++] = 0; o[k++] = 0; o[k++] = 0 /* Stat */; o[k++] = 1; o[k++] = 0;
        lg("   srcDestroy srcID %u -> OK\n", srcid);
        send_resp(c, RS_OK, 0x80000001u, d->seq, o, 4 * (k - 1) + 1);
        return;
    }
    generic_request(ifc, c, d, p, n);
}

static iface_t ifaces[] = {
    { "PowerStateController.DSYSLifecycleControl", 2, 1 },
    { "PowerStateControllerJacinto.DSYSNBTLifecycleInfo", 3, 1 },
    { "SysetService.DSYSSystemSettingsProxy", 0, 1, {0, 0}, syset_proxy_req },
    { "SysetService.DSYSSystemSettingsSync", 2, 0 },
    { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL },
    { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }, { NULL }
};
/* EMU_DSI_STUBS="Role.Iface:maj.min,..." : register more interfaces that only log what clients send (to learn the
 * protocols of services that live on the Jacinto, e.g. AudioRouter.DMMRouting:2.1) */
static void stubs_init(void) {
    static char list[1024]; char *t, *sv; int n = 0; const char *e = getenv("EMU_DSI_STUBS");
    while (ifaces[n].name) n++;
    if (!e) return;
    strncpy(list, e, sizeof list - 1);
    for (t = strtok_r(list, ",", &sv); t && n < (int)(sizeof ifaces / sizeof ifaces[0]) - 1; t = strtok_r(NULL, ",", &sv)) {
        char *c = strchr(t, ':'); int ma = 1, mi = 0;
        if (c) { *c++ = 0; sscanf(c, "%d.%d", &ma, &mi); }
        ifaces[n].name = t; ifaces[n].major = ma; ifaces[n].minor = mi;
        if (!strcmp(t, "AudioRouter.DMMRouting")) ifaces[n].on_request = audiorouter_req;
        n++;
    }
}
/* PowerStateControllerJacinto.DSYSNBTLifecycleInfo 3.1 attributes (stage1 deserializer 0x80abf34):
 *   0 HUMode (enum: 0 WakeUp 1 Master 2 Application 3 Entertainment ... 6 ReadyForShutdown ... 14 PowerDown ...)
 *   1 int, 2 enum, 3 enum, 4 int (SystemUp?), 5 enum, 6 int, 7 enum, 8 u8
 * stage1's OnOffConsoleController subscribes 0 and 4; other components 1, 7, 8.
 * EMU_DSI_LCI="v0,v1,...,v8" overrides the values. */
/* EMU_DSI_ATTRS="Role.Iface/0xc0000001=00000000+..." (";" also accepted) : attribute values (hex bytes) for stub interfaces */
static void attrs_init(void) {
    static char list[2048]; char *t, *sv; const char *e = getenv("EMU_DSI_ATTRS");
    if (!e) return;
    strncpy(list, e, sizeof list - 1);
    for (t = strtok_r(list, ";+", &sv); t; t = strtok_r(NULL, ";+", &sv)) {
        char *sl = strchr(t, '/'), *eq; int i; unsigned char v[256]; int n = 0;
        if (!sl || !(eq = strchr(sl, '='))) continue;
        *sl++ = 0; *eq++ = 0;
        for (i = 0; ifaces[i].name; i++) if (!strcmp(ifaces[i].name, t)) break;
        if (!ifaces[i].name) { lg("EMU_DSI_ATTRS: no interface %s\n", t); continue; }
        while (eq[0] && eq[1] && n < 256) { unsigned x; sscanf(eq, "%2x", &x); v[n++] = x; eq += 2; }
        attr_set(&ifaces[i], strtoul(sl, NULL, 0), v, n);
        lg("attr %s 0x%08lx = %d bytes\n", t, strtoul(sl, NULL, 0), n);
    }
}
static void ifaces_init(void) {
    stubs_init();
    attrs_init();
    int32_t v[9] = { 2, 0, 0, 0, 1, 0, 0, 0, 1 }; int i;
    const char *e = getenv("EMU_DSI_LCI");
    if (e) for (i = 0; i < 9 && *e; i++) { v[i] = strtol(e, (char **)&e, 0); if (*e == ',') e++; }
    for (i = 0; i < 8; i++) attr_set_i32(&ifaces[1], 0xc0000000u + i, v[i]);
    { unsigned char b = (unsigned char)v[8]; attr_set(&ifaces[1], 0xc0000008u, &b, 1); }
}

/* RequesterIntel.DSYSOnOff 1.1 (stage1's OnOffRequester): Jacinto's PowerStateController drives the HU on/off
 * state through it.  DSYSOnOff: attrs 0xC0000000 int, 0xC0000001 CHBString state, 0xC0000002 int;
 * request 0 = requestState(CHBString) -> 0x80000000 int.   EMU_DSI_ONOFF = comma list of states to request. */
static remote_t rq_onoff = { "RequesterIntel.DSYSOnOff", 1, 1 };
static void *onoff_run(void *arg) {
    remote_t *r = arg; char list[256], *t, *sv; const char *e = getenv("EMU_DSI_ONOFF");
    int dly = getenv("EMU_DSI_ONOFF_DELAY") ? atoi(getenv("EMU_DSI_ONOFF_DELAY")) : 2000;
    send_req(r, RQ_NOTIFY, 0xc0000000u, NULL, 0); send_req(r, RQ_NOTIFY, 0xc0000001u, NULL, 0); send_req(r, RQ_NOTIFY, 0xc0000002u, NULL, 0);
    if (!e || !*e) return NULL;
    strncpy(list, e, sizeof list - 1); list[sizeof list - 1] = 0;
    for (t = strtok_r(list, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) {
        unsigned char b[300]; int n = put_str(b, t), k0 = r->nresp, w;
        usleep(dly * 1000);
        send_req(r, RQ_REQUEST, 0, b, n);
        for (w = 0; w < 300 && r->nresp == k0; w++) usleep(100000);
    }
    return NULL;
}
/* EMU_DSI_KICK = "Iface.DSYSOnOff:State@delay_ms;..." : request OnOff states from HU components directly, standing
 * in for lifecycle steps we don't emulate yet (e.g. HDDMgr.DSYSOnOff:FullyOperable lets srv-hddmgr mount the
 * multimedia partitions).  The delay counts from when the interface is connected. */
typedef struct { remote_t r; char state[64]; int delay; } kick_t;
static kick_t kicks[4]; static int nkicks;
static void *kick_run(void *arg) {
    kick_t *k = arg; unsigned char b[300]; int n = put_str(b, k->state);
    usleep(k->delay * 1000);
    send_req(&k->r, RQ_NOTIFY, 0xc0000001u, NULL, 0);
    send_req(&k->r, RQ_REQUEST, 0, b, n);
    return NULL;
}
static void kicks_init(void) {
    const char *e = getenv("EMU_DSI_KICK"); static char list[512]; char *t, *sv;
    if (!e) return;
    strncpy(list, e, sizeof list - 1);
    for (t = strtok_r(list, ";", &sv); t && nkicks < 4; t = strtok_r(NULL, ";", &sv)) {
        char *c = strchr(t, ':'), *a; kick_t *k = &kicks[nkicks];
        if (!c) continue;
        *c++ = 0; a = strchr(c, '@'); if (a) { *a++ = 0; k->delay = atoi(a); } else k->delay = 1000;
        k->r.name = t; k->r.major = 1; k->r.minor = 1; k->r.run = (void *(*)(void *))kick_run;
        strncpy(k->state, c, sizeof k->state - 1);
        nkicks++; remote_start(&k->r);
    }
}

/* ---- command channel: /dev/shmem/emu-dsi-cmd (append-only; emu-jacinto, scripts)
 *   REQ    <iface> <major> <minor> <id hex> [hexdata]   request to a HU DSI server (attached on first use)
 *   NOTIFY <iface> <major> <minor> <id hex>             register for a response/attribute notification
 * e.g. "REQ AuxInUsbAudio2.DMMAudioSource 2 0 0 010000000000000000000000"  (emu-jacinto source activation) */
static remote_t *dyn_remote(const char *name, int major, int minor) {
    int i, k; remote_t *r;
    for (i = 0; i < nremotes; i++) if (!strcmp(remotes[i]->name, name)) return remotes[i];
    if (nremotes >= MAXREM) return NULL;
    r = calloc(1, sizeof *r); r->name = strdup(name); r->major = major; r->minor = minor;
    remote_start(r);
    for (k = 0; k < 100 && !r->connected; k++) usleep(50000);
    if (!r->connected) lg("cmd: %s not connected yet\n", name);
    return r;
}
static void *cmd_thread(void *arg) {
    long consumed = 0; (void)arg;
    for (;;) {
        FILE *f; char line[2200];
        usleep(20000);
        if (!(f = fopen("/dev/shmem/emu-dsi-cmd", "r"))) continue;
        if (fseek(f, consumed, SEEK_SET)) { fclose(f); continue; }
        while (fgets(line, sizeof line, f)) {
            size_t L = strlen(line); char nm[200], hex[2050] = ""; int ma, mi, n; unsigned id; unsigned char d[1024]; int dl = 0; remote_t *r;
            if (!L || line[L - 1] != '\n') break;
            consumed += (long)L;
            if (sscanf(line, "REQ %199s %d %d %x %2049s", nm, &ma, &mi, &id, hex) >= 4) {
                for (n = 0; hex[2 * n] && hex[2 * n + 1] && n < 1024; n++) { char h2[3] = {hex[2 * n], hex[2 * n + 1], 0}; d[n] = (unsigned char)strtoul(h2, NULL, 16); }
                dl = n;
                lg("cmd: REQ %s %d.%d id 0x%x (%d bytes)\n", nm, ma, mi, id, dl);
                if ((r = dyn_remote(nm, ma, mi)) && r->connected) send_req(r, RQ_REQUEST, id, d, dl);
            } else if (sscanf(line, "NOTIFY %199s %d %d %x", nm, &ma, &mi, &id) == 4) {
                lg("cmd: NOTIFY %s %d.%d id 0x%x\n", nm, ma, mi, id);
                if ((r = dyn_remote(nm, ma, mi)) && r->connected) send_req(r, RQ_NOTIFY, id, NULL, 0);
            }
        }
        fclose(f);
    }
    return NULL;
}

static void remotes_init(void) {
    { pthread_t ct; pthread_create(&ct, NULL, cmd_thread, NULL); }
    kicks_init();
    rq_onoff.run = onoff_run;
    if (!getenv("EMU_DSI_NO_ONOFF")) remote_start(&rq_onoff);
}
