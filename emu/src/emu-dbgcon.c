/*
 * emu-dbgcon - copy stdin (or the arguments) to QEMU's debug console, I/O port 0x402.
 * No interrupts, no UART: output reaches the host even if the serial driver is stuck.
 * QEMU side: -debugcon file:log.txt -global isa-debugcon.iobase=0x402
 *   echo hello | emu-dbgcon      emu-dbgcon "some text"
 */
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <hw/inout.h>
static void put(const char *s, size_t n) { while (n--) out8(0x402, (unsigned char)*s++); }
int main(int argc, char **argv) {
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) { perror("ThreadCtl"); return 1; }
    if (argc > 1) {
        for (int i = 1; i < argc; i++) { put(argv[i], strlen(argv[i])); put(i + 1 < argc ? " " : "\n", 1); }
        return 0;
    }
    char buf[512]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) put(buf, n);
    return 0;
}
