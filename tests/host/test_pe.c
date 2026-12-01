/* Host tests for the PE32+ parser (packs/windows/common/pe.c): hand-built
 * images for every rule, the real ARM64 test programs from tools/win/
 * checked against llvm-readobj (an independent oracle), and a mutation
 * fuzzer run under ASan/UBSan. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include "pe.h"

/* ---- a small PE writer ---- */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

/* Layout of the hand-built image: DOS header, "PE\0\0" at 0x80, COFF
 * header, a 240-byte PE32+ optional header (16 directories), the section
 * table, then section data from 0x400:
 *   .text  rva 0x1000 vsize 0x100  raw 0x400 size 0x200  R-X
 *   .rdata rva 0x2000 vsize 0x300  raw 0x600 size 0x400  R--
 *   .data  rva 0x3000 vsize 0x2000 raw 0xa00 size 0x200  RW- (bss after)
 * SizeOfImage 0x5000, file 0xc00 bytes. */
#define LFANEW 0x80
#define COFF (LFANEW + 4)
#define OPT (COFF + 20)
#define OPT_SIZE 240
#define SECT (OPT + OPT_SIZE)
#define FILE_LEN 0xc00
#define BASE 0x140000000ull
#define IMG_SIZE 0x5000
#define SCN_TEXT 0x60000020u
#define SCN_RDATA 0x40000040u
#define SCN_DATA 0xc0000040u

static uint8_t file[0x10000];
static uint8_t view[0x10000];

static void section(int i, const char *name, uint32_t vsize, uint32_t rva, uint32_t raw_size,
                    uint32_t raw_off, uint32_t flags) {
    uint8_t *s = file + SECT + 40 * i;
    memset(s, 0, 40);
    memcpy(s, name, strlen(name) < 8 ? strlen(name) : 8);
    put32(s + 8, vsize); put32(s + 12, rva); put32(s + 16, raw_size); put32(s + 20, raw_off);
    put32(s + 36, flags);
}

static size_t build(void) {
    memset(file, 0, sizeof file);
    file[0] = 'M'; file[1] = 'Z';
    put32(file + 0x3c, LFANEW);
    memcpy(file + LFANEW, "PE\0\0", 4);
    put16(file + COFF, PE_MACHINE_ARM64);
    put16(file + COFF + 2, 3);                 /* sections */
    put16(file + COFF + 16, OPT_SIZE);
    put16(file + COFF + 18, 0x22);             /* executable, large address aware */
    put16(file + OPT, 0x20b);
    put32(file + OPT + 16, 0x1010);            /* entry */
    put64(file + OPT + 24, BASE);
    put32(file + OPT + 32, 0x1000);            /* section alignment */
    put32(file + OPT + 36, 0x200);             /* file alignment */
    put32(file + OPT + 56, IMG_SIZE);
    put32(file + OPT + 60, 0x400);             /* size of headers */
    put16(file + OPT + 68, 3);                 /* console */
    put16(file + OPT + 70, 0x8160);
    put64(file + OPT + 72, 0x100000); put64(file + OPT + 80, 0x1000);
    put64(file + OPT + 88, 0x100000); put64(file + OPT + 96, 0x1000);
    put32(file + OPT + 108, 16);
    section(0, ".text", 0x100, 0x1000, 0x200, 0x400, SCN_TEXT);
    section(1, ".rdata", 0x300, 0x2000, 0x400, 0x600, SCN_RDATA);
    section(2, ".data", 0x2000, 0x3000, 0x200, 0xa00, SCN_DATA);
    for (int i = 0; i < 0x200; i++) file[0x400 + i] = (uint8_t)(0x11 + i);
    for (int i = 0; i < 0x400; i++) file[0x600 + i] = (uint8_t)(0x22 + i);
    for (int i = 0; i < 0x200; i++) file[0xa00 + i] = (uint8_t)(0x33 + i);
    return FILE_LEN;
}

static void dir(int idx, uint32_t rva, uint32_t size) {
    put32(file + OPT + 112 + 8 * idx, rva);
    put32(file + OPT + 116 + 8 * idx, size);
}

/* ---- probe ---- */
static void test_probe(void) {
    size_t len = build();
    CHECK(pe_probe(file, len) == 1);
    CHECK(pe_probe(file, 64) == 1);            /* the DOS header is enough */
    CHECK(pe_probe(file, 63) == 0);
    CHECK(pe_probe(NULL, 0) == 0);
    file[1] = 'X';
    CHECK(pe_probe(file, len) == 0);
    build();
    put32(file + 0x3c, 0x3c);                  /* inside the DOS header */
    CHECK(pe_probe(file, len) == 0);
    put32(file + 0x3c, 0x82);                  /* not 4-aligned */
    CHECK(pe_probe(file, len) == 0);
    put32(file + 0x3c, PE_LFANEW_MAX + 4);     /* too far */
    CHECK(pe_probe(file, len) == 0);
    put32(file + 0x3c, PE_LFANEW_MAX);
    CHECK(pe_probe(file, len) == 1);           /* far, but allowed: parse decides */
    put32(file + 0x3c, 0x40);
    CHECK(pe_probe(file, len) == 1);
    /* An ELF file is not a PE. */
    memcpy(file, "\x7f" "ELF", 4);
    CHECK(pe_probe(file, len) == 0);
}

static struct pe_image img;

/* ---- parse: the good image ---- */
static void test_parse_good(void) {
    size_t len = build();
    CHECK(pe_parse(file, len, &img) == PE_OK);
    CHECK(img.machine == PE_MACHINE_ARM64);
    CHECK(img.characteristics == 0x22);
    CHECK(img.subsystem == 3);
    CHECK(img.dll_characteristics == 0x8160);
    CHECK(img.image_base == BASE);
    CHECK(img.entry_rva == 0x1010);
    CHECK(img.size_of_image == IMG_SIZE);
    CHECK(img.size_of_headers == 0x400);
    CHECK(img.section_align == 0x1000 && img.file_align == 0x200);
    CHECK(img.stack_reserve == 0x100000 && img.stack_commit == 0x1000);
    CHECK(img.heap_reserve == 0x100000 && img.heap_commit == 0x1000);
    CHECK(img.nsections == 3);
    CHECK_STR(img.sec[0].name, ".text");
    CHECK_STR(img.sec[1].name, ".rdata");
    CHECK_STR(img.sec[2].name, ".data");
    CHECK(img.sec[0].rva == 0x1000 && img.sec[0].vsize == 0x100);
    CHECK(img.sec[0].raw_off == 0x400 && img.sec[0].raw_size == 0x100);   /* clipped to vsize */
    CHECK(img.sec[1].raw_size == 0x300);
    CHECK(img.sec[2].vsize == 0x2000 && img.sec[2].raw_size == 0x200);
    CHECK(img.sec[0].prot == (PE_PROT_R | PE_PROT_X));
    CHECK(img.sec[1].prot == PE_PROT_R);
    CHECK(img.sec[2].prot == (PE_PROT_R | PE_PROT_W));
    CHECK(img.sec[2].flags == SCN_DATA);
    for (int i = 0; i < PE_DIR_COUNT; i++) CHECK(img.dir[i].rva == 0 && img.dir[i].size == 0);
    /* An eight-character name has no NUL in the file. */
    section(1, ".rdata12", 0x300, 0x2000, 0x400, 0x600, SCN_RDATA);
    CHECK(pe_parse(file, len, &img) == PE_OK);
    CHECK_STR(img.sec[1].name, ".rdata12");
}

