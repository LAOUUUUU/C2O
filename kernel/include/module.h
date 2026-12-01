/* Loadable kernel modules (K7): AArch64 ELF64 relocatable objects (ET_REL,
 * a `.o` built with the kernel's flags). The loader is a pure function of
 * the object bytes: mod_layout says how much memory each region needs,
 * the caller provides it (where to write it and where it will run), and
 * mod_link copies the sections, resolves undefined symbols against the
 * kernel's export table only, applies the relocations with every range
 * check the AArch64 ELF spec asks for, and finds the module's descriptor.
 * The caller then maps text R-X, rodata R, data RW and syncs the I-cache.
 * The object buffer must be private and unchanging from mod_layout to the
 * end of mod_link (kernel memory, never a mapping someone else can write):
 * mod_link reads it again.
 * See docs/decisions/006-modules-and-packs.md. */
#ifndef C2O_MODULE_H
#define C2O_MODULE_H
#include <stddef.h>
#include <stdint.h>

/* The module interface version this kernel speaks. A module states the
 * version it was built for; any other is refused. Within one version the
 * export table only grows. */
/* 2 (K8): exec_image, binfmt (fixup) and personality (ops) changed shape;
 * the personality service table (services.h) joined the exports. */
#define MODULE_API_VERSION 2
#define MODULE_MAGIC 0x4d4f3243u   /* "C2OM" */
#define MODULE_NAME_MAX 32

/* Every module defines exactly one global `c2o_module` of this shape. */
struct c2o_module {
    uint32_t magic;                 /* MODULE_MAGIC */
    uint32_t api;                   /* MODULE_API_VERSION it was built for */
    char name[MODULE_NAME_MAX];     /* NUL-terminated */
    int (*init)(void);              /* registers its binfmt/personality/driver; 0 = loaded */
    void (*exit)(void);             /* undoes init; required (it may do nothing) */
};
#define MODULE_DESC_SIZE 56         /* sizeof(struct c2o_module) on AArch64 */
#define MODULE_DESC_SYMBOL "c2o_module"

/* One kernel symbol modules may use. */
struct ksym {
    const char *name;
    uint64_t addr;
};

enum { MOD_TEXT = 0, MOD_RODATA = 1, MOD_DATA = 2, MOD_NREGIONS = 3 };

#define MOD_MAX_SIZE (64ull << 20)   /* all regions together */
#define MOD_MAX_ALIGN 4096
#define MOD_VENEER_SIZE 16           /* ldr x16, #8; br x16; .quad target */

struct mod_layout {
    uint64_t size[MOD_NREGIONS];     /* text includes the veneers at its end */
    uint64_t align[MOD_NREGIONS];    /* the regions' run addresses must be aligned to this */
    int nveneers;
};

struct mod_mem {
    uint8_t *write[MOD_NREGIONS];    /* where mod_link writes each region (size from the layout) */
    uint64_t run[MOD_NREGIONS];      /* the address each region will run at */
};

struct mod_linked {
    int desc_region;                 /* where the c2o_module descriptor ended up */
    uint64_t desc_off;
    uint64_t init, exit;             /* run addresses, inside the text region */
    char name[MODULE_NAME_MAX];
};

enum {
    MOD_OK = 0,
    MOD_EARG = -1,       /* bad arguments, or a region address not aligned */
    MOD_ESHORT = -2,     /* a header or table runs past the end of the file */
    MOD_EFORMAT = -3,    /* not an ELF64 little-endian AArch64 relocatable object */
    MOD_ESECTION = -4,   /* a section we can't load (W+X, TLS, constructors, bad alignment...) */
    MOD_ESYMBOL = -5,    /* a malformed symbol (bad section, name, value) */
    MOD_ECOMMON = -6,    /* a COMMON symbol: build with -fno-common */
    MOD_EUNDEF = -7,     /* an undefined symbol the kernel doesn't export */
    MOD_ERELOC = -8,     /* a relocation type we don't apply, or SHT_REL */
    MOD_ERANGE = -9,     /* a relocation's value doesn't fit or isn't aligned */
    MOD_ETOOBIG = -10,   /* over MOD_MAX_SIZE */
    MOD_EDESC = -11,     /* no valid c2o_module descriptor, or a wrong API version */
};

int mod_layout(const void *elf, size_t len, struct mod_layout *out);
int mod_link(const void *elf, size_t len, const struct mod_layout *lay, const struct mod_mem *mem,
             const struct ksym *exports, int nexports, struct mod_linked *out);
/* For tests and tools: where section i went (-1 region if it isn't loaded). */
int mod_section_place(const void *elf, size_t len, int i, int *region, uint64_t *off);
#endif
