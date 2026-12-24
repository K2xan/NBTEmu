/* emu-ioapic [irq ...]: set I/O APIC pins to level triggering (default 11).
 * The startup code of the image programs all 16 ISA pins as edge triggered.  In QEMU the PCI devices (AHCI, EHCI, OHCI)
 * share IRQ 11, a level line: when a second device raises it while it is still high there is no new edge, its interrupt
 * is lost and the driver waits for ever (network and USB freezes).  Run it before the drivers. */
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/neutrino.h>

int main(int argc, char **argv)
{
    static struct intrspin lock;
    volatile unsigned *a;
    int i, n = argc > 1 ? argc - 1 : 1;
    if (ThreadCtl(1 /* _NTO_TCTL_IO of QNX 6.5; the headers here have a newer value */, 0) == -1) { perror("emu-ioapic: ThreadCtl"); return 1; }
    a = mmap_device_memory(0, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, 0xFEC00000);
    if (a == MAP_FAILED) { perror("emu-ioapic: mmap"); return 1; }
    for (i = 0; i < n; i++) {
        int irq = argc > 1 ? atoi(argv[i + 1]) : 11;
        unsigned before, after, sel;
        if (irq < 0 || irq > 23) continue;
        InterruptLock(&lock);
        sel = a[0];
        a[0] = 0x10 + 2 * irq; before = a[4];
        a[4] = before | 0x8000;                         /* bit 15: level */
        a[0] = 0x10 + 2 * irq; after = a[4];
        a[0] = sel;
        InterruptUnlock(&lock);
        printf("emu-ioapic: irq %d %08x -> %08x\n", irq, before, after);
    }
    return 0;
}