/* Build the good image, apply one change, parse. */
#define BAD(change, want) do { size_t l_ = build(); change; \
    int r_ = pe_parse(file, l_, &img); CHECK(r_ == (want)); \
    if (r_ != (want)) fprintf(stderr, "  got %d for: %s\n", r_, #change); } while (0)

static void test_parse_headers(void) {
    CHECK(pe_parse(NULL, 0, &img) == PE_ESHORT);
    build();
    CHECK(pe_parse(file, 63, &img) == PE_ESHORT);
    CHECK(pe_parse(file, LFANEW + 4 + 20 + 100, &img) == PE_ESHORT);   /* optional header cut */
    CHECK(pe_parse(file, SECT + 40 * 2, &img) == PE_ESHORT);           /* section table cut */
    BAD(file[0] = 'N', PE_EMAGIC);
    BAD(put32(file + 0x3c, 0x81), PE_EMAGIC);
    BAD(put32(file + 0x3c, 0x30), PE_EMAGIC);
    BAD(file[LFANEW + 2] = 'X', PE_EMAGIC);
    BAD(put32(file + 0x3c, 0xbf0), PE_ESHORT);                         /* header past the end */
    BAD(put16(file + COFF, 0x8664), PE_EMACHINE);                      /* x64 */
    BAD(put16(file + COFF, 0xa641), PE_EMACHINE);                      /* ARM64EC (object-only) */
    BAD(put16(file + COFF, 0x014c), PE_EMACHINE);                      /* i386 */
    BAD(put16(file + OPT, 0x10b), PE_ECLASS);                          /* PE32 */
    BAD(put16(file + COFF + 18, 0x20), PE_ECLASS);                     /* not executable */
    BAD(put16(file + COFF + 16, 100), PE_EHEADER);                     /* optional header too small */
    BAD(put16(file + COFF + 16, 200), PE_EHEADER);                     /* 16 directories don't fit */
    BAD((put32(file + OPT + 108, 11), put16(file + COFF + 16, 112 + 8 * 11)), PE_ESECTION); /* table moves */
    BAD(put16(file + COFF + 2, 0), PE_ESECTION);
    BAD(put16(file + COFF + 2, PE_MAX_SECTIONS + 1), PE_ESECTION);
    BAD(put32(file + OPT + 32, 0x3000), PE_EHEADER);                   /* section alignment not a power of 2 */
    BAD(put32(file + OPT + 32, 0x800), PE_EHEADER);                    /* below the page size */
    BAD(put32(file + OPT + 36, 0x100), PE_EHEADER);                    /* file alignment below 512 */
    BAD(put32(file + OPT + 36, 0x20000), PE_EHEADER);                  /* above 64 KiB */
    BAD(put32(file + OPT + 36, 0x300), PE_EHEADER);                    /* not a power of 2 */
    BAD((put32(file + OPT + 36, 0x2000)), PE_EHEADER);                 /* larger than section alignment */
    BAD(put64(file + OPT + 24, BASE + 0x1000), PE_EHEADER);            /* base not 64 KiB aligned */
    BAD((put64(file + OPT + 24, 0xffffffffffff0000ull), put32(file + OPT + 56, 0x20000)), PE_EHEADER); /* base + size wraps */
    BAD(put32(file + OPT + 56, IMG_SIZE + 0x10), PE_EHEADER);          /* size not section-aligned */
    BAD(put32(file + OPT + 56, 0), PE_EHEADER);
    BAD(put32(file + OPT + 56, PE_IMAGE_MAX + 0x1000), PE_EHEADER);
    BAD(put32(file + OPT + 60, 0), PE_EHEADER);                         /* headers shorter than the table */
    BAD(put32(file + OPT + 60, 0x410), PE_EHEADER);                    /* not file-aligned */
    BAD(put32(file + OPT + 60, 0x1200), PE_EHEADER);                   /* reaches into .text */
    BAD(put64(file + OPT + 80, 0x200000), PE_EHEADER);                 /* stack commit > reserve */
    BAD(put64(file + OPT + 96, 0x200000), PE_EHEADER);                 /* heap commit > reserve */
    /* More than the 16 defined directories is refused, even with room. */
    size_t len = build();
    put32(file + OPT + 108, 17);
    CHECK(pe_parse(file, len, &img) == PE_EHEADER);
    put16(file + COFF + 16, OPT_SIZE + 8);
    CHECK(pe_parse(file, len, &img) == PE_EHEADER);
}

static void test_parse_sections(void) {
    BAD(section(1, ".rdata", 0, 0x2000, 0, 0x600, SCN_RDATA), PE_ESECTION);       /* empty */
    BAD(section(1, ".rdata", 0x300, 0x2800, 0x400, 0x600, SCN_RDATA), PE_ESECTION); /* not aligned */
    BAD(section(1, ".rdata", 0x300, 0x1000, 0x400, 0x600, SCN_RDATA), PE_ESECTION); /* same page as .text */
    BAD(section(2, ".data", 0x2000, 0x2000, 0x200, 0xa00, SCN_DATA), PE_ESECTION);  /* overlaps .rdata */
    BAD(section(2, ".data", 0x100, 0x1000, 0x200, 0xa00, SCN_DATA), PE_ESECTION);   /* goes backwards */
    BAD(section(2, ".data", 0x3000, 0x3000, 0x200, 0xa00, SCN_DATA), PE_ESECTION);  /* past SizeOfImage */
    BAD(section(2, ".data", 0xffffffffu, 0x3000, 0x200, 0xa00, SCN_DATA), PE_ESECTION); /* wraps */
    BAD(section(1, ".rdata", 0x300, 0x2000, 0x400, 0x610, SCN_RDATA), PE_ESECTION); /* raw not file-aligned */
    BAD(section(2, ".data", 0x2000, 0x3000, 0x400, 0xa00, SCN_DATA), PE_ESECTION);  /* raw past the file */
    BAD(section(2, ".data", 0x2000, 0x3000, 0x200, 0xfffffe00u, SCN_DATA), PE_ESECTION); /* raw offset wraps */
    BAD(section(0, ".text", 0x100, 0x1000, 0x200, 0x400, SCN_TEXT | PE_SCN_MEM_WRITE), PE_EWX);
    BAD(section(1, ".rdata", 0x300, 0x2000, 0x400, 0x600, 0xe0000040u), PE_EWX);
    BAD(put32(file + OPT + 16, 0), PE_EENTRY);                     /* an exe needs an entry point */
    BAD(put32(file + OPT + 16, 0x2000), PE_EENTRY);                /* in .rdata */
    BAD(put32(file + OPT + 16, 0x1100), PE_EENTRY);                /* past .text's vsize */
    BAD(put32(file + OPT + 16, 0x9000), PE_EENTRY);                /* outside the image */
    BAD(dir(PE_DIR_IMPORT, 0x2000, 0x3001), PE_EDIR);              /* runs past SizeOfImage */
    BAD(dir(PE_DIR_IMPORT, 0xfffffff0u, 0x20), PE_EDIR);           /* wraps */
    BAD(dir(PE_DIR_SECURITY, 0xb00, 0x200), PE_EDIR);              /* certificates: a file range */

    /* Accepted. */
    size_t len = build();
    section(1, ".rdata", 0, 0x2000, 0x400, 0x600, SCN_RDATA);      /* vsize 0: the raw size is used */
    CHECK(pe_parse(file, len, &img) == PE_OK);
    CHECK(img.sec[1].vsize == 0x400 && img.sec[1].raw_size == 0x400);
    build();
    section(2, ".bss", 0x1000, 0x4000, 0, 0xdead, SCN_DATA);       /* a gap; no raw data, offset ignored */
    CHECK(pe_parse(file, len, &img) == PE_OK);
    CHECK(img.sec[2].raw_size == 0 && img.sec[2].raw_off == 0);
    build();
    put16(file + COFF + 18, 0x2022);                               /* a DLL */
    put32(file + OPT + 16, 0);
    CHECK(pe_parse(file, len, &img) == PE_OK && img.entry_rva == 0);
    build();
    dir(PE_DIR_IMPORT, 0x2010, 0x28);
    dir(PE_DIR_BASERELOC, 0x3000, 0);                              /* size 0: absent */
    dir(PE_DIR_SECURITY, 0xa00, 0x200);                            /* file range, inside the file */
    dir(11, 0x300, 0x40);                                          /* bound imports may sit in the headers */
    CHECK(pe_parse(file, len, &img) == PE_OK);
    CHECK(img.dir[PE_DIR_IMPORT].rva == 0x2010 && img.dir[PE_DIR_IMPORT].size == 0x28);
    CHECK(img.dir[PE_DIR_BASERELOC].rva == 0 && img.dir[PE_DIR_BASERELOC].size == 0);
    CHECK(img.dir[PE_DIR_SECURITY].rva == 0xa00 && img.dir[11].rva == 0x300);
}

/* ---- map ---- */
static void test_map(void) {
    size_t len = build();
    CHECK(pe_parse(file, len, &img) == PE_OK);
    memset(view, 0xaa, sizeof view);
    CHECK(pe_map(file, len, &img, view, IMG_SIZE - 1) == PE_EVIEW);
    CHECK(pe_map(file, len, &img, view, IMG_SIZE + 1) == PE_EVIEW);
    CHECK(view[0] == 0xaa);                                  /* nothing written on an error */
    CHECK(pe_map(file, len, &img, view, IMG_SIZE) == PE_OK);
    CHECK(memcmp(view, file, 0x400) == 0);                   /* headers */
    int zero_ok = 1;
    for (int i = 0x400; i < 0x1000; i++) zero_ok &= view[i] == 0;
    CHECK(zero_ok);
    CHECK(memcmp(view + 0x1000, file + 0x400, 0x100) == 0);  /* .text: vsize 0x100 of raw 0x200 */
    zero_ok = 1;
    for (int i = 0x1100; i < 0x2000; i++) zero_ok &= view[i] == 0;
    CHECK(zero_ok);
    CHECK(memcmp(view + 0x2000, file + 0x600, 0x300) == 0);
    CHECK(memcmp(view + 0x3000, file + 0xa00, 0x200) == 0);
    zero_ok = 1;
    for (int i = 0x3200; i < IMG_SIZE; i++) zero_ok &= view[i] == 0;
    CHECK(zero_ok);
    CHECK(view[IMG_SIZE] == 0xaa);                           /* nothing past the view */
    /* A file shorter than the parsed image says is refused, not overread. */
    CHECK(pe_map(file, 0xa00, &img, view, IMG_SIZE) == PE_ESHORT);
}

/* ---- relocations ---- */
/* Relocation blocks are written into .data's raw bytes (file 0xa00 = RVA
 * 0x3000); the fields they fix are in .rdata (file 0x600 = RVA 0x2000). */
static size_t reloc_image(const uint16_t *entries, int n, uint32_t page, uint32_t block_size) {
    size_t len = build();
    uint8_t *b = file + 0xa00;
    put32(b, page);
    put32(b + 4, block_size ? block_size : (uint32_t)(8 + 2 * n));
    for (int i = 0; i < n; i++) put16(b + 8 + 2 * i, entries[i]);
    dir(PE_DIR_BASERELOC, 0x3000, (8 + 2 * (uint32_t)n + 3) & ~3u);
    put64(file + 0x600, BASE + 0x1234);
    put64(file + 0x608, BASE + 0x2000);
    put64(file + 0x6f8, 0x1111111111111111ull);
    return len;
}

static int relocate(size_t len, uint64_t to) {
    if (pe_parse(file, len, &img) != PE_OK) return 99;
    if (pe_map(file, len, &img, view, img.size_of_image) != PE_OK) return 98;
    return pe_relocate(view, img.size_of_image, &img, to);
}

static void test_relocate(void) {
    uint16_t good[] = { 0xa000, 0xa008, 0x0000, 0x0000 };    /* DIR64 x2, ABSOLUTE padding */
    size_t len = reloc_image(good, 4, 0x2000, 0);
    CHECK(relocate(len, BASE + 0x10000) == PE_OK);
    CHECK(get64(view + 0x2000) == BASE + 0x10000 + 0x1234);
    CHECK(get64(view + 0x2008) == BASE + 0x10000 + 0x2000);
    CHECK(get64(view + 0x20f8) == 0x1111111111111111ull);   /* untouched */
    CHECK(relocate(len, BASE - 0x40000000) == PE_OK);       /* downwards */
    CHECK(get64(view + 0x2000) == BASE - 0x40000000 + 0x1234);
    CHECK(relocate(len, BASE) == PE_OK);                    /* no move */
    CHECK(relocate(len, BASE + 0x1000) == PE_ERELOC);       /* not on a 64 KiB boundary */
    CHECK(get64(view + 0x2000) == BASE + 0x1234);
    CHECK(pe_relocate(view, img.size_of_image - 1, &img, BASE) == PE_EVIEW);

    /* Errors leave the view unchanged, even for blocks before the bad one. */
    uint16_t bad_type[] = { 0xa000, 0x3008 };                /* HIGHLOW: not for ARM64 */
    len = reloc_image(bad_type, 2, 0x2000, 0);
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    CHECK(get64(view + 0x2000) == BASE + 0x1234);
    CHECK(relocate(len, BASE) == PE_ERELOC);                 /* checked even with no move */
    uint16_t far[] = { 0xaffc };                             /* 8 bytes from 0x4ffc: past the image */
    len = reloc_image(far, 1, 0x4000, 0);
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    len = reloc_image(good, 2, 0xfffff000u, 0);              /* page + offset wraps */
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    len = reloc_image(good, 2, 0x2000, 6);                   /* block shorter than its header */
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    len = reloc_image(good, 2, 0x2000, 14);                  /* not a multiple of 4 */
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    len = reloc_image(good, 2, 0x2000, 0x100);               /* runs past the directory */
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    len = reloc_image(good, 2, 0x2000, 0);
    dir(PE_DIR_BASERELOC, 0x3000, 16);                       /* 4 bytes left over: not a block */
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
    /* Two blocks. */
    len = reloc_image(good, 2, 0x2000, 0);
    put32(file + 0xa0c, 0x2000); put32(file + 0xa10, 12); put16(file + 0xa14, 0xa0f8); put16(file + 0xa16, 0);
    dir(PE_DIR_BASERELOC, 0x3000, 24);
    CHECK(relocate(len, BASE + 0x10000) == PE_OK);
    CHECK(get64(view + 0x20f8) == 0x1111111111111111ull + 0x10000);
    /* No relocations needed: the image moves as it is... */
    len = build();
    CHECK(relocate(len, BASE) == PE_OK);
    CHECK(relocate(len, BASE + 0x10000) == PE_OK);
    /* ...unless they were stripped (IMAGE_FILE_RELOCS_STRIPPED). */
    put16(file + COFF + 18, 0x23);
    CHECK(relocate(len, BASE) == PE_OK);
    CHECK(relocate(len, BASE + 0x10000) == PE_ERELOC);
}

/* ---- imports ---- */
/* .rdata (file 0x600 = RVA 0x2000) holds two import descriptors, their
 * lookup tables and names, and a delay-load descriptor. R(rva) is the
 * file offset of an .rdata RVA. */
#define R(rva) (file + 0x600 + ((rva) - 0x2000))
static void put_desc(uint32_t at, uint32_t ilt, uint32_t name, uint32_t iat) {
    put32(R(at), ilt); put32(R(at) + 12, name); put32(R(at) + 16, iat);
}
static size_t import_image(void) {
    size_t len = build();
    memset(file + 0x600, 0, 0x400);
    put_desc(0x2000, 0x2080, 0x2100, 0x20c0);
    put_desc(0x2014, 0, 0x2110, 0x20e0);                     /* no lookup table: use the IAT */
    put64(R(0x2080), 0x2120); put64(R(0x2088), 0x8000000000000007ull);
    put64(R(0x20c0), 0x2120); put64(R(0x20c8), 0x8000000000000007ull);
    put64(R(0x20e0), 0x2130);
    memcpy(R(0x2100), "KERNEL32.dll", 13);
    memcpy(R(0x2110), "testdll.dll", 12);
    put16(R(0x2120), 5); memcpy(R(0x2122), "ExitProcess", 12);
    put16(R(0x2130), 0); memcpy(R(0x2132), "Foo", 4);
    /* delay-load descriptor at 0x2200 */
    put32(R(0x2200), 1); put32(R(0x2204), 0x2110); put32(R(0x2208), 0x3100);
    put32(R(0x220c), 0x3108); put32(R(0x2210), 0x2240);
    put64(R(0x2240), 0x2130);
    dir(PE_DIR_IMPORT, 0x2000, 60);
    dir(PE_DIR_DELAY_IMPORT, 0x2200, 64);
    return len;
}
static int load_view(size_t len) {
    if (pe_parse(file, len, &img) != PE_OK) return -100;
    return pe_map(file, len, &img, view, img.size_of_image);
}

static void test_imports(void) {
    struct pe_import_dll d;
    struct pe_import_sym sym;
    size_t len = import_image();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 0, &d) == PE_OK);
    CHECK_STR(d.name, "KERNEL32.dll");
    CHECK(d.lookup_rva == 0x2080 && d.iat_rva == 0x20c0 && !d.delay);
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 0, &sym) == PE_OK);
    CHECK(sym.name && !strcmp(sym.name, "ExitProcess") && sym.hint == 5 && sym.iat_slot_rva == 0x20c0);
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 1, &sym) == PE_OK);
    CHECK(!sym.name && sym.hint == 7 && sym.iat_slot_rva == 0x20c8);
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 2, &sym) == PE_END);
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 1, &d) == PE_OK);
    CHECK_STR(d.name, "testdll.dll");
    CHECK(d.lookup_rva == 0x20e0 && d.iat_rva == 0x20e0);
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 0, &sym) == PE_OK && !strcmp(sym.name, "Foo"));
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 1, &sym) == PE_END);
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 2, &d) == PE_END);
    CHECK(pe_import_dll(view, IMG_SIZE - 1, &img, 0, &d) == PE_EVIEW);

    CHECK(pe_delay_dll(view, IMG_SIZE, &img, 0, &d) == PE_OK);
    CHECK_STR(d.name, "testdll.dll");
    CHECK(d.delay && d.handle_rva == 0x3100 && d.iat_rva == 0x3108 && d.lookup_rva == 0x2240);
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 0, &sym) == PE_OK && !strcmp(sym.name, "Foo"));
    CHECK(sym.iat_slot_rva == 0x3108);
    CHECK(pe_import_sym(view, IMG_SIZE, &d, 1, &sym) == PE_END);
    CHECK(pe_delay_dll(view, IMG_SIZE, &img, 1, &d) == PE_END);

    /* No import directories. */
    len = build();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 0, &d) == PE_END);
    CHECK(pe_delay_dll(view, IMG_SIZE, &img, 0, &d) == PE_END);

    /* Damage. */
