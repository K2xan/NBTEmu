/* emu-usbnet: network for the emulated head unit.  Bridges QEMU's usb-net (USB CDC Ethernet, on the pci-ohci bus)
 * to a tap interface of the firmware's io-pkt, using the firmware's libusbdi.
 *
 * Why not the firmware's devnp-ecm.so: QEMU's usb-net lists its RNDIS configuration first and devnp-ecm only looks
 * at configuration index 0, so it never finds the CDC-ECM interface.
 *
 *   emu-usbnet [-p /dev/io-usb/io-usb] [-t /dev/tap] [-v]
 * Opens the cloning /dev/tap (creates tapN; the name goes to /dev/shmem/emu-usbnet.if).  Then:\n *   ifconfig tapN 10.0.2.15/24 up (QEMU user network; host = 10.0.2.2).
 *
 * QEMU usb-net CDC mode (hw/usb/dev-network.c): configuration 1, data interface 1 alternate 1 = bulk IN + bulk OUT.
 * OUT: QEMU sends the frame once a packet shorter than 64 bytes arrives -> a frame whose length is a multiple of 64
 * is followed by a zero-length transfer.  IN: one frame per transfer (a frame whose length is a multiple of 64 is followed by
 * an empty transfer, which is skipped).
 *
 * Two processes: the parent keeps the tap interface (address, routes and firewall rules hang on it), the child does the USB side.
 * When the child ends, fails for a second (usbd_io "No such file or directory": the device was enumerated again) or does not get
 * ready, the parent starts a new one. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/if_tap.h>
#include <time.h>
#include <sys/usbdi.h>

#define VID 0x0525
#define DID 0xa4a2
#define FRAME_MAX 2048
#define UP "/dev/shmem/emu-usbnet.up"      /* made by the child when its USB side works */

static struct usbd_device *dev;
static struct usbd_pipe *pin, *pout;
static int tapfd, verbose;
static volatile unsigned long nrx, ntx;
static volatile int kick_in;            /* the watchdog wants the pending IN transfer restarted */
static pthread_mutex_t out_m = PTHREAD_MUTEX_INITIALIZER;
static unsigned char mac[6];            /* of tap0, learned from its first frame */

static void ser(const char *w)
{
    FILE *f = fopen("/dev/ser1", "w");
    if (f) { fprintf(f, "emu-usbnet: %s stuck (rx %lu tx %lu), restarted\n", w, nrx, ntx); fclose(f); }
}

/* One transfer at a time and direction.  devu-ohci can lose a completion: it clears HccaDoneHead in memory while QEMU's
 * controller, on another CPU, writes the old value back (it does so every frame), and the next finished transfer is then
 * never reported.  So nothing here waits for ever: a transfer that is stuck is aborted; if even that brings no callback,
 * it is left behind (never freed, the driver may still know it) and a new one is used. */
struct xfer { pthread_mutex_t m; pthread_cond_t c; int done; struct usbd_urb *urb; unsigned char *buf; };
static struct xfer *xfer_new(void)
{
    struct xfer *x = calloc(1, sizeof *x);
    pthread_mutex_init(&x->m, NULL); pthread_cond_init(&x->c, NULL);
    x->urb = usbd_alloc_urb(NULL); x->buf = usbd_alloc(FRAME_MAX);
    return x;
}

static void xfer_done(struct usbd_urb *urb, struct usbd_pipe *p, void *h)
{
    struct xfer *x = h;
    (void)urb; (void)p;
    pthread_mutex_lock(&x->m); x->done = 1; pthread_cond_signal(&x->c); pthread_mutex_unlock(&x->m);
}

/* wait up to ms for the callback */
static int xfer_wait(struct xfer *x, int ms)
{
    struct timespec t;
    int d;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (ms % 1000) * 1000000L; t.tv_sec += ms / 1000 + t.tv_nsec / 1000000000L; t.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&x->m);
    while (!x->done) if (pthread_cond_timedwait(&x->c, &x->m, &t)) break;
    d = x->done;
    pthread_mutex_unlock(&x->m);
    return d;
}

