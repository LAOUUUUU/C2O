/* console_replay W H OUT.ppm < bytes: the frame the text console shows
 * after these bytes on a W x H display (G4), drawn by the kernel's own
 * console core. The display boot cases feed it what the serial port
 * printed after "c2o: display: console on" and compare its frame with
 * QEMU's screendump, byte for byte. Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "display.h"

static struct display_console con;

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: console_replay W H OUT.ppm < bytes\n");
        return 2;
    }
    uint32_t w = (uint32_t)atoi(argv[1]), h = (uint32_t)atoi(argv[2]);
    if (w < 16 || h < 16 || w > 4096 || h > 4096) return 2;
    struct display_surface s = { 0, w, h, w * 4 };
    s.px = calloc((size_t)s.stride, h);
    con_init(&con, &s);
    int c;
    while ((c = getchar()) != EOF) con_putc(&con, &s, (char)c);
    FILE *f = fopen(argv[3], "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            uint32_t v;
            memcpy(&v, s.px + (size_t)y * s.stride + x * 4, 4);
            unsigned char rgb[3] = { (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v };
            fwrite(rgb, 1, 3, f);
        }
    fclose(f);
    free(s.px);
    return 0;
}