#define BAD_IMP(change, call, want) do { size_t l_ = import_image(); change; \
        CHECK(load_view(l_) == PE_OK); int r_ = (call); CHECK(r_ == (want)); \
        if (r_ != (want)) fprintf(stderr, "  got %d for: %s\n", r_, #change); } while (0)
    BAD_IMP(put32(R(0x200c), 0x4ffe), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_ESTRING); /* empty name (zero bss) */
    BAD_IMP(put32(R(0x200c), 0x9000), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_ESTRING); /* name outside */
    BAD_IMP(put32(R(0x200c), 0), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT);      /* no name */
    BAD_IMP(put32(R(0x2010), 0), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT);      /* no IAT */
    BAD_IMP(put32(R(0x2010), 0x4ffc), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT); /* IAT slot runs off */
    BAD_IMP(dir(PE_DIR_IMPORT, 0x4ff0, 0x10), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT); /* no room for a descriptor */
    BAD_IMP(memset(R(0x2000), 0x41, 0x80), pe_import_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT);
    BAD_IMP(put64(R(0x2080), 0x100002120ull), (pe_import_dll(view, IMG_SIZE, &img, 0, &d),
            pe_import_sym(view, IMG_SIZE, &d, 0, &sym)), PE_EIMPORT);                 /* name RVA bits 31-62 */
    BAD_IMP(put64(R(0x2088), 0x8000000000010007ull), (pe_import_dll(view, IMG_SIZE, &img, 0, &d),
            pe_import_sym(view, IMG_SIZE, &d, 1, &sym)), PE_EIMPORT);                 /* ordinal above 16 bits */
    BAD_IMP(put64(R(0x2080), 0x4fff), (pe_import_dll(view, IMG_SIZE, &img, 0, &d),
            pe_import_sym(view, IMG_SIZE, &d, 0, &sym)), PE_ESTRING);                 /* hint/name off the end */
    BAD_IMP(put32(R(0x2000), 0x4ffc), (pe_import_dll(view, IMG_SIZE, &img, 0, &d),
            pe_import_sym(view, IMG_SIZE, &d, 0, &sym)), PE_EIMPORT);                 /* lookup table off the end */
    BAD_IMP(put32(R(0x2200), 0), pe_delay_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT); /* not RVA-based */
    BAD_IMP(put32(R(0x2200), 3), pe_delay_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT); /* reserved bits */
    BAD_IMP(put32(R(0x2208), 0x4ffc), pe_delay_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT); /* handle slot */
    BAD_IMP(put32(R(0x2210), 0), pe_delay_dll(view, IMG_SIZE, &img, 0, &d), PE_EIMPORT);  /* no name table */
    /* A name of PE_NAME_MAX - 1 characters is fine; one more is not. */
    len = import_image();
    memset(file + 0xa00, 'a', 0x200);                        /* .data raw, then zero bss */
    put32(R(0x200c), 0x3000);
    CHECK(load_view(len) == PE_OK);
    memset(view + 0x3000, 'a', PE_NAME_MAX - 1);
    view[0x3000 + PE_NAME_MAX - 1] = 0;
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 0, &d) == PE_OK && strlen(d.name) == PE_NAME_MAX - 1);
    view[0x3000 + PE_NAME_MAX - 1] = 'a';
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 0, &d) == PE_ESTRING);
    /* A name running into the end of the image. */
    put32(view + 0x200c, 0x4ff0);
    memset(view + 0x4ff0, 'b', 0x10);
    CHECK(pe_import_dll(view, IMG_SIZE, &img, 0, &d) == PE_ESTRING);
}