static int bulk(struct usbd_pipe *p, struct xfer **xp, unsigned len, unsigned dir, unsigned *got)
{
    struct xfer *x = *xp;
    int in = dir == URB_DIR_IN, r, ms = 0;
    _Uint32t st = 0, n = 0;
    usbd_setup_bulk(x->urb, dir | (in ? URB_SHORT_XFER_OK : 0), x->buf, len);   /* not devnp-ecm's 0x20000: it means "buf is a physical address" */
    x->done = 0;
    if ((r = usbd_io(x->urb, p, xfer_done, x, USBD_TIME_INFINITY))) { if (verbose) printf("emu-usbnet: usbd_io: %s\n", strerror(r)); return r; }
    while (!xfer_wait(x, 250)) {
        ms += 250;
        if (in ? !kick_in : ms < 1000) continue;
        kick_in = 0;
        usbd_abort_pipe(p);
        ser(in ? "receiving" : "sending");
        if (!xfer_wait(x, 500)) { *xp = xfer_new(); return ETIMEDOUT; }
        break;
    }
    usbd_urb_status(x->urb, &st, &n);
    if ((st & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) {
        if (verbose) printf("emu-usbnet: %s urb status %x\n", in ? "in" : "out", (unsigned)st);
        usbd_reset_pipe(p);
        return EIO;
    }
    if (got) *got = n;
    return 0;
}

/* USB IN -> tap */
static void *rx_thread(void *a)
{
    struct xfer *x = xfer_new();
    unsigned n;
    int bad = 0;
    (void)a;
    for (;;) {
        if (bulk(pin, &x, FRAME_MAX, URB_DIR_IN, &n)) { if (++bad >= 100) { printf("emu-usbnet: receiving fails\n"); _exit(3); } usleep(10000); continue; }
        bad = 0;
        if (n == 0) continue;
        if (write(tapfd, x->buf, n) < 0 && verbose) printf("emu-usbnet: tap write: %s\n", strerror(errno));
        if (verbose && nrx < 5) printf("emu-usbnet: rx frame %u bytes\n", n);
        nrx++;
    }
    return 0;
}

/* one frame to USB OUT, again if it got stuck */
static void send_frame(const unsigned char *f, int n)
{
    static struct xfer *x;
    int t;
    pthread_mutex_lock(&out_m);
    for (t = 0; t < 3; t++) {
        if (!x) x = xfer_new();
        memcpy(x->buf, f, n);
        if (bulk(pout, &x, n, URB_DIR_OUT, NULL)) continue;
        /* end of frame for QEMU; never after a short packet: an empty frame blocks QEMU's queue for good */
        if (n % 64 == 0) bulk(pout, &x, 0, URB_DIR_OUT, NULL);
        break;
    }
    ntx++;
    pthread_mutex_unlock(&out_m);
}

/* Quiet for 2 s: ask QEMU's gateway for its address (ARP).  It always answers, so no answer means a stuck receiver. */
static void *watch_thread(void *a)
{
    static unsigned char q[60] = { 255,255,255,255,255,255, 0,0,0,0,0,0, 8,6, 0,1, 8,0, 6,4, 0,1, 0,0,0,0,0,0, 10,0,2,15, 0,0,0,0,0,0, 10,0,2,2 };
    (void)a;
    for (;;) {
        unsigned long r = nrx;
        sleep(2);
        if (r != nrx || !ntx) continue;
        memcpy(q + 6, mac, 6); memcpy(q + 22, mac, 6);
        send_frame(q, sizeof q);
        sleep(1);
        if (r == nrx) kick_in = 1;
    }
    return 0;
}

static struct usbd_desc_node *find_iface(int cfgval, int ifno, int alt, usbd_descriptors_t **ifd)
{
    struct usbd_desc_node *dn, *cn, *in;
    usbd_descriptors_t *d;
    int ci, ii;
    if (!usbd_parse_descriptors(dev, NULL, 1, 0, &dn)) return NULL;
    for (ci = 0; (d = usbd_parse_descriptors(dev, dn, 2, ci, &cn)); ci++) {
        if (d->configuration.bConfigurationValue != cfgval) continue;
        for (ii = 0; (d = usbd_parse_descriptors(dev, cn, 4, ii, &in)); ii++)
            if (d->interface.bInterfaceNumber == ifno && d->interface.bAlternateSetting == alt) { *ifd = d; return in; }
    }
    return NULL;
}

/* the parent: returns in each new child */
static void keep_running(void)
{
    int n, t, st;
    for (n = 0; ; n++) {
        pid_t c;
        unlink(UP);
        if ((c = fork()) == 0) return;
        if (c == -1) { printf("emu-usbnet: fork: %s\n", strerror(errno)); sleep(1); continue; }
        for (t = 0; waitpid(c, &st, WNOHANG) != c; t++) {
            sleep(1);
            if (t == 15 && access(UP, F_OK)) kill(c, SIGKILL);
        }
        FILE *f = fopen("/dev/ser1", "w");
        if (f) { fprintf(f, "emu-usbnet: usb-net lost (status %x), connecting again (%d)\n", st, n + 1); fclose(f); }
        sleep(1);
    }
}

static void on_insert(struct usbd_connection *c, usbd_device_instance_t *i) { (void)c; (void)i; }
static void on_remove(struct usbd_connection *c, usbd_device_instance_t *i)
{
    (void)c; (void)i;
    printf("emu-usbnet: usb-net removed\n");
    exit(2);
}

int main(int argc, char **argv)
{
    const char *path = "/dev/io-usb/io-usb", *tap = "/dev/tap";
    int c, r, bus, devno, found = 0;
    while ((c = getopt(argc, argv, "p:t:v")) != -1) {
        if (c == 'p') path = optarg; else if (c == 't') tap = optarg; else if (c == 'v') verbose = 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);

    /* /dev/tap is the cloning device: each open creates a tapN interface (ifconfig tap0 create does not work here) */
    tapfd = open(tap, O_RDWR);
    if (tapfd < 0) { printf("emu-usbnet: open %s: %s\n", tap, strerror(errno)); return 1; }
    keep_running();

    usbd_connect_parm_t cp;
    struct usbd_connection *conn;
    memset(&cp, 0, sizeof cp);
    /* callbacks are required: without them the connection has no event channel and libusbdi's usbd_io refuses every
     * non-control transfer with EBADF */
    static usbd_funcs_t funcs = { _USBDI_NFUNCS, on_insert, on_remove, NULL };
    static usbd_device_ident_t ident = { VID, DID, USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD };
    cp.path = path; cp.vusb = USB_VERSION; cp.vusbd = USBD_VERSION; cp.argc = argc; cp.argv = argv; cp.connect_wait = 30;
    cp.funcs = &funcs; cp.ident = &ident; cp.evtbufsz = 4096;
    if (verbose) printf("emu-usbnet: connecting to %s\n", path);
    if ((r = usbd_connect(&cp, &conn))) { printf("emu-usbnet: usbd_connect(%s): %s\n", path, strerror(r)); return 1; }

    int tries;
    for (tries = 0; tries < 60 && !found; tries++) {                        /* usb-net may still be enumerating */
    if (tries) sleep(1);
    if (verbose && tries < 4) printf("emu-usbnet: looking for usb-net (%d)\n", tries);
    for (bus = 0; bus < 4 && !found; bus++)
        for (devno = 1; devno < 16 && !found; devno++) {
            usbd_device_instance_t inst;
            struct usbd_desc_node *node;
            memset(&inst, 0, sizeof inst);
            inst.path = bus; inst.devno = devno;
            inst.ident.vendor = inst.ident.device = inst.ident.dclass = inst.ident.subclass = inst.ident.protocol = USBD_CONNECT_WILDCARD;
            inst.config = inst.iface = inst.alternate = USBD_CONNECT_WILDCARD;
            if (usbd_attach(conn, &inst, 0, &dev)) continue;
            usbd_device_descriptor_t *dd = usbd_device_descriptor(dev, &node);
            if (dd && dd->idVendor == VID && dd->idProduct == DID) found = 1; else usbd_detach(dev);
        }
    }
    if (!found) { printf("emu-usbnet: usb-net %04x:%04x not found\n", VID, DID); return 1; }

    if ((r = usbd_select_config(dev, 1))) { printf("emu-usbnet: select config 1: %s\n", strerror(r)); return 1; }
    /* pipes only work on an attachment to the interface itself: attach again to configuration 1, interface 1 */
    {
        usbd_device_instance_t inst;
        struct usbd_device *d2;
        memset(&inst, 0, sizeof inst);
        inst.path = bus - 1; inst.devno = devno - 1;
        inst.ident.vendor = VID; inst.ident.device = DID;
        inst.ident.dclass = inst.ident.subclass = inst.ident.protocol = USBD_CONNECT_WILDCARD;
        inst.config = 1; inst.iface = 1; inst.alternate = USBD_CONNECT_WILDCARD;
        r = usbd_attach(conn, &inst, 0, &d2);
        if (verbose) printf("emu-usbnet: attach config 1 iface 1: %s\n", r ? strerror(r) : "ok");
        if (!r) {                       /* keep the first attachment: detaching it unconfigures the device */
            dev = d2;
            r = usbd_select_config(dev, 1);
            if (verbose) printf("emu-usbnet: select config 1 (iface attach): %s\n", r ? strerror(r) : "ok");
        }
    }
    /* SET_INTERFACE 1/1 is refused by io-usb here (EPERM, the device is attached as a whole); QEMU's usb-net moves
     * data on its bulk endpoints without it, so it is only a warning */
    if ((r = usbd_select_interface(dev, 1, 1)) && verbose) printf("emu-usbnet: select interface 1/1: %s (ignored)\n", strerror(r));

    usbd_descriptors_t *ifd, *ed;
    struct usbd_desc_node *in = find_iface(1, 1, 1, &ifd), *en;
    if (!in) { printf("emu-usbnet: CDC data interface not found\n"); return 1; }
    for (c = 0; (ed = usbd_parse_descriptors(dev, in, 5, c, &en)); c++) {
        if ((ed->endpoint.bmAttributes & 3) != 2) continue;                 /* bulk only */
        struct usbd_pipe **pp = (ed->endpoint.bEndpointAddress & 0x80) ? &pin : &pout;
        if ((r = usbd_open_pipe(dev, ed, pp))) { printf("emu-usbnet: open pipe %02x: %s\n", ed->endpoint.bEndpointAddress, strerror(r)); return 1; }
    }
    if (!pin || !pout) { printf("emu-usbnet: bulk endpoints missing\n"); return 1; }
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    if (ioctl(tapfd, TAPGIFNAME, &ifr) == 0) {
        FILE *f = fopen("/dev/shmem/emu-usbnet.if", "w");
        if (f) { fprintf(f, "%s\n", ifr.ifr_name); fclose(f); }
    } else strcpy(ifr.ifr_name, "?");

    close(open(UP, O_WRONLY | O_CREAT, 0644));
    printf("emu-usbnet: usb-net bus %d dev %d <-> %s\n", bus - 1, devno - 1, ifr.ifr_name);

    pthread_t t;
    pthread_create(&t, NULL, rx_thread, NULL);
    pthread_create(&t, NULL, watch_thread, NULL);

    /* tap -> USB OUT */
    static unsigned char buf[FRAME_MAX];
    for (;;) {
        int n = read(tapfd, buf, FRAME_MAX);
        if (n <= 0) { if (n < 0 && errno != EINTR) { printf("emu-usbnet: tap read: %s\n", strerror(errno)); sleep(1); } continue; }
        if (n >= 14) memcpy(mac, buf + 6, 6);
        if (verbose && ntx < 5) printf("emu-usbnet: tx frame %d bytes\n", n);
        send_frame(buf, n);
    }
    return 0;
}
