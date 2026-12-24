/*
 * emu-stubdev - stand-in resource manager for NBT hardware services in the emulator.
 *
 * Attaches each PATH given on the command line. Opening PATH or any PATH/<name> succeeds;
 * every node holds a text value: read returns it, write replaces it. Values can be seeded
 * from a file of "name=value" lines (-f), where name is relative to the attached path
 * ("sysregs/ETH_ON=1") or a bare name that applies under every path ("ETH_ON=1").
 *
 *   emu-stubdev [-v] [-d] [-f values.txt] [-s /dev/shmem/name ...] PATH [PATH ...] &
 *   -d detaches like a QNX daemon (what the starter expects for DETACHED_DAEMON)
 *   -s creates an (empty) shared-memory object, e.g. /dev/shmem/ExtNetworkConfigured
 *   -r MS: a read at end-of-data waits MS ms first (clients that poll a real device would otherwise spin)
 *
 * Every open/read/write is logged to stderr with -v, so we can see what the firmware expects.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/procmgr.h>

#define MAXPATHS 32
#define MAXVAL 256

typedef struct node {
    iofunc_attr_t attr;           /* must be first */
    struct node *next;
    int mount;                    /* index of attached path */
    char name[128];               /* relative name, "" = the attached path itself */
    char value[MAXVAL];
} node_t;

static node_t *nodes;
static const char *mounts[MAXPATHS];
static int nmounts, verbose, eof_delay_ms;   /* -r: a read at EOF waits this long, like a device with no new data */
static struct { char key[192]; char val[MAXVAL]; } seeds[512];
static int nseeds;
static resmgr_connect_funcs_t cfuncs;
static resmgr_io_funcs_t iofuncs;

static const char *seed_for(int m, const char *name) {
    char full[256]; const char *base = strrchr(mounts[m], '/'); base = base ? base + 1 : mounts[m];
    snprintf(full, sizeof full, "%s%s%s", base, *name ? "/" : "", name);
    for (int i = 0; i < nseeds; i++) if (!strcmp(seeds[i].key, full)) return seeds[i].val;
    for (int i = 0; i < nseeds; i++) if (*name && !strcmp(seeds[i].key, name)) return seeds[i].val;
    return "0";
}

static node_t *get_node(int m, const char *name) {
    for (node_t *n = nodes; n; n = n->next) if (n->mount == m && !strcmp(n->name, name)) return n;
    node_t *n = calloc(1, sizeof *n);
    iofunc_attr_init(&n->attr, S_IFREG | 0666, NULL, NULL);
    n->mount = m; strncpy(n->name, name, sizeof n->name - 1);
    strncpy(n->value, seed_for(m, name), MAXVAL - 1);
    n->attr.nbytes = strlen(n->value);
    n->next = nodes; nodes = n;
    return n;
}

static int my_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra) {
    int m = (int)(intptr_t)handle;
    const char *rel = msg->connect.path;
    node_t *n = get_node(m, rel);
    if (verbose) fprintf(stderr, "stubdev: open %s%s%s (pid %d, ioflag 0x%x)\n", mounts[m], *rel ? "/" : "", rel,
                         ctp->info.pid, msg->connect.ioflag);
    return iofunc_open_default(ctp, msg, &n->attr, extra);
}

static int my_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    node_t *n = (node_t *)ocb->attr;
    int len = strlen(n->value), off = ocb->offset, nb = 0;
    if (off < len) { nb = len - off; if (nb > msg->i.nbytes) nb = msg->i.nbytes; }
    if (verbose) fprintf(stderr, "stubdev: read %s/%s -> '%s'\n", mounts[n->mount], n->name, n->value);
    if (!nb && eof_delay_ms) usleep(eof_delay_ms * 1000);     /* no busy polling by clients (NavigationPositioning) */
    _IO_SET_READ_NBYTES(ctp, nb);
    SETIOV(ctp->iov, n->value + off, nb);
    ocb->offset += nb;
    return _RESMGR_NPARTS(nb ? 1 : 0);
}