/* ---- exports ---- */
/* An export directory in .rdata: base 5, four address-table slots (code,
 * a forwarder, an empty slot, code) and three sorted names. */
static size_t export_image(void) {
    size_t len = build();
    memset(file + 0x600, 0, 0x400);
    put32(R(0x200c), 0x2100);                 /* DLL name */
    put32(R(0x2010), 5);                      /* ordinal base */
    put32(R(0x2014), 4);                      /* address table entries */
    put32(R(0x2018), 3);                      /* names */
    put32(R(0x201c), 0x2040); put32(R(0x2020), 0x2060); put32(R(0x2024), 0x2070);
    put32(R(0x2040), 0x1010); put32(R(0x2044), 0x2110); put32(R(0x2048), 0); put32(R(0x204c), 0x1020);
    put32(R(0x2060), 0x2130); put32(R(0x2064), 0x2140); put32(R(0x2068), 0x2150);
    put16(R(0x2070), 0); put16(R(0x2072), 1); put16(R(0x2074), 3);
    memcpy(R(0x2100), "testdll.dll", 12);
    memcpy(R(0x2110), "KERNEL32.ExitProcess", 21);
    memcpy(R(0x2130), "Alpha", 6); memcpy(R(0x2140), "Beta", 5); memcpy(R(0x2150), "Gamma", 6);
    dir(PE_DIR_EXPORT, 0x2000, 0x180);
    return len;
}

