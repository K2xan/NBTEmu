/* emu-pack - write files to a raw device for the host to read back (tools/emu/xfer_extract.py)
 *   emu-pack /dev/hd1 file...
 * Layout: per file a 512-byte header "EMUPACK1 <size> <path>\n" (zero padded), the data padded to 512,
 * and a final header with size -1. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void hdr(FILE *o, long size, const char *name) {
    char h[512]; memset(h, 0, sizeof h);
    snprintf(h, sizeof h, "EMUPACK1 %ld %s\n", size, name);
    fwrite(h, 1, 512, o);
}
int main(int argc, char **argv) {
    FILE *o; int i; char buf[65536];
    if (argc < 2 || !(o = fopen(argv[1], "r+b"))) { perror(argc > 1 ? argv[1] : "usage: emu-pack DEV files..."); return 1; }
    for (i = 2; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb"); long n, done = 0; size_t r;
        if (!f) { fprintf(stderr, "emu-pack: skip %s\n", argv[i]); continue; }
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        hdr(o, n, argv[i]);
        while ((r = fread(buf, 1, sizeof buf, f)) > 0) { fwrite(buf, 1, r, o); done += r; }
        if (done % 512) { memset(buf, 0, 512); fwrite(buf, 1, 512 - done % 512, o); }
        fclose(f);
        printf("emu-pack: %s (%ld bytes)\n", argv[i], n);
    }
    hdr(o, -1, "");
    fclose(o);
    return 0;
}
