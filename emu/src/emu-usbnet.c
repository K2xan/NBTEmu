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
 * an empty transfer, which is skipped). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/if_tap.h>
#include <sys/usbdi.h>

#define VID 0x0525
#define DID 0xa4a2
#define FRAME_MAX 2048

static struct usbd_device *dev;
static struct usbd_pipe *pin, *pout;
static int tapfd, verbose;
static unsigned long nrx, ntx;
static volatile int st_in, st_out;      /* where each direction is: 0 idle/tap, 1 usbd_io called, 2 waiting for completion */
static void *watch_thread(void *a)
{
    unsigned long r = 0, x = 0; int same = 0;
    (void)a;
    for (;;) {
        sleep(1);
        if (st_out && x == ntx) same++; else same = 0;
        if (same == 3) { FILE *f = fopen("/dev/ser1", "w"); if (f) { fprintf(f, "NETSTALL rx %lu tx %lu in %d out %d\n", nrx, ntx, st_in, st_out); fclose(f); } }
        r = nrx; x = ntx; (void)r;
    }
    return 0;
}

/* one blocking transfer: usbd_io with a completion callback that wakes the caller */
struct xfer { pthread_mutex_t m; pthread_cond_t c; int done; };
static void xfer_done(struct usbd_urb *urb, struct usbd_pipe *p, void *h)
{
    struct xfer *x = h;
    (void)urb; (void)p;
    pthread_mutex_lock(&x->m); x->done = 1; pthread_cond_signal(&x->c); pthread_mutex_unlock(&x->m);
}

static int bulk(struct usbd_pipe *p, struct usbd_urb *urb, void *buf, unsigned len, unsigned dir, unsigned *got)
{
    static struct xfer xs[2] = { { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 },
                                 { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 } };
    struct xfer *x = &xs[dir == URB_DIR_IN];
    _Uint32t st = 0, n = 0;
    usbd_setup_bulk(urb, dir | (dir == URB_DIR_IN ? URB_SHORT_XFER_OK : 0), buf, len);   /* not devnp-ecm's 0x20000: it means "buf is a physical address" */
    x->done = 0;
    volatile int *stp = dir == URB_DIR_IN ? &st_in : &st_out;
    *stp = 1;
    int r = usbd_io(urb, p, xfer_done, x, USBD_TIME_INFINITY);
    *stp = 2;
    if (r) { if (verbose) printf("emu-usbnet: usbd_io: %s\n", strerror(r)); return r; }
    pthread_mutex_lock(&x->m);
    while (!x->done) pthread_cond_wait(&x->c, &x->m);
    pthread_mutex_unlock(&x->m);
    *stp = 0;
    usbd_urb_status(urb, &st, &n);
    if ((st & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) {
        if (verbose) printf("emu-usbnet: %s urb status %x\n", dir == URB_DIR_IN ? "in" : "out", (unsigned)st);
        usbd_reset_pipe(p);
        return EIO;
    }
    if (got) *got = n;
    return 0;
}

/* USB IN -> tap */
static void *rx_thread(void *a)
{
    struct usbd_urb *urb = usbd_alloc_urb(NULL);
    unsigned char *buf = usbd_alloc(FRAME_MAX);
    unsigned n;
    (void)a;
    for (;;) {
        if (bulk(pin, urb, buf, FRAME_MAX, URB_DIR_IN, &n)) { usleep(10000); continue; }
        if (n == 0) continue;
        if (write(tapfd, buf, n) < 0 && verbose) printf("emu-usbnet: tap write: %s\n", strerror(errno));
        if (verbose && nrx < 5) printf("emu-usbnet: rx frame %u bytes\n", n);
        nrx++;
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
    /* /dev/tap is the cloning device: each open creates a tapN interface (ifconfig tap0 create does not work here) */
    tapfd = open(tap, O_RDWR);
    if (tapfd < 0) { printf("emu-usbnet: open %s: %s\n", tap, strerror(errno)); return 1; }
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    if (ioctl(tapfd, TAPGIFNAME, &ifr) == 0) {
        FILE *f = fopen("/dev/shmem/emu-usbnet.if", "w");
        if (f) { fprintf(f, "%s\n", ifr.ifr_name); fclose(f); }
    } else strcpy(ifr.ifr_name, "?");

    printf("emu-usbnet: usb-net bus %d dev %d <-> %s\n", bus - 1, devno - 1, ifr.ifr_name);

    pthread_t t;
    pthread_create(&t, NULL, rx_thread, NULL);
    if (verbose) pthread_create(&t, NULL, watch_thread, NULL);

    /* tap -> USB OUT */
    struct usbd_urb *urb = usbd_alloc_urb(NULL);
    unsigned char *buf = usbd_alloc(FRAME_MAX);
    for (;;) {
        int n = read(tapfd, buf, FRAME_MAX);
        if (n <= 0) { if (n < 0 && errno != EINTR) { printf("emu-usbnet: tap read: %s\n", strerror(errno)); sleep(1); } continue; }
        if (bulk(pout, urb, buf, n, URB_DIR_OUT, NULL)) continue;
        /* end of frame for QEMU; never after a short packet: an empty frame blocks QEMU's queue for good */
        if (n % 64 == 0) bulk(pout, urb, buf, 0, URB_DIR_OUT, NULL);
        if (verbose && ntx < 5) printf("emu-usbnet: tx frame %d bytes\n", n);
        ntx++;
    }
    return 0;
}