static void test_exports(void) {
    struct pe_exports ex;
    struct pe_export e;
    size_t len = export_image();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_exports(view, IMG_SIZE, &img, &ex) == PE_OK);
    CHECK_STR(ex.dll_name, "testdll.dll");
    CHECK(ex.ordinal_base == 5 && ex.nfuncs == 4 && ex.nnames == 3);
    CHECK(ex.dir_rva == 0x2000 && ex.dir_size == 0x180);
    CHECK(pe_export_by_ordinal(view, IMG_SIZE, &ex, 5, &e) == PE_OK && e.rva == 0x1010 && !e.forwarder);
    CHECK(pe_export_by_ordinal(view, IMG_SIZE, &ex, 6, &e) == PE_OK && e.forwarder);
    CHECK(e.forwarder && !strcmp(e.forwarder, "KERNEL32.ExitProcess") && e.ordinal == 6);
    CHECK(pe_export_by_ordinal(view, IMG_SIZE, &ex, 7, &e) == PE_ENOTFOUND);   /* empty slot */
    CHECK(pe_export_by_ordinal(view, IMG_SIZE, &ex, 8, &e) == PE_OK && e.rva == 0x1020);
    CHECK(pe_export_by_ordinal(view, IMG_SIZE, &ex, 4, &e) == PE_ENOTFOUND);
    CHECK(pe_export_by_ordinal(view, IMG_SIZE, &ex, 9, &e) == PE_ENOTFOUND);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Gamma", 0, &e) == PE_OK && e.rva == 0x1020 && e.ordinal == 8);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Gamma", 2, &e) == PE_OK && e.ordinal == 8);  /* right hint */
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Alpha", 9999, &e) == PE_OK && e.rva == 0x1010);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Beta", 1, &e) == PE_OK && e.forwarder);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Delta", 0, &e) == PE_ENOTFOUND);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Alph", 0, &e) == PE_ENOTFOUND);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "Alphab", 0, &e) == PE_ENOTFOUND);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "", 0, &e) == PE_ENOTFOUND);
    CHECK(pe_export_by_name(view, IMG_SIZE, &ex, "alpha", 0, &e) == PE_ENOTFOUND);       /* case-sensitive */
    CHECK(pe_export_name(view, IMG_SIZE, &ex, 0, &e) == PE_OK && !strcmp(e.name, "Alpha") && e.ordinal == 5);
    CHECK(pe_export_name(view, IMG_SIZE, &ex, 2, &e) == PE_OK && !strcmp(e.name, "Gamma") && e.ordinal == 8);
    CHECK(pe_export_name(view, IMG_SIZE, &ex, 3, &e) == PE_END);
    CHECK(pe_exports(view, IMG_SIZE - 1, &img, &ex) == PE_EVIEW);

    len = build();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_exports(view, IMG_SIZE, &img, &ex) == PE_END);               /* none */

#define BAD_EXP(change, call, want) do { size_t l_ = export_image(); change; \
        CHECK(load_view(l_) == PE_OK); int r_ = (call); CHECK(r_ == (want)); \
        if (r_ != (want)) fprintf(stderr, "  got %d for: %s\n", r_, #change); } while (0)
    BAD_EXP(dir(PE_DIR_EXPORT, 0x2000, 39), pe_exports(view, IMG_SIZE, &img, &ex), PE_EEXPORT);
    BAD_EXP(put32(R(0x201c), 0x4ff8), pe_exports(view, IMG_SIZE, &img, &ex), PE_EEXPORT);   /* address table off */
    BAD_EXP(put32(R(0x2014), 0x40000000), pe_exports(view, IMG_SIZE, &img, &ex), PE_EEXPORT);
    BAD_EXP(put32(R(0x2020), 0x4ffc), pe_exports(view, IMG_SIZE, &img, &ex), PE_EEXPORT);   /* name table off */
    BAD_EXP(put32(R(0x2024), 0x4ffe), pe_exports(view, IMG_SIZE, &img, &ex), PE_EEXPORT);   /* ordinal table off */
    BAD_EXP(put32(R(0x2010), 0xfffffffe), pe_exports(view, IMG_SIZE, &img, &ex), PE_EEXPORT); /* base + count wraps */
    BAD_EXP(put32(R(0x200c), 0x9000), pe_exports(view, IMG_SIZE, &img, &ex), PE_ESTRING);
    BAD_EXP(put16(R(0x2074), 4), (pe_exports(view, IMG_SIZE, &img, &ex),
            pe_export_by_name(view, IMG_SIZE, &ex, "Gamma", 2, &e)), PE_EEXPORT);           /* ordinal index too big */
    BAD_EXP(put32(R(0x2068), 0x9000), (pe_exports(view, IMG_SIZE, &img, &ex),
            pe_export_name(view, IMG_SIZE, &ex, 2, &e)), PE_ESTRING);
    BAD_EXP(put32(R(0x2044), 0x2178), (pe_exports(view, IMG_SIZE, &img, &ex),
            pe_export_by_ordinal(view, IMG_SIZE, &ex, 6, &e)), PE_EEXPORT);                  /* forwarder runs off the directory */
    BAD_EXP(memcpy(R(0x2110), "KERNEL32ExitProcess", 20), (pe_exports(view, IMG_SIZE, &img, &ex),
            pe_export_by_ordinal(view, IMG_SIZE, &ex, 6, &e)), PE_EEXPORT);                  /* forwarder without a dot */
    BAD_EXP(put32(R(0x204c), 0x9000), (pe_exports(view, IMG_SIZE, &img, &ex),
            pe_export_by_ordinal(view, IMG_SIZE, &ex, 8, &e)), PE_EEXPORT);                  /* points outside */
}

/* ---- TLS ---- */
/* A TLS directory in .rdata whose VAs assume the image sits at tbase:
 * template 0x3000-0x3010 plus 0x20 zero bytes, index slot 0x3100,
 * callbacks at 0x2100: two in .text, then NULL. */
static size_t tls_image(uint64_t tbase) {
    size_t len = build();
    memset(file + 0x600, 0, 0x400);
    put64(R(0x2000), tbase + 0x3000); put64(R(0x2008), tbase + 0x3010);
    put64(R(0x2010), tbase + 0x3100); put64(R(0x2018), tbase + 0x2100);
    put32(R(0x2020), 0x20);
    put64(R(0x2100), tbase + 0x1010); put64(R(0x2108), tbase + 0x1020);
    dir(PE_DIR_TLS, 0x2000, 40);
    return len;
}

static void test_tls(void) {
    struct pe_tls t;
    uint32_t cb;
    size_t len = tls_image(BASE);
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_tls(view, IMG_SIZE, &img, BASE, &t) == PE_OK);
    CHECK(t.start_rva == 0x3000 && t.end_rva == 0x3010 && t.zero_fill == 0x20);
    CHECK(t.index_rva == 0x3100 && t.callbacks_rva == 0x2100);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, 0, &cb) == PE_OK && cb == 0x1010);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, 1, &cb) == PE_OK && cb == 0x1020);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, 2, &cb) == PE_END);
    /* After relocation the VAs are for the new base. */
    len = tls_image(0x7f0000000000ull);
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_tls(view, IMG_SIZE, &img, 0x7f0000000000ull, &t) == PE_OK && t.index_rva == 0x3100);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, 0x7f0000000000ull, &t, 1, &cb) == PE_OK && cb == 0x1020);
    CHECK(pe_tls(view, IMG_SIZE, &img, BASE, &t) == PE_ETLS);          /* wrong base: outside */
    CHECK(pe_tls(view, IMG_SIZE - 1, &img, BASE, &t) == PE_EVIEW);
    /* No callbacks. */
    len = tls_image(BASE);
    put64(R(0x2018), 0);
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_tls(view, IMG_SIZE, &img, BASE, &t) == PE_OK && t.callbacks_rva == 0);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, 0, &cb) == PE_END);
    /* No TLS. */
    len = build();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_tls(view, IMG_SIZE, &img, BASE, &t) == PE_END);

