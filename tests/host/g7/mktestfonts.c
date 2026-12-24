/* The fonts the G7 boot case draws with (dev builds put them in
 * /share/testfonts): block shapes for the characters of the demo's page,
 * built by the layout tests' font builder. Not real fonts, so the case needs
 * no download; the frame is still compared pixel for pixel.
 *
 *   mktestfonts OUTDIR      writes OUTDIR/ui.ttf and OUTDIR/mono.ttf
 * Our own code. */
#include <stdio.h>
#include "layout_fonts.h"

static void chars(lf_set *s, int mono) {
    s->n = 0;
    s->upem = 1000;
    static const uint32_t ranges[][2] = {
        { 0x20, 0x7E }, { 0xA0, 0xA0 }, { 0xB7, 0xB7 }, { 0xC0, 0xFF }, { 0x141, 0x142 }, { 0x179, 0x17A },
        { 0x300, 0x30C }, { 0x386, 0x386 }, { 0x388, 0x38A }, { 0x38C, 0x38C }, { 0x38E, 0x3A1 }, { 0x3A3, 0x3CE },
        { 0x401, 0x45F }, { 0x1EBF, 0x1EBF }, { 0x1EC7, 0x1EC7 }, { 0x2026, 0x2026 },
    };
    for (size_t i = 0; i < sizeof ranges / sizeof *ranges; i++)
        for (uint32_t cp = ranges[i][0]; cp <= ranges[i][1]; cp++) {
            int adv = mono ? 600 : cp == ' ' ? 260 : cp < 128 && strchr("iljI!.,:;'|", (int)cp) ? 280
                      : cp < 128 && strchr("mwMW", (int)cp) ? 820 : 560;
            lf_add(s, cp, cp, cp >= 0x300 && cp <= 0x30C ? 0 : adv);
        }
    if (mono) lf_add(s, 0x5D0, 0x5EA, 600); /* Hebrew from the second font only */
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: mktestfonts OUTDIR\n");
        return 2;
    }
    for (int mono = 0; mono < 2; mono++) {
        static lf_set set;
        static fb out;
        chars(&set, mono);
        size_t n = lf_build(&set, mono ? 0 : LF_LAYOUT | LF_AXES, &out);
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.ttf", argv[1], mono ? "mono" : "ui");
        FILE *f = fopen(path, "wb");
        if (!f || fwrite(out.b, 1, n, f) != n || fclose(f)) {
            fprintf(stderr, "mktestfonts: can't write %s\n", path);
            return 1;
        }
    }
    return 0;
}