static int my_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    node_t *n = (node_t *)ocb->attr;
    int nb = msg->i.nbytes; char buf[MAXVAL];
    int take = nb < MAXVAL - 1 ? nb : MAXVAL - 1;
    resmgr_msgread(ctp, buf, take, sizeof msg->i);
    buf[take] = 0;
    while (take && (buf[take - 1] == '\n' || buf[take - 1] == '\r')) buf[--take] = 0;
    strcpy(n->value, buf); n->attr.nbytes = strlen(n->value);
    if (verbose) fprintf(stderr, "stubdev: write %s/%s <- '%s'\n", mounts[n->mount], n->name, buf);
    _IO_SET_WRITE_NBYTES(ctp, nb);
    return EOK;
}

static int my_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    int st = iofunc_devctl_default(ctp, msg, ocb);
    if (st != _RESMGR_DEFAULT) return st;
    node_t *n = (node_t *)ocb->attr;
    if (verbose) fprintf(stderr, "stubdev: devctl %s/%s dcmd 0x%x\n", mounts[n->mount], n->name, msg->i.dcmd);
    memset(&msg->o, 0, sizeof msg->o);
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);   /* pretend success, zeroed output */
}

static void load_seeds(const char *file) {
    FILE *f = fopen(file, "r"); char line[512];
    if (!f) { perror(file); return; }
    while (fgets(line, sizeof line, f) && nseeds < 512) {
        char *eq = strchr(line, '='); if (!eq || line[0] == '#') continue;
        *eq = 0; char *v = eq + 1; v[strcspn(v, "\r\n")] = 0;
        strncpy(seeds[nseeds].key, line, sizeof seeds[0].key - 1);
        strncpy(seeds[nseeds].val, v, MAXVAL - 1); nseeds++;
    }
    fclose(f);
}

int main(int argc, char **argv) {
    const char *shms[16]; int nshm = 0, c, detach = 0;
    while ((c = getopt(argc, argv, "vdf:s:r:")) != -1) {
        if (c == 'v') verbose = 1;
        else if (c == 'r') eof_delay_ms = atoi(optarg);
        else if (c == 'd') detach = 1;
        else if (c == 'f') load_seeds(optarg);
        else if (c == 's' && nshm < 16) shms[nshm++] = optarg;
    }
    for (int i = optind; i < argc && nmounts < MAXPATHS; i++) mounts[nmounts++] = argv[i];
    if (!nmounts && !nshm) { fprintf(stderr, "usage: emu-stubdev [-v] [-f values] [-s shmpath] PATH...\n"); return 1; }

    for (int i = 0; i < nshm; i++) {   /* "/dev/shmem/X" -> shm_open("/X") */
        const char *nm = strncmp(shms[i], "/dev/shmem", 10) ? shms[i] : shms[i] + 10;
        int fd = shm_open(nm, O_RDWR | O_CREAT, 0666);
        if (fd < 0) fprintf(stderr, "stubdev: shm_open %s: %s\n", nm, strerror(errno));
        else { ftruncate(fd, 4096); close(fd); }   /* keep it: never unlinked */
    }
    if (!nmounts) {
        if (detach) procmgr_daemon(0, PROCMGR_DAEMON_NOCHDIR | PROCMGR_DAEMON_NOCLOSE | PROCMGR_DAEMON_NODEVNULL);
        for (;;) pause();
    }

    dispatch_t *dpp = dispatch_create();
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &iofuncs);
    cfuncs.open = my_open; iofuncs.read = my_read; iofuncs.write = my_write; iofuncs.devctl = my_devctl;
    resmgr_attr_t ra; memset(&ra, 0, sizeof ra); ra.nparts_max = 1; ra.msg_max_size = 2048;
    for (int i = 0; i < nmounts; i++) {
        /* handle = mount index; the connect func turns it into a node */
        if (resmgr_attach(dpp, &ra, mounts[i], _FTYPE_ANY, _RESMGR_FLAG_DIR, &cfuncs, &iofuncs,
                          (void *)(intptr_t)i) == -1) {
            fprintf(stderr, "stubdev: attach %s: %s\n", mounts[i], strerror(errno)); return 1;
        }
        if (verbose) fprintf(stderr, "stubdev: serving %s\n", mounts[i]);
    }
    if (detach) procmgr_daemon(0, PROCMGR_DAEMON_NOCHDIR | PROCMGR_DAEMON_NOCLOSE | PROCMGR_DAEMON_NODEVNULL);
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) { if ((ctp = dispatch_block(ctp)) == NULL) return 1; dispatch_handler(ctp); }
}