#define BAD_TLS(change, want) do { size_t l_ = tls_image(BASE); change; \
        CHECK(load_view(l_) == PE_OK); int r_ = pe_tls(view, IMG_SIZE, &img, BASE, &t); \
        if (r_ == PE_OK) for (unsigned i_ = 0; i_ < 8 && r_ == PE_OK; i_++) \
            r_ = pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, i_, &cb); \
        CHECK(r_ == (want)); if (r_ != (want)) fprintf(stderr, "  got %d for: %s\n", r_, #change); } while (0)
    BAD_TLS((void)0, PE_END);                                              /* the good one walks to the end */
    BAD_TLS(dir(PE_DIR_TLS, 0x2000, 39), PE_ETLS);
    BAD_TLS(put64(R(0x2000), BASE + 0x3020), PE_ETLS);                     /* start after end */
    BAD_TLS(put64(R(0x2008), BASE + 0x5001), PE_ETLS);                     /* end past the image */
    BAD_TLS(put64(R(0x2000), BASE - 0x10), PE_ETLS);                       /* below the base */
    BAD_TLS(put64(R(0x2010), BASE + 0x4ffe), PE_ETLS);                     /* index slot runs off */
    BAD_TLS(put64(R(0x2010), 0), PE_ETLS);                                 /* no index slot */
    BAD_TLS(put64(R(0x2018), BASE + 0x9000), PE_ETLS);                     /* callbacks outside */
    BAD_TLS(put32(R(0x2020), 0x7fffffff), PE_ETLS);                        /* template too big */
    BAD_TLS(put64(R(0x2108), BASE + 0x2000), PE_ETLS);                     /* a callback in .rdata */
    BAD_TLS(put64(R(0x2108), 0x1020), PE_ETLS);                            /* an RVA, not a VA */
    /* A callback array that never ends before the image does. */
    len = tls_image(BASE);
    CHECK(load_view(len) == PE_OK);
    put64(view + 0x2018, BASE + 0x4ff8);
    put64(view + 0x4ff8, BASE + 0x1010);
    CHECK(pe_tls(view, IMG_SIZE, &img, BASE, &t) == PE_OK);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, 0, &cb) == PE_OK);
    CHECK(pe_tls_callback(view, IMG_SIZE, &img, BASE, &t, 1, &cb) == PE_ETLS);
}

/* ---- .pdata ---- */
/* Four entries in .rdata: packed (0x1000, 64 bytes), .xdata (0x1040, 32
 * bytes), a packed fragment (0x1060, 16 bytes) and a link record (0x1080)
 * whose parent is the first entry. */
static size_t pdata_image(void) {
    size_t len = build();
    memset(file + 0x600, 0, 0x400);
    put32(R(0x2000), 0x1000); put32(R(0x2004), 1 | (16u << 2));
    put32(R(0x2008), 0x1040); put32(R(0x200c), 0x2100);
    put32(R(0x2010), 0x1060); put32(R(0x2014), 2 | (4u << 2));
    put32(R(0x2018), 0x1080); put32(R(0x201c), 0x2000 | 3);
    put32(R(0x2100), 8);                      /* .xdata: function length 8 words */
    dir(PE_DIR_EXCEPTION, 0x2000, 32);
    return len;
}

static void test_pdata(void) {
    struct pe_function fn;
    unsigned n;
    size_t len = pdata_image();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_pdata_count(&img, &n) == PE_OK && n == 4);
    CHECK(pe_pdata_entry(view, IMG_SIZE, &img, 0, &fn) == PE_OK);
    CHECK(fn.begin_rva == 0x1000 && fn.length == 64 && fn.flag == 1);
    CHECK(pe_pdata_entry(view, IMG_SIZE, &img, 1, &fn) == PE_OK);
    CHECK(fn.begin_rva == 0x1040 && fn.length == 32 && fn.flag == 0 && fn.unwind == 0x2100);
    CHECK(pe_pdata_entry(view, IMG_SIZE, &img, 2, &fn) == PE_OK && fn.length == 16 && fn.flag == 2);
    CHECK(pe_pdata_entry(view, IMG_SIZE, &img, 4, &fn) == PE_END);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x1000, &fn) == PE_OK && fn.begin_rva == 0x1000);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x103c, &fn) == PE_OK && fn.begin_rva == 0x1000);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x1040, &fn) == PE_OK && fn.begin_rva == 0x1040);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x105c, &fn) == PE_OK && fn.begin_rva == 0x1040);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x1068, &fn) == PE_OK && fn.begin_rva == 0x1060);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x1070, &fn) == PE_ENOTFOUND);   /* a gap */
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0xffc, &fn) == PE_ENOTFOUND);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x1084, &fn) == PE_OK);           /* the island */
    CHECK(fn.begin_rva == 0x1000 && fn.flag == 1 && fn.length == 64);           /* is its parent */
    len = build();
    CHECK(load_view(len) == PE_OK);
    CHECK(pe_pdata_count(&img, &n) == PE_OK && n == 0);
    CHECK(pe_pdata_find(view, IMG_SIZE, &img, 0x1000, &fn) == PE_ENOTFOUND);

#define BAD_PD(change, want) do { size_t l_ = pdata_image(); change; CHECK(load_view(l_) == PE_OK); \
        int r_ = pe_pdata_count(&img, &n); \
        if (r_ == PE_OK) r_ = pe_pdata_find(view, IMG_SIZE, &img, 0x1044, &fn); \
        if (r_ == PE_OK) r_ = pe_pdata_find(view, IMG_SIZE, &img, 0x1084, &fn); \
        CHECK(r_ == (want)); if (r_ != (want)) fprintf(stderr, "  got %d for: %s\n", r_, #change); } while (0)
    BAD_PD((void)0, PE_OK);
    BAD_PD(dir(PE_DIR_EXCEPTION, 0x2000, 30), PE_EPDATA);                 /* not whole entries */
    BAD_PD(put32(R(0x200c), 0x5000), PE_EPDATA);                          /* .xdata off the end */
    BAD_PD(put32(R(0x201c), 0x9000 | 3), PE_EPDATA);                      /* parent outside */
    BAD_PD(put32(R(0x201c), 0x2018 | 3), PE_EPDATA);                      /* parent is a link itself */
    BAD_PD(put32(R(0x201c), 0x2004 | 3), PE_EPDATA);                      /* parent not an entry */
}

/* ---- the real test programs against llvm-readobj ---- */
#ifdef WIN_DIR
static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) b[n] = 0;
    *len = (size_t)n;
    return b;
}

#define MAX_FACTS 4096
static char *facts[MAX_FACTS];
static int nfacts;

