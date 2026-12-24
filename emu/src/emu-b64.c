/* emu-b64 - print a file as base64 lines prefixed with "B64:" (to carry files out over the serial log).
 * Decode on the host with tools/emu/b64_extract.py. */
#include <stdio.h>
static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
int main(int argc, char **argv) {
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f) { perror(argc > 1 ? argv[1] : "usage: emu-b64 file"); return 1; }
    unsigned char in[57]; size_t n;
    while ((n = fread(in, 1, sizeof in, f)) > 0) {
        char out[80]; int o = 0;
        for (size_t i = 0; i < n; i += 3) {
            unsigned v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
            out[o++] = T[v >> 18 & 63]; out[o++] = T[v >> 12 & 63];
            out[o++] = i + 1 < n ? T[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
        }
        out[o] = 0; printf("B64:%s\n", out);
    }
    fclose(f); return 0;
}
