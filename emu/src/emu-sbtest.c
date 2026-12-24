/* emu-sbtest: does the servicebroker's "server available" notification reach a client?
 * Sets a notification for EmuTest.Notify 1.0 (like MoCCA: chid, 0, value), registers that interface 2 s later
 * from a second SB connection, and reports any pulse received on the channel.                                  */
#include <sys/platform.h>
#undef __USE_FORTIFY_LEVEL
#define __USE_FORTIFY_LEVEL 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <dlfcn.h>
#include <time.h>
#include <sys/neutrino.h>
#include <sys/netmgr.h>
#include <stdint.h>
typedef int (*sbopen_t)(const char *);
typedef int (*sbreg_t)(int, const char *, int, int, int, unsigned *);
typedef int (*sbnot_t)(int, const char *, int, int, int, int, int, int *);
int main(int argc, char **argv) {
    void *h = dlopen("libsys_dsi_servicebroker.so.2", RTLD_NOW); sbopen_t op; sbreg_t rg; sbnot_t nt;
    int chid, coid, a, b, id = -1, r, mode = argc > 1 ? atoi(argv[1]) : 0; unsigned party[2]; struct _pulse p; uint64_t to;
    if (!h) { printf("sbtest: dlopen %s\n", dlerror()); return 1; }
    op = (sbopen_t)dlsym(h, "SBOpen"); rg = (sbreg_t)dlsym(h, "SBRegisterInterface"); nt = (sbnot_t)dlsym(h, "SBSetServerAvailableNotification");
    chid = ChannelCreate(0); coid = ConnectAttach(ND_LOCAL_NODE, 0, chid, _NTO_SIDE_CHANNEL, 0);
    a = op("/srv/servicebroker"); b = op("/srv/servicebroker");
    printf("sbtest: chid %d coid 0x%x fds %d %d mode %d\n", chid, coid, a, b, mode);
    r = nt(a, "EmuTest.Notify", 1, 0, mode ? coid : chid, 0, 0x77, &id);
    printf("sbtest: SBSetServerAvailableNotification -> %d id %d errno %s\n", r, id, strerror(errno));
    sleep(2);
    r = rg(b, "EmuTest.Notify", 1, 0, chid, party);
    printf("sbtest: SBRegisterInterface -> %d party %u.%u\n", r, party[0], party[1]);
    to = 3000000000ULL; TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &to, NULL);
    r = MsgReceive(chid, &p, sizeof p, NULL);
    if (r == 0) printf("sbtest: PULSE code %d value 0x%x\n", p.code, p.value.sival_int);
    else if (r > 0) printf("sbtest: MESSAGE rcvid %d type 0x%x\n", r, p.type);
    else printf("sbtest: no pulse (%s)\n", strerror(errno));
    return 0;
}