__attribute__((format(printf, 1, 2))) static void fact(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (nfacts < MAX_FACTS) facts[nfacts++] = strdup(line);
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* Our parser's facts about one file, in readobj_facts.py's format. */
static int our_facts(const uint8_t *f, size_t len) {
    struct pe_image im;
    nfacts = 0;
    if (pe_parse(f, len, &im) != PE_OK) return -1;
    uint8_t *a = calloc(1, im.size_of_image), *b = calloc(1, im.size_of_image);
    if (pe_map(f, len, &im, a, im.size_of_image) != PE_OK) return -2;
    fact("header machine=0x%x chars=0x%x base=0x%llx entry=0x%x image=0x%x headers=0x%x salign=0x%x "
         "falign=0x%x subsystem=%u dllchars=0x%x stack=0x%llx/0x%llx heap=0x%llx/0x%llx",
         im.machine, im.characteristics, (unsigned long long)im.image_base, im.entry_rva, im.size_of_image,
         im.size_of_headers, im.section_align, im.file_align, im.subsystem, im.dll_characteristics,
         (unsigned long long)im.stack_reserve, (unsigned long long)im.stack_commit,
         (unsigned long long)im.heap_reserve, (unsigned long long)im.heap_commit);
    for (int d = 0; d < PE_DIR_COUNT; d++)
        if (im.dir[d].size) fact("dir %d rva=0x%x size=0x%x", d, im.dir[d].rva, im.dir[d].size);
    for (unsigned i = 0; i < im.nsections; i++)
        fact("section %s rva=0x%x vsize=0x%x raw=0x%x flags=0x%x", im.sec[i].name, im.sec[i].rva,
             im.sec[i].vsize, im.sec[i].raw_size, im.sec[i].flags);
    struct pe_import_dll dll;
    struct pe_import_sym sym;
    for (int delay = 0; delay < 2; delay++)
        for (unsigned i = 0; (delay ? pe_delay_dll(a, im.size_of_image, &im, i, &dll)
                                    : pe_import_dll(a, im.size_of_image, &im, i, &dll)) == PE_OK; i++)
            for (unsigned k = 0; pe_import_sym(a, im.size_of_image, &dll, k, &sym) == PE_OK; k++) {
                if (sym.name) fact("%s %s %s", delay ? "delay" : "import", dll.name, sym.name);
                else fact("%s %s #%u", delay ? "delay" : "import", dll.name, sym.hint);
            }
    struct pe_exports ex;
    if (pe_exports(a, im.size_of_image, &im, &ex) == PE_OK) {
        for (uint32_t o = ex.ordinal_base; o - ex.ordinal_base < ex.nfuncs; o++) {
            struct pe_export e, n;
            if (pe_export_by_ordinal(a, im.size_of_image, &ex, o, &e) != PE_OK) continue;
            const char *name = "-";
            for (unsigned k = 0; pe_export_name(a, im.size_of_image, &ex, k, &n) == PE_OK; k++)
                if (n.ordinal == o) name = n.name;
            if (e.forwarder) fact("export %u %s fwd=%s", o, name, e.forwarder);
            else fact("export %u %s rva=0x%x", o, name, e.rva);
        }
    }
    /* Relocations, seen from outside: map the image again 64 KiB higher;
     * every 8-byte field that moved by exactly that much is one. */
    const uint64_t delta = 0x10000;
    if (pe_map(f, len, &im, b, im.size_of_image) != PE_OK) return -3;
    if (pe_relocate(b, im.size_of_image, &im, im.image_base + delta) != PE_OK) return -4;
    /* delta is a multiple of 64 KiB, so a moved field's first changed byte
     * is its third; anything else that changed is reported as a stray. */
    for (uint32_t off = 0; off < im.size_of_image; ) {
        if (a[off] == b[off]) { off++; continue; }
        uint32_t start = off - 2;
        if (off >= 2 && start + 8 <= im.size_of_image && get64(b + start) - get64(a + start) == delta) {
            fact("reloc 0x%x", start);
            off = start + 8;
        } else {
            fact("stray change at 0x%x", off);
            off++;
        }
    }
    struct pe_tls t;
    if (pe_tls(a, im.size_of_image, &im, im.image_base, &t) == PE_OK) {
        fact("tls start=0x%x end=0x%x index=0x%x callbacks=0x%x zerofill=0x%x", t.start_rva, t.end_rva,
             t.index_rva, t.callbacks_rva, t.zero_fill);
        uint32_t cb;
        for (unsigned k = 0; pe_tls_callback(a, im.size_of_image, &im, im.image_base, &t, k, &cb) == PE_OK; k++)
            fact("tlscallback 0x%x", cb);
    }
    struct pe_function fn;
    for (unsigned k = 0; pe_pdata_entry(a, im.size_of_image, &im, k, &fn) == PE_OK; k++) {
        fact("function 0x%x len=%u", fn.begin_rva, fn.length);
        struct pe_function g;
        CHECK(pe_pdata_find(a, im.size_of_image, &im, fn.begin_rva + fn.length - 4, &g) == PE_OK &&
              g.begin_rva == fn.begin_rva);
    }
    free(a);
    free(b);
    qsort(facts, (size_t)nfacts, sizeof facts[0], cmp_str);
    return 0;
}

static void test_real(const char *name, int want_callbacks) {
    char path[256];
    size_t len, flen;
    snprintf(path, sizeof path, "%s/%s", WIN_DIR, name);
    uint8_t *f = read_file(path, &len);
    snprintf(path, sizeof path, "%s/%s.facts", WIN_DIR, name);
    char *want = (char *)read_file(path, &flen);
    CHECK(f && want);
    if (!f || !want) return;
    CHECK(pe_probe(f, len) == 1);
    CHECK(our_facts(f, len) == 0);
    /* Compare line by line; tlscallback lines are ours only (readobj
     * doesn't list callbacks): check them apart. */
    int callbacks = 0, i = 0;
    char *save, *line = strtok_r(want, "\n", &save);
    while (line || i < nfacts) {
        if (i < nfacts && !strncmp(facts[i], "tlscallback ", 12)) { callbacks++; i++; continue; }
        if (!line || i >= nfacts || strcmp(line, facts[i])) {
            check_count++; check_failures++;
            fprintf(stderr, "%s: readobj says \"%s\", we say \"%s\"\n", name, line ? line : "(nothing)",
                    i < nfacts ? facts[i] : "(nothing)");
            break;
        }
        check_count++;
        line = strtok_r(NULL, "\n", &save);
        i++;
    }
    CHECK(callbacks == want_callbacks);
    for (int k = 0; k < nfacts; k++) free(facts[k]);
    free(f);
    free(want);
}
#endif

/* ---- fuzzing: no input may crash the parser or make it read outside its
 * buffers (ASan watches exact-size copies), and every image it accepts
 * must obey the rules the mapper relies on ---- */
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

static int accepted, mapped, walked;

/* The rules pe_parse() promises (pe.h), checked independently. */
static void check_rules(const struct pe_image *im, size_t len) {
    int ok = im->machine == PE_MACHINE_ARM64 && im->nsections >= 1 && im->nsections <= PE_MAX_SECTIONS &&
             im->size_of_image && im->size_of_image <= PE_IMAGE_MAX && !(im->image_base & 0xffff) &&
             im->section_align >= PE_PAGE && !(im->size_of_image % im->section_align) &&
             im->size_of_headers <= len;
    uint64_t prev_end = im->size_of_headers;
    for (unsigned i = 0; i < im->nsections; i++) {
        const struct pe_section *sec = &im->sec[i];
        ok &= sec->vsize > 0 && !(sec->rva % PE_PAGE) && sec->rva >= prev_end;
        ok &= (uint64_t)sec->rva + sec->vsize <= im->size_of_image;
        ok &= sec->raw_size <= sec->vsize && (uint64_t)sec->raw_off + sec->raw_size <= len;
        ok &= !((sec->prot & PE_PROT_W) && (sec->prot & PE_PROT_X));
        prev_end = ((uint64_t)sec->rva + sec->vsize + PE_PAGE - 1) & ~(uint64_t)(PE_PAGE - 1);
    }
    for (int d = 0; d < PE_DIR_COUNT; d++)
        ok &= (uint64_t)im->dir[d].rva + im->dir[d].size <= (d == PE_DIR_SECURITY ? len : im->size_of_image);
    if (im->entry_rva || !(im->characteristics & PE_FILE_DLL)) {
        int found = 0;
        for (unsigned i = 0; i < im->nsections; i++)
            if (im->entry_rva >= im->sec[i].rva && im->entry_rva - im->sec[i].rva < im->sec[i].vsize)
                found = im->sec[i].prot & PE_PROT_X;
        ok &= found != 0;
    }
    CHECK(ok);
}

/* Run every walker over a mapped view; results must stay inside it. */
static void walk_all(const struct pe_image *im, uint8_t *v) {
    size_t n = im->size_of_image;
    struct pe_import_dll dll;
    struct pe_import_sym sym;
    for (int delay = 0; delay < 2; delay++)
        for (unsigned i = 0; i < 64 && (delay ? pe_delay_dll(v, n, im, i, &dll) : pe_import_dll(v, n, im, i, &dll)) == PE_OK; i++) {
            CHECK((const uint8_t *)dll.name >= v && (const uint8_t *)dll.name + strlen(dll.name) < v + n);
            for (unsigned k = 0; k < 256 && pe_import_sym(v, n, &dll, k, &sym) == PE_OK; k++) {
                CHECK((uint64_t)sym.iat_slot_rva + 8 <= n);
                if (sym.name) CHECK((const uint8_t *)sym.name + strlen(sym.name) < v + n);
                walked++;
            }
        }
    struct pe_exports ex;
    struct pe_export e;
    if (pe_exports(v, n, im, &ex) == PE_OK) {
        for (unsigned k = 0; k < 256 && pe_export_name(v, n, &ex, k, &e) == PE_OK; k++) {
            struct pe_export f;
            CHECK(pe_export_by_name(v, n, &ex, e.name, (uint16_t)k, &f) == PE_OK);
            walked++;
        }
        for (uint32_t k = 0; k < 64; k++)
            if (pe_export_by_ordinal(v, n, &ex, ex.ordinal_base + k, &e) == PE_OK)
                CHECK(e.forwarder ? (const uint8_t *)e.forwarder >= v : e.rva < n);
        pe_export_by_name(v, n, &ex, "td_add", 0, &e);
    }
    struct pe_tls t;
    if (pe_tls(v, n, im, im->image_base, &t) == PE_OK) {
        uint32_t cb;
        CHECK(t.start_rva <= t.end_rva && t.end_rva <= n && (uint64_t)t.index_rva + 4 <= n);
        for (unsigned k = 0; k < 64 && pe_tls_callback(v, n, im, im->image_base, &t, k, &cb) == PE_OK; k++)
            CHECK(cb < n);
    }
    struct pe_function fn;
    for (unsigned k = 0; k < 64 && pe_pdata_entry(v, n, im, k, &fn) == PE_OK; k++) {}
    for (int k = 0; k < 8; k++) pe_pdata_find(v, n, im, rnd() % (uint32_t)(n + 64), &fn);
    /* Relocate up and back: a good table returns the view to itself. */
    uint8_t *copy = malloc(n);
    memcpy(copy, v, n);
    if (pe_relocate(v, n, im, im->image_base + 0x10000) == PE_OK) {
        CHECK(pe_relocate(v, n, im, im->image_base) == PE_OK);   /* checks only: the base didn't change */
        struct pe_image moved = *im;
        moved.image_base += 0x10000;
        CHECK(pe_relocate(v, n, &moved, im->image_base) == PE_OK);
        CHECK(!memcmp(v, copy, n));
    } else {
        CHECK(!memcmp(v, copy, n));                               /* errors change nothing */
    }
    free(copy);
}

static void fuzz_one(const uint8_t *src, size_t len) {
    size_t n = len;
    if (rnd() % 8 == 0) n = rnd() % (len + 1);                    /* cut short */
    uint8_t *f = malloc(n ? n : 1);
    memcpy(f, src, n);
    int edits = 1 + (int)(rnd() % 6);
    for (int k = 0; k < edits && n; k++) {
        /* Mostly the headers and the first pages, where the tables are. */
        size_t at = rnd() % 4 ? rnd() % (n < 0x800 ? n : 0x800) : rnd() % n;
        switch (rnd() % 4) {
        case 0: f[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
        case 1: f[at] = (uint8_t)rnd(); break;
        case 2: if (at + 4 <= n) { static const uint32_t v[] = { 0, 1, 0xffffffffu, 0x7fffffffu, 0x1000, 0x5000, 0x8000, 0x10000 };
                                    put32(f + at, v[rnd() % 8]); } break;
        default: if (at + 4 <= n) put32(f + at, rnd()); break;
        }
    }
    struct pe_image *im = malloc(sizeof *im);
    pe_probe(f, n);
    if (pe_parse(f, n, im) == PE_OK) {
        accepted++;
        check_rules(im, n);
        if (im->size_of_image <= 0x100000) {
            uint8_t *v = malloc(im->size_of_image);
            if (pe_map(f, n, im, v, im->size_of_image) == PE_OK) {
                mapped++;
                walk_all(im, v);
            }
            free(v);
        }
    }
    free(im);
    free(f);
}

#define FUZZ_TOTAL 300000
static void test_fuzz(void) {
    static uint8_t srcs[8][0x2000];
    size_t lens[8];
    int nsrc = 0;
    uint16_t good[] = { 0xa000, 0xa008, 0x0000, 0x0000 };
    lens[nsrc] = build();                         memcpy(srcs[nsrc++], file, FILE_LEN);
    lens[nsrc] = reloc_image(good, 4, 0x2000, 0); memcpy(srcs[nsrc++], file, FILE_LEN);
    lens[nsrc] = import_image();                  memcpy(srcs[nsrc++], file, FILE_LEN);
    lens[nsrc] = export_image();                  memcpy(srcs[nsrc++], file, FILE_LEN);
    lens[nsrc] = tls_image(BASE);                 memcpy(srcs[nsrc++], file, FILE_LEN);
    lens[nsrc] = pdata_image();                   memcpy(srcs[nsrc++], file, FILE_LEN);
    int per = FUZZ_TOTAL / 10;                    /* 6 hand-built + 4 real programs */
    for (int s = 0; s < nsrc; s++)
        for (int i = 0; i < per; i++) fuzz_one(srcs[s], lens[s]);
    int done = per * nsrc;
#ifdef WIN_DIR
    static const char *const real[] = { "hello.exe", "testdll.dll", "delaydll.dll", "hybrid-x.dll" };
    for (int r = 0; r < 4; r++) {
        char path[256];
        size_t len;
        snprintf(path, sizeof path, "%s/%s", WIN_DIR, real[r]);
        uint8_t *f = read_file(path, &len);
        CHECK(f != NULL);
        if (!f) continue;
        int count = r == 3 ? FUZZ_TOTAL - done : per;
        for (int i = 0; i < count; i++) fuzz_one(f, len);
        done += count;
        free(f);
    }
#endif
    printf("pe fuzz: %d inputs, %d accepted, %d mapped, %d table entries walked\n", done, accepted, mapped, walked);
    CHECK(accepted > 10000 && mapped > 10000 && walked > 10000);   /* the fuzzer reaches the deep paths */
}

int main(void) {
    test_probe();
    test_parse_good();
    test_parse_headers();
    test_parse_sections();
    test_map();
    test_relocate();
    test_imports();
    test_exports();
    test_tls();
    test_pdata();
#ifdef WIN_DIR
    test_real("hello.exe", 1);
    test_real("testdll.dll", 0);
    test_real("delaydll.dll", 0);
    test_real("hybrid-x.dll", 0);                 /* ARM64X: read as plain ARM64 */
    {   /* ARM64EC: lld-link writes machine 0x8664; refused until the translator */
        size_t len;
        uint8_t *f = read_file(WIN_DIR "/hybrid-ec.dll", &len);
        CHECK(f && pe_probe(f, len) == 1 && pe_parse(f, len, &img) == PE_EMACHINE);
        free(f);
    }
#endif
    test_fuzz();
    CHECK_DONE("pe");
}
