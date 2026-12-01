/* Host tool for tests/host/k7/lld_oracle.py: link a module object with the
 * kernel's loader (kernel/module/modload.c) at fixed run addresses and
 * write each region to OUTDIR, plus where every section went.
 * Usage: modlink OBJ OUTDIR TEXT RODATA DATA [name=addr ...]. Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "module.h"

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "usage: modlink OBJ OUTDIR TEXT RODATA DATA [name=addr ...]\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *obj = malloc((size_t)n);
    if (fread(obj, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f);

    int nex = argc - 6;
    struct ksym *ex = calloc((size_t)(nex ? nex : 1), sizeof *ex);
    for (int i = 0; i < nex; i++) {
        char *eq = strchr(argv[6 + i], '=');
        if (!eq) return 2;
        *eq = 0;
        ex[i].name = argv[6 + i];
        ex[i].addr = strtoull(eq + 1, 0, 0);
    }
    struct mod_layout lay;
    int e = mod_layout(obj, (size_t)n, &lay);
    if (e) { printf("error layout %d\n", e); free(ex); free(obj); return 1; }
    struct mod_mem mem;
    for (int r = 0; r < MOD_NREGIONS; r++) {
        mem.write[r] = malloc(lay.size[r] ? lay.size[r] : 1);
        mem.run[r] = strtoull(argv[3 + r], 0, 0);
    }
    struct mod_linked lk;
    e = mod_link(obj, (size_t)n, &lay, &mem, ex, nex, &lk);
    if (e) {
        printf("error link %d\n", e);
        for (int r = 0; r < MOD_NREGIONS; r++) free(mem.write[r]);
        free(ex);
        free(obj);
        return 1;
    }
    static const char *rn[MOD_NREGIONS] = { "text", "rodata", "data" };
    for (int r = 0; r < MOD_NREGIONS; r++) {
        char path[4096];
        snprintf(path, sizeof path, "%s/%s.bin", argv[2], rn[r]);
        FILE *o = fopen(path, "wb");
        if (!o || fwrite(mem.write[r], 1, lay.size[r], o) != lay.size[r]) return 2;
        fclose(o);
        printf("region %s 0x%llx %llu\n", rn[r], (unsigned long long)mem.run[r], (unsigned long long)lay.size[r]);
    }
    for (int i = 1;; i++) {
        int region;
        unsigned long long off;
        uint64_t o64;
        if (mod_section_place(obj, (size_t)n, i, &region, &o64) != MOD_OK) break;
        off = o64;
        if (region >= 0) printf("section %d %s %llu\n", i, rn[region], off);
    }
    printf("veneers %d\ninit 0x%llx\nexit 0x%llx\nname %s\n", lay.nveneers, (unsigned long long)lk.init,
           (unsigned long long)lk.exit, lk.name);
    for (int r = 0; r < MOD_NREGIONS; r++) free(mem.write[r]);
    free(ex);
    free(obj);
    return 0;
}
