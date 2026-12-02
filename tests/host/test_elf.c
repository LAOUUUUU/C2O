/* Host tests for the ELF loader (kernel/core/elf.c), the binary format
 * registry (binfmt.c) and the personality registry (personality.c), with a
 * mutation fuzzer run under ASan/UBSan. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "binfmt.h"
#include "c2o_abi.h"
#include "elf.h"
#include "personality.h"

/* ---- a small ELF writer ---- */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

#define FILE_SIZE 0x3000
struct ph { uint32_t type, flags; uint64_t offset, vaddr, filesz, memsz; };

static uint8_t file[FILE_SIZE];

/* Header at 0, program headers at 64, a note at 0x200, text at 0x1000,
 * data at 0x2000. */
static size_t build(const struct ph *ph, int n, uint64_t entry) {
    memset(file, 0, sizeof file);
    memcpy(file, "\x7f" "ELF", 4);
    file[4] = 2; file[5] = 1; file[6] = 1;
    put16(file + 16, 2);           /* ET_EXEC */
    put16(file + 18, 183);         /* EM_AARCH64 */
    put32(file + 20, 1);
    put64(file + 24, entry);
    put64(file + 32, 64);
    put16(file + 52, 64);
    put16(file + 54, 56);
    put16(file + 56, (uint16_t)n);
    for (int i = 0; i < n; i++) {
        uint8_t *p = file + 64 + 56 * i;
        put32(p, ph[i].type); put32(p + 4, ph[i].flags);
        put64(p + 8, ph[i].offset); put64(p + 16, ph[i].vaddr); put64(p + 24, ph[i].vaddr);
        put64(p + 32, ph[i].filesz); put64(p + 40, ph[i].memsz); put64(p + 48, 0x1000);
    }
    return FILE_SIZE;
}

/* A note at off: owner, type, description. Returns its size. */
static uint64_t note(size_t off, const char *owner, uint32_t type, const char *desc, uint32_t desclen) {
    uint32_t namesz = (uint32_t)strlen(owner) + 1;
    put32(file + off, namesz); put32(file + off + 4, desclen); put32(file + off + 8, type);
    memcpy(file + off + 12, owner, namesz);
    size_t d = off + 12 + ((namesz + 3) & ~3u);
    memcpy(file + d, desc, desclen);
    return 12 + ((namesz + 3) & ~3u) + ((desclen + 3) & ~3u);
}

#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_NOTE 4
#define PF_X 1
#define PF_W 2
#define PF_R 4

static struct ph good[3];
static size_t good_build(void) {
    good[0] = (struct ph){ PT_LOAD, PF_R | PF_X, 0x1000, 0x400000, 0x100, 0x100 };
    good[1] = (struct ph){ PT_LOAD, PF_R | PF_W, 0x2000, 0x401000, 0x10, 0x2000 };
    good[2] = (struct ph){ PT_NOTE, PF_R, 0x200, 0, 0, 0 };
    size_t len = build(good, 3, 0x400010);
    uint64_t nsz = note(0x200, "C2O", C2O_NOTE_PERSONALITY, "c2o", 4);
    put64(file + 64 + 2 * 56 + 32, nsz);
    put64(file + 64 + 2 * 56 + 40, nsz);
    return len;
}

/* Change one field of program header i (byte offset within it) and load. */
static int with_ph64(int i, int field, uint64_t v) {
    size_t len = good_build();
    put64(file + 64 + 56 * i + field, v);
    struct exec_image img;
    return elf_load(file, len, &img);
}
static int with_flags(int i, uint32_t v) {
    size_t len = good_build();
    put32(file + 64 + 56 * i + 4, v);
    struct exec_image img;
    return elf_load(file, len, &img);
}

static void test_good(void) {
    size_t len = good_build();
    CHECK(elf_probe(file, len) == 1);
    struct exec_image img;
    memset(&img, 0xaa, sizeof img);
    CHECK(elf_load(file, len, &img) == ELF_OK);
    CHECK(img.entry == 0x400010);
    CHECK(img.nseg == 2);
    CHECK(img.seg[0].vaddr == 0x400000 && img.seg[0].memsz == 0x100 && img.seg[0].offset == 0x1000 &&
          img.seg[0].filesz == 0x100 && img.seg[0].flags == (SEG_R | SEG_X));
    CHECK(img.seg[1].vaddr == 0x401000 && img.seg[1].memsz == 0x2000 && img.seg[1].filesz == 0x10 &&
          img.seg[1].flags == (SEG_R | SEG_W));
    CHECK_STR(img.personality, "c2o");
}

static void test_probe(void) {
    size_t len = good_build();
    CHECK(elf_probe(file, 63) == 0);              /* shorter than a header */
    CHECK(elf_probe(file, 64) == 1);
    CHECK(elf_probe(0, 0) == 0);
    file[1] = 'e'; CHECK(elf_probe(file, len) == 0); file[1] = 'E';
    file[4] = 1; CHECK(elf_probe(file, len) == 0); file[4] = 2;   /* 32-bit */
    file[5] = 2; CHECK(elf_probe(file, len) == 0); file[5] = 1;   /* big-endian */
    put16(file + 18, 62); CHECK(elf_probe(file, len) == 0);       /* x86-64 */
    put16(file + 18, 183);
    CHECK(elf_probe("MZ\x90\0", 4) == 0);
}

static void test_errors(void) {
    struct exec_image img;
    size_t len = good_build();
    CHECK(elf_load(file, 63, &img) == ELF_ESHORT);
    file[0] = 0; CHECK(elf_load(file, len, &img) == ELF_EMAGIC);
    good_build(); file[4] = 1; CHECK(elf_load(file, len, &img) == ELF_ECLASS);
    good_build(); file[6] = 2; CHECK(elf_load(file, len, &img) == ELF_ECLASS);
    good_build(); put32(file + 20, 2); CHECK(elf_load(file, len, &img) == ELF_ECLASS);
    good_build(); put16(file + 18, 40); CHECK(elf_load(file, len, &img) == ELF_EMACHINE);
    good_build(); put16(file + 16, 3);                                                   /* ET_DYN: K8 */
    CHECK(elf_load(file, len, &img) == ELF_OK && img.flags == IMG_RELOC && img.align == EXEC_ALIGN_DEFAULT);
    good_build(); CHECK(elf_load(file, len, &img) == ELF_OK && img.flags == 0);           /* ET_EXEC: fixed */
    good_build(); put16(file + 16, 1); CHECK(elf_load(file, len, &img) == ELF_ETYPE);     /* ET_REL */
    good_build(); put16(file + 16, 4); CHECK(elf_load(file, len, &img) == ELF_ETYPE);     /* ET_CORE */
    good_build(); put16(file + 54, 32); CHECK(elf_load(file, len, &img) == ELF_EPHDR);
    good_build(); put16(file + 56, 0); CHECK(elf_load(file, len, &img) == ELF_EPHDR);
    good_build(); put16(file + 56, ELF_MAX_PHDRS + 1); CHECK(elf_load(file, len, &img) == ELF_EPHDR);
    good_build(); put64(file + 32, FILE_SIZE - 100); CHECK(elf_load(file, len, &img) == ELF_ESHORT);
    good_build(); put64(file + 32, ~0ull - 8); CHECK(elf_load(file, len, &img) == ELF_ESHORT);
    good_build(); put16(file + 52, 32); CHECK(elf_load(file, len, &img) == ELF_ECLASS);   /* ehsize */

    CHECK(with_ph64(1, 32, 0x3000) == ELF_ESEG);                  /* filesz > memsz */
    CHECK(with_ph64(1, 8, FILE_SIZE - 8) == ELF_ESEG);            /* runs off the file */
    CHECK(with_ph64(1, 8, ~0ull - 4) == ELF_ESEG);                /* offset wraps */
    CHECK(with_ph64(0, 16, 0x1000) == ELF_ESEG);                  /* under USER_MIN */
    CHECK(with_ph64(0, 16, 0) == ELF_ESEG);
    CHECK(with_ph64(1, 16, USER_IMAGE_TOP - 0x1000) == ELF_ESEG); /* past the image top */
    CHECK(with_ph64(1, 40, ~0ull - 0x400000) == ELF_ESEG);        /* vaddr + memsz wraps */
    CHECK(with_ph64(0, 16, 0xffff000040200000ull) == ELF_ESEG);   /* kernel half */
    CHECK(with_ph64(1, 40, USER_IMAGE_MAX) == ELF_ESEG);          /* with text: over the cap */
    CHECK(with_ph64(1, 40, USER_IMAGE_MAX - 0x100) == ELF_OK);    /* exactly at it */
    CHECK(with_ph64(1, 40, 0x100000000000ull) == ELF_ESEG);       /* 16 TiB of bss */
    CHECK(with_flags(1, PF_R | PF_W | PF_X) == ELF_EWX);
    CHECK(with_flags(0, PF_W | PF_X) == ELF_EWX);
    CHECK(with_ph64(1, 16, 0x400800) == ELF_EOVERLAP);            /* shares the text page */
    CHECK(with_ph64(1, 16, 0x3ff000) == ELF_EOVERLAP);            /* covers it */
    CHECK(with_ph64(1, 16, 0x400100) == ELF_EOVERLAP);

    len = good_build(); put64(file + 24, 0x401000);
    CHECK(elf_load(file, len, &img) == ELF_EENTRY);               /* entry in data */
    len = good_build(); put64(file + 24, 0x400100);
    CHECK(elf_load(file, len, &img) == ELF_EENTRY);               /* just past text */
    len = good_build(); put64(file + 24, 0x400002);
    CHECK(elf_load(file, len, &img) == ELF_EENTRY);               /* not 4-byte aligned */

    /* Interpreters and dynamic sections: not a static executable. */
    len = good_build(); put32(file + 64 + 2 * 56, PT_INTERP);
    CHECK(elf_load(file, len, &img) == ELF_EDYN);
    len = good_build(); put32(file + 64 + 2 * 56, PT_DYNAMIC);
    CHECK(elf_load(file, len, &img) == ELF_EDYN);

    /* No loadable segment; too many. */
    len = good_build(); put32(file + 64, 0x6474e551); put32(file + 64 + 56, 0x6474e551);
    CHECK(elf_load(file, len, &img) == ELF_ENOSEG);
    {
        /* K8: beyond 8 segments, up to EXEC_MAX_SEGS. */
        struct ph many[EXEC_MAX_SEGS + 1];
        for (int i = 0; i < EXEC_MAX_SEGS + 1; i++)
            many[i] = (struct ph){ PT_LOAD, PF_R, 0x1000, 0x400000 + 0x1000 * (uint64_t)i, 0x10, 0x10 };
        many[0].flags = PF_R | PF_X;
        len = build(many, EXEC_MAX_SEGS + 1, 0x400000);
        CHECK(elf_load(file, len, &img) == ELF_ENOSEG);
        len = build(many, EXEC_MAX_SEGS, 0x400000);
        CHECK(elf_load(file, len, &img) == ELF_OK && img.nseg == EXEC_MAX_SEGS);
        CHECK(exec_image_check(&img, len, 0, 1) == EXEC_IMG_OK);
        len = build(many, 9, 0x400000);
        CHECK(elf_load(file, len, &img) == ELF_OK && img.nseg == 9);
    }
    /* Empty segments are skipped. */
    CHECK(with_ph64(1, 40, 0) == ELF_ESEG);   /* filesz 0x10 > memsz 0 */
    len = good_build(); put64(file + 64 + 56 + 32, 0); put64(file + 64 + 56 + 40, 0);
    CHECK(elf_load(file, len, &img) == ELF_OK && img.nseg == 1);
    /* Execute-only text loads as readable too. */
    CHECK(with_flags(0, PF_X) == ELF_OK);
}

static void test_notes(void) {
    struct exec_image img;
    size_t len;
    uint8_t *nph = file + 64 + 2 * 56;
    /* No note: loads, with no personality (the process code refuses it). */
    len = good_build(); put32(nph, 0x6474e551);
    CHECK(elf_load(file, len, &img) == ELF_OK && img.personality[0] == 0);
    /* Another owner's note is ignored; ours after it is found. */
    len = good_build();
    uint64_t a = note(0x200, "GNU", 1, "\0\0\0\0\3\0\0\0\2\0\0\0\0\0\0\0", 16);
    uint64_t b = note(0x200 + a, "C2O", C2O_NOTE_PERSONALITY, "test", 5);
    put64(nph + 32, a + b);
    CHECK(elf_load(file, len, &img) == ELF_OK);
    CHECK_STR(img.personality, "test");
    /* Our owner with another type is ignored. */
    len = good_build(); note(0x200, "C2O", 7, "c2o", 4);
    CHECK(elf_load(file, len, &img) == ELF_OK && img.personality[0] == 0);
    /* Two personalities that disagree are refused; the same one twice is fine. */
    len = good_build();
    a = note(0x200, "C2O", C2O_NOTE_PERSONALITY, "c2o", 4);
    b = note(0x200 + a, "C2O", C2O_NOTE_PERSONALITY, "test", 5);
    put64(nph + 32, a + b);
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    note(0x200 + a, "C2O", C2O_NOTE_PERSONALITY, "c2o", 4);
    put64(nph + 32, a + a);
    CHECK(elf_load(file, len, &img) == ELF_OK);
    /* Description not NUL-terminated, empty, or too long. */
    len = good_build(); put64(nph + 32, note(0x200, "C2O", C2O_NOTE_PERSONALITY, "c2ox", 4));
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put64(nph + 32, note(0x200, "C2O", C2O_NOTE_PERSONALITY, "", 1));
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put64(nph + 32, note(0x200, "C2O", C2O_NOTE_PERSONALITY, "abcdefghijklmnop", 17));
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put64(nph + 32, note(0x200, "C2O", C2O_NOTE_PERSONALITY, "abcdefghijklmno", 16));
    CHECK(elf_load(file, len, &img) == ELF_OK);   /* 15 characters fit */
    /* Sizes that run past the note segment or wrap. */
    len = good_build(); put32(file + 0x200, 0xfffffffc);
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put32(file + 0x204, 0xfffffffd);
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put64(nph + 32, 8);            /* shorter than a note header */
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put64(nph + 8, FILE_SIZE - 4);   /* segment off the file */
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
    len = good_build(); put64(nph + 8, ~0ull - 2);
    CHECK(elf_load(file, len, &img) == ELF_ENOTE);
}

/* ---- K8: static PIE (ET_DYN with RELATIVE relocations) ---- */
#define DT_NEEDED 1
#define DT_PLTRELSZ 2
#define DT_RELA 7
#define DT_RELASZ 8
#define DT_RELAENT 9
#define DT_JMPREL 23
#define DT_RELR 36
#define R_RELATIVE 1027

/* Text RX at vaddr 0x1000 (file 0x1000, 0x800 bytes, the RELA table at
 * 0x1400 inside it), data RW at 0x2000 (file 0x2000, 0x100 bytes, 0x3000 of
 * memory, the dynamic section at 0x2080), a note. nrel relocations. */
static struct ph pie[4];
static size_t pie_build(int nrel) {
    pie[0] = (struct ph){ PT_LOAD, PF_R | PF_X, 0x1000, 0x1000, 0x800, 0x800 };
    pie[1] = (struct ph){ PT_LOAD, PF_R | PF_W, 0x2000, 0x2000, 0x100, 0x3000 };
    pie[2] = (struct ph){ PT_NOTE, PF_R, 0x200, 0, 0, 0 };
    pie[3] = (struct ph){ PT_DYNAMIC, PF_R | PF_W, 0x2080, 0x2080, 0x40, 0x40 };
    size_t len = build(pie, 4, 0x1010);
    put16(file + 16, 3);
    uint64_t nsz = note(0x200, "C2O", C2O_NOTE_PERSONALITY, "c2o", 4);
    put64(file + 64 + 2 * 56 + 32, nsz);
    put64(file + 64 + 2 * 56 + 40, nsz);
    uint8_t *d = file + 0x2080;
    put64(d, DT_RELA); put64(d + 8, 0x1400);
    put64(d + 16, DT_RELASZ); put64(d + 24, 24 * (uint64_t)nrel);
    put64(d + 32, DT_RELAENT); put64(d + 40, 24);
    put64(d + 48, 0); put64(d + 56, 0);
    for (int i = 0; i < nrel; i++) {
        uint8_t *e = file + 0x1400 + 24 * i;
        put64(e, 0x2000 + 8 * (uint64_t)i);          /* pointer slots in data (and bss past 0x2100) */
        put64(e + 8, R_RELATIVE);
        put64(e + 16, 0x1000 + 0x10 * (uint64_t)i);  /* pointing into text */
    }
    return len;
}

static struct { uint64_t va, v; } wrote[64];
static int nwrote, fail_at = -1;
static int record(void *ctx, uint64_t va, uint64_t v) {
    (void)ctx;
    if (nwrote == fail_at) return -77;
    if (nwrote < 64) { wrote[nwrote].va = va; wrote[nwrote].v = v; }
    nwrote++;
    return 0;
}

static int pie_with(int nrel, size_t at, uint64_t v) {
    size_t len = pie_build(nrel);
    put64(file + at, v);
    struct exec_image img;
    return elf_load(file, len, &img);
}

static void test_pie(void) {
    struct exec_image img;
    size_t len = pie_build(3);
    CHECK(elf_load(file, len, &img) == ELF_OK);
    CHECK(img.flags == IMG_RELOC && img.align == EXEC_ALIGN_DEFAULT && img.nseg == 2 && img.entry == 0x1010);
    CHECK(exec_image_check(&img, len, 0, 1) == EXEC_IMG_ERANGE);              /* text under USER_MIN at slide 0 */
    CHECK(exec_image_check(&img, len, 0x10000000, 1) == EXEC_IMG_OK);
    CHECK(exec_image_check(&img, len, 0x10001000, 1) == EXEC_IMG_EALIGN);      /* not a 64 KiB step */
    nwrote = 0;
    CHECK(elf_relocate(file, len, &img, 0x10000000, record, 0) == ELF_OK);
    CHECK(nwrote == 3);
    for (int i = 0; i < 3; i++)
        CHECK(wrote[i].va == 0x10002000 + 8 * (uint64_t)i && wrote[i].v == 0x10001000 + 0x10 * (uint64_t)i);
    nwrote = 0; fail_at = 1;
    CHECK(elf_relocate(file, len, &img, 0x10000000, record, 0) == -77);         /* a write error stops it */
    CHECK(nwrote == 1);
    fail_at = -1;
    /* No relocations at all, and an ET_EXEC: nothing to do. */
    len = pie_build(0);
    CHECK(elf_load(file, len, &img) == ELF_OK);
    nwrote = 0; CHECK(elf_relocate(file, len, &img, 0x10000, record, 0) == ELF_OK && nwrote == 0);
    len = good_build(); CHECK(elf_load(file, len, &img) == ELF_OK);
    nwrote = 0; CHECK(elf_relocate(file, len, &img, 0, record, 0) == ELF_OK && nwrote == 0);
    /* A relocation into bss (past the file bytes, inside memsz) is fine;
     * one that ends past the segment, or misaligned, or elsewhere is not. */
    CHECK(pie_with(1, 0x1400, 0x2ff8 + 0x2000) == ELF_OK);   /* 0x4ff8: last slot of data's memory */
    CHECK(pie_with(1, 0x1400, 0x5000) == ELF_ERELOC);        /* just past it */
    CHECK(pie_with(1, 0x1400, 0x4ffc) == ELF_ERELOC);        /* misaligned and crossing the end */
    CHECK(pie_with(1, 0x1400, 0x2004) == ELF_ERELOC);        /* misaligned */
    CHECK(pie_with(1, 0x1400, 0x1800) == ELF_ERELOC);        /* between segments */
    CHECK(pie_with(1, 0x1400, ~0ull - 3) == ELF_ERELOC);     /* wraps */
    CHECK(pie_with(1, 0x1400, 0x1008) == ELF_OK);            /* a text relocation: the kernel applies it */
    CHECK(pie_with(1, 0x1408, 257) == ELF_ERELOC);           /* R_AARCH64_ABS64 */
    CHECK(pie_with(1, 0x1408, R_RELATIVE | 1ull << 32) == ELF_ERELOC);   /* with a symbol */
    CHECK(pie_with(1, 0x1408, 0) == ELF_ERELOC);             /* R_AARCH64_NONE */
    /* The dynamic section's rules. */
    CHECK(pie_with(1, 0x2080 + 24, 25) == ELF_ERELOC);       /* RELASZ not a multiple of 24 */
    CHECK(pie_with(1, 0x2080 + 40, 16) == ELF_ERELOC);       /* RELAENT 16 */
    CHECK(pie_with(1, 0x2080 + 8, 0x1800) == ELF_ERELOC);    /* table outside the file bytes of a segment */
    CHECK(pie_with(1, 0x2080 + 8, 0x17f0) == ELF_ERELOC);    /* runs off text's file bytes */
    CHECK(pie_with(1, 0x2080 + 8, 0x2000) == ELF_ERELOC);    /* found in data's file bytes; its zero entry refused */
    CHECK(pie_with(1, 0x2080 + 24, 24 * 200) == ELF_ERELOC); /* too long for its segment */
    CHECK(pie_with(1, 0x2080 + 32, DT_NEEDED) == ELF_EDYN);
    CHECK(pie_with(1, 0x2080 + 32, DT_JMPREL) == ELF_EDYN);  /* PLT relocations (value 24, non-0) */
    CHECK(pie_with(1, 0x2080 + 32, DT_PLTRELSZ) == ELF_EDYN);
    CHECK(pie_with(1, 0x2080 + 32, DT_RELR) == ELF_EDYN);
    CHECK(pie_with(1, 0x2080 + 32, 0x6ffffff9) == ELF_OK);   /* DT_RELACOUNT: ignored */
    CHECK(pie_with(1, 0x2080, DT_RELASZ) == ELF_ERELOC);     /* two RELASZ, no RELA */
    CHECK(pie_with(0, 0x2080 + 16, 0) == ELF_ERELOC);        /* RELA without RELASZ */
    /* The dynamic segment itself. */
    CHECK(pie_with(1, 64 + 3 * 56 + 32, 0x38) == ELF_ERELOC);    /* size not a multiple of 16 */
    CHECK(pie_with(1, 64 + 3 * 56 + 8, FILE_SIZE - 0x20) == ELF_ERELOC);   /* off the file */
    len = pie_build(1); put32(file + 64 + 2 * 56, 2); put64(file + 64 + 2 * 56 + 8, 0x2080);
    put64(file + 64 + 2 * 56 + 32, 0x40);
    CHECK(elf_load(file, len, &img) == ELF_ERELOC);              /* two PT_DYNAMIC */
    len = pie_build(1); put32(file + 64 + 2 * 56, PT_INTERP);
    CHECK(elf_load(file, len, &img) == ELF_EDYN);                /* an interpreter */
    /* A PIE may start at 0 (the kernel slides it); an ET_EXEC may not. */
    len = pie_build(0); put64(file + 64 + 16, 0); put64(file + 64 + 8, 0); put64(file + 24, 0x10);
    CHECK(elf_load(file, len, &img) == ELF_OK);
    put16(file + 16, 2); CHECK(elf_load(file, len, &img) == ELF_ESEG);
    /* p_align: a power of two, at most 1 GiB; the biggest one wins. */
    CHECK(pie_with(1, 64 + 48, 0x200000) == ELF_OK);
    len = pie_build(1); put64(file + 64 + 48, 0x200000);
    CHECK(elf_load(file, len, &img) == ELF_OK && img.align == 0x200000);
    CHECK(pie_with(1, 64 + 48, 0x30000) == ELF_ESEG);
    CHECK(pie_with(1, 64 + 48, 1ull << 31) == ELF_ESEG);
    CHECK(pie_with(1, 64 + 48, 0x1000) == ELF_OK);              /* smaller: the default stays */
}

/* exec_image_check: the kernel's own rules for any format's image. */
static struct exec_image ci;
static void ci_reset(void) {
    memset(&ci, 0, sizeof ci);
    ci.entry = 0x400010;
    ci.nseg = 2;
    ci.seg[0] = (struct exec_seg){ 0x400000, 0x1000, 0, 0x100, SEG_R | SEG_X, 0 };
    ci.seg[1] = (struct exec_seg){ 0x401000, 0x2000, 0x100, 0x10, SEG_R | SEG_W, SEG_R | SEG_W };
    memcpy(ci.personality, "c2o", 4);
}
#define CI(change, want, ...) do { ci_reset(); change; CHECK(exec_image_check(&ci, 0x1000, __VA_ARGS__) == (want)); } while (0)
static void test_check(void) {
    CI((void)0, EXEC_IMG_OK, 0, 1);
    CHECK(exec_image_check(0, 0, 0, 1) == EXEC_IMG_ENSEG);
    CI(ci.nseg = 0, EXEC_IMG_ENSEG, 0, 1);
    CI(ci.nseg = EXEC_MAX_SEGS + 1, EXEC_IMG_ENSEG, 0, 1);
    CI(ci.nseg = -1, EXEC_IMG_ENSEG, 0, 1);
    CI(memset(ci.personality, 'a', sizeof ci.personality), EXEC_IMG_ENAME, 0, 1);
    CI(ci.personality[0] = 0, EXEC_IMG_OK, 0, 1);              /* an interpreter needs none */
    CI(ci.flags = 2, EXEC_IMG_EWX, 0, 1);
    CI((void)0, EXEC_IMG_EALIGN, 0x10000, 1);                  /* a fixed image can't slide */
    CI(ci.flags = IMG_RELOC, EXEC_IMG_OK, 0x10000, 1);
    CI(ci.flags = IMG_RELOC, EXEC_IMG_EALIGN, 0x1000, 1);
    CI((ci.flags = IMG_RELOC, ci.align = 0x1000), EXEC_IMG_OK, 0x1000, 1);
    CI((ci.flags = IMG_RELOC, ci.align = 0x800), EXEC_IMG_EALIGN, 0, 1);
    CI((ci.flags = IMG_RELOC, ci.align = 0x3000), EXEC_IMG_EALIGN, 0, 1);
    CI((ci.flags = IMG_RELOC), EXEC_IMG_ERANGE, USER_IMAGE_TOP - 0x400000, 1);
    CI((ci.flags = IMG_RELOC), EXEC_IMG_ERANGE, 0 - 0x400000ull, 1);    /* slides under 0: wraps */
    CI(ci.stack_size = EXEC_STACK_MAX + 1, EXEC_IMG_EBIG, 0, 1);
    CI((ci.stack_size = 0x10000, ci.stack_commit = 0x20000), EXEC_IMG_EBIG, 0, 1);
    CI((ci.stack_size = 0, ci.stack_commit = 0x20000), EXEC_IMG_OK, 0, 1);
    CI(ci.stack_commit = EXEC_STACK_MAX + 1, EXEC_IMG_EBIG, 0, 1);
    CI(ci.seg[1].memsz = 0, EXEC_IMG_ERANGE, 0, 1);
    CI(ci.seg[1].filesz = 0x3000, EXEC_IMG_EFILE, 0, 1);
    CI(ci.seg[1].offset = 0xff8, EXEC_IMG_EFILE, 0, 1);
    CI(ci.seg[1].offset = ~0ull, EXEC_IMG_EFILE, 0, 1);
    CI(ci.seg[1].flags = SEG_R | SEG_W | SEG_X, EXEC_IMG_EWX, 0, 1);
    CI((ci.seg[1].flags = SEG_R | SEG_W | SEG_X, ci.seg[1].maxflags = 0), EXEC_IMG_EWX, 0, 1);   /* no maxflags */
    CI((ci.seg[0].flags = SEG_W | SEG_X), EXEC_IMG_EWX, 0, 1);
    CI(ci.seg[1].flags = 0, EXEC_IMG_EWX, 0, 1);
    CI(ci.seg[1].flags = 16 | SEG_R, EXEC_IMG_EWX, 0, 1);
    CI(ci.seg[1].maxflags = SEG_R, EXEC_IMG_EWX, 0, 1);       /* flags beyond maxflags */
    CI(ci.seg[1].maxflags = SEG_R | SEG_W | SEG_X, EXEC_IMG_OK, 0, 1);   /* RW now, RX later: fine */
    CI(ci.seg[1].maxflags = 32, EXEC_IMG_EWX, 0, 1);
    CI(ci.seg[0].vaddr = USER_MIN - 0x1000, EXEC_IMG_ERANGE, 0, 1);
    CI(ci.seg[1].vaddr = USER_IMAGE_TOP - 0x1000, EXEC_IMG_ERANGE, 0, 1);
    CI(ci.seg[1].memsz = ~0ull - 0x1000, EXEC_IMG_ERANGE, 0, 1);
    CI(ci.seg[1].vaddr = 0x400800, EXEC_IMG_EOVERLAP, 0, 1);
    CI(ci.seg[1].memsz = USER_IMAGE_MAX, EXEC_IMG_EBIG, 0, 1);
    CI(ci.seg[1].memsz = USER_IMAGE_MAX - 0x1000, EXEC_IMG_OK, 0, 1);
    CI(ci.entry = 0x401000, EXEC_IMG_EENTRY, 0, 1);
    CI(ci.entry = 0x401000, EXEC_IMG_OK, 0, 0);                /* an interpreter starts it */
    CI(ci.entry = 0x400012, EXEC_IMG_EENTRY, 0, 0);            /* still 4-aligned */
    /* Reservations: from 0, no access, no file bytes, outside the cap. */
    ci_reset(); ci.nseg = 3; ci.seg[2] = (struct exec_seg){ 0, 0x401000, 0, 0, SEG_RESERVE, 0 };
    CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_EOVERLAP);   /* covers the text */
    ci.seg[2].memsz = 0x400000;
    CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_OK);
    ci.seg[1].memsz = USER_IMAGE_MAX - 0x1000;
    CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_OK);         /* not counted */
    ci.seg[2].flags = SEG_RESERVE | SEG_R; CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_EWX);
    ci.seg[2].flags = SEG_RESERVE; ci.seg[2].filesz = 1; CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_EWX);
    ci.seg[2].filesz = 0; ci.seg[2].maxflags = SEG_R; CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_EWX);
    ci.seg[2].maxflags = 0; ci.entry = 0x10;
    CHECK(exec_image_check(&ci, 0x1000, 0, 1) == EXEC_IMG_EENTRY);      /* never in a reservation */
    /* Only reservations: nothing to run. */
    ci_reset(); ci.nseg = 1; ci.seg[0] = (struct exec_seg){ 0, 0x10000, 0, 0, SEG_RESERVE, 0 };
    CHECK(exec_image_check(&ci, 0x1000, 0, 0) == EXEC_IMG_ENSEG);
    /* The span. */
    uint64_t lo, hi;
    ci_reset(); ci.seg[1].vaddr = 0x401800;
    CHECK(exec_image_span(&ci, &lo, &hi) == 0 && lo == 0x400000 && hi == 0x404000);
    CHECK(exec_image_span(0, &lo, &hi) == -1);
}

/* ---- registries ---- */
static size_t last_probe_len;
static int probe_mz(const void *h, size_t n) { last_probe_len = n; return n >= 2 && !memcmp(h, "MZ", 2); }
static int probe_any(const void *h, size_t n) { (void)h; (void)n; return 1; }
static int load_none(const void *f, size_t n, struct exec_image *i) { (void)f; (void)n; (void)i; return -1; }

static void test_binfmt(void) {
    static const struct binfmt mz = { "pe", probe_mz, load_none, 0 }, any = { "any", probe_any, load_none, 0 },
                               any2 = { "any2", probe_any, load_none, 0 }, noprobe = { "x", 0, load_none, 0 };
    binfmt_reset();
    size_t len = good_build();
    CHECK(binfmt_find(file, len) == 0);
    CHECK(binfmt_register(&elf_binfmt) == 0);
    CHECK(binfmt_register(&elf_binfmt) == -1);      /* twice */
    CHECK(binfmt_register(&noprobe) == -1);
    CHECK(binfmt_register(0) == -1);
    CHECK(binfmt_register(&mz) == 0);
    CHECK(binfmt_find(file, len) == &elf_binfmt);
    uint8_t big[1000] = "MZ";
    CHECK(binfmt_find(big, sizeof big) == &mz);
    CHECK(last_probe_len == BINFMT_PROBE_BYTES);    /* probes see only the head */
    CHECK(binfmt_find("XX", 2) == 0);
    CHECK(binfmt_find(0, 0) == 0);
    CHECK(binfmt_register(&any) == 0);
    CHECK(binfmt_register(&any2) == 0);
    CHECK(binfmt_find("XX", 2) == &any);            /* first registered wins */
    CHECK(binfmt_find(file, len) == &elf_binfmt);
    static struct binfmt fill[BINFMT_MAX];
    int added = 0;
    for (int i = 0; i < BINFMT_MAX; i++) {
        fill[i] = (struct binfmt){ "fill", probe_any, load_none, 0 };
        if (binfmt_register(&fill[i]) == 0) added++;
    }
    CHECK(added == BINFMT_MAX - 4);                 /* the table holds BINFMT_MAX */
    binfmt_reset();
}

static void disp(struct trap_frame *f) { (void)f; }
static long map_err(long e) { return -e; }
static int fault_hook(struct process *p, struct trap_frame *f, const struct pers_fault *i) {
    (void)p; (void)f; (void)i;
    return 0;
}
static int sig_hook(struct process *p, struct trap_frame *f, const struct pers_signal *d) {
    (void)p; (void)f; (void)d;
    return 0;
}
static void test_personalities(void) {
    static const struct personality a = { "c2o", 0xC2, 8, disp, 0 }, b = { "test", 0x7E, 16, disp, 0 },
        same_gate = { "other", 0xC2, 8, disp, 0 }, same_name = { "c2o", 0x10, 8, disp, 0 },
        bad_reg = { "r", 0x11, 31, disp, 0 }, no_disp = { "n", 0x12, 8, 0, 0 }, no_name = { 0, 0x13, 8, disp, 0 };
    personality_reset();
    CHECK(personality_find("c2o") == 0);
    CHECK(personality_register(&a) == 0);
    CHECK(personality_register(&b) == 0);
    CHECK(personality_register(&a) == -1);
    CHECK(personality_register(&same_gate) == -1);
    CHECK(personality_register(&same_name) == -1);
    CHECK(personality_register(&bad_reg) == -1);
    CHECK(personality_register(&no_disp) == -1);
    CHECK(personality_register(&no_name) == -1);
    CHECK(personality_register(0) == -1);
    CHECK(personality_find("c2o") == &a);
    CHECK(personality_find("test") == &b);
    CHECK(personality_find("") == 0);
    CHECK(personality_find(0) == 0);
    CHECK(personality_find("c2") == 0);
    CHECK(personality_find("c2oo") == 0);
    static struct personality fill[PERSONALITY_MAX];
    int added = 0;
    static char names[PERSONALITY_MAX][4];
    for (int i = 0; i < PERSONALITY_MAX; i++) {
        names[i][0] = 'p'; names[i][1] = (char)('a' + i);
        fill[i] = (struct personality){ names[i], (uint16_t)(0x20 + i), 8, disp, 0 };
        if (personality_register(&fill[i]) == 0) added++;
    }
    CHECK(added == PERSONALITY_MAX - 2);
    personality_reset();
    /* K8: hooks of this version only, a known return convention, carry
     * needs an error map. */
    static const struct pers_ops ok = { PERS_OPS_VERSION, PERS_TPIDRRO_CPU, PERS_RET_NATIVE, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        carry = { PERS_OPS_VERSION, 0, PERS_RET_CARRY, 0, map_err, 0, 0, 0, 0, 0, 0, 0 },
        carry_nomap = { PERS_OPS_VERSION, 0, PERS_RET_CARRY, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        old = { PERS_OPS_VERSION + 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        badret = { PERS_OPS_VERSION, 0, 2, 0, map_err, 0, 0, 0, 0, 0, 0, 0 },
        badflag = { PERS_OPS_VERSION, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        resv = { PERS_OPS_VERSION, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 };
    static const struct personality h1 = { "h1", 0x30, 16, disp, &ok }, h2 = { "h2", 0x31, 16, disp, &carry },
        h3 = { "h3", 0x32, 16, disp, &carry_nomap }, h4 = { "h4", 0x33, 16, disp, &old },
        h5 = { "h5", 0x34, 16, disp, &badret }, h6 = { "h6", 0x35, 16, disp, &badflag },
        h7 = { "h7", 0x36, 16, disp, &resv };
    CHECK(personality_register(&h1) == 0);
    CHECK(personality_register(&h2) == 0);
    CHECK(personality_register(&h3) == -1);
    CHECK(personality_register(&h4) == -1);
    CHECK(personality_register(&h5) == -1);
    CHECK(personality_register(&h6) == -1);
    CHECK(personality_register(&h7) == -1);
    CHECK(personality_find("h2") == &h2 && personality_find("h3") == 0);
    personality_reset();
    /* K9: version 2 adds the fault and signal hooks; version 1 tables
     * (the M1 and W1 modules) are still taken, and only a version 2 table
     * is ever read past the K8 fields. Version 0 and 3 are refused. */
    static const struct pers_ops v1 = { 1, 0, PERS_RET_NATIVE, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        v2 = { 2, 0, PERS_RET_NATIVE, 0, 0, 0, 0, 0, 0, 0, fault_hook, sig_hook },
        v0 = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, v3 = { 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        v1_with = { 1, 0, PERS_RET_NATIVE, 0, 0, 0, 0, 0, 0, 0, fault_hook, sig_hook };
    static const struct personality k1 = { "k1", 0x40, 8, disp, &v1 }, k2 = { "k2", 0x41, 8, disp, &v2 },
        k0 = { "k0", 0x42, 8, disp, &v0 }, k3 = { "k3", 0x43, 8, disp, &v3 }, k4 = { "k4", 0x44, 8, disp, &v1_with },
        kn = { "kn", 0x45, 8, disp, 0 };
    CHECK(PERS_OPS_VERSION == 2);
    CHECK(personality_register(&k1) == 0 && personality_register(&k2) == 0 && personality_register(&k4) == 0);
    CHECK(personality_register(&k0) == -1 && personality_register(&k3) == -1);
    CHECK(pers_fault_hook(&k2) == fault_hook && pers_signal_hook(&k2) == sig_hook);
    CHECK(pers_fault_hook(&k1) == 0 && pers_signal_hook(&k1) == 0);
    CHECK(pers_fault_hook(&k4) == 0 && pers_signal_hook(&k4) == 0);   /* fields past a v1 table are never read */
    CHECK(pers_fault_hook(&kn) == 0 && pers_signal_hook(&kn) == 0);
    personality_reset();
}

/* ---- fuzzing: no input may crash the parser, and anything it accepts
 * must obey the rules the process code relies on ---- */
static uint64_t rng = 0x2545f4914f6cdd1dull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static int accepted;
static void fuzz_one(const uint8_t *src, size_t len) {
    size_t n = len;
    if (rnd() % 4 == 0) n = rnd() % (len + 1);
    uint8_t *buf = malloc(n ? n : 1);   /* exact size: ASan catches over-reads */
    memcpy(buf, src, n);
    int flips = 1 + (int)(rnd() % 8);
    for (int i = 0; i < flips && n; i++) {
        size_t at = rnd() % 4 == 0 ? rnd() % (n < 0x240 ? n : 0x240) : rnd() % n;   /* favour headers */
        switch (rnd() % 3) {
        case 0: buf[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
        case 1: buf[at] = (uint8_t)rnd(); break;
        default: buf[at] = (uint8_t)(rnd() % 2 ? 0xff : 0); break;
        }
    }
    (void)elf_probe(buf, n);
    struct exec_image img;
    if (elf_load(buf, n, &img) == ELF_OK) {
        accepted++;
        int ok = img.nseg >= 1 && img.nseg <= EXEC_MAX_SEGS, entry_ok = 0;
        for (int i = 0; i < img.nseg && ok; i++) {
            const struct exec_seg *s = &img.seg[i];
            ok = s->filesz <= s->memsz && s->memsz && s->offset + s->filesz >= s->offset &&
                 s->offset + s->filesz <= n && (s->vaddr >= USER_MIN || (img.flags & IMG_RELOC)) &&
                 s->vaddr + s->memsz > s->vaddr &&
                 s->vaddr + s->memsz <= USER_IMAGE_TOP && s->memsz <= USER_IMAGE_MAX &&
                 !((s->flags & SEG_W) && (s->flags & SEG_X));
            if ((s->flags & SEG_X) && img.entry >= s->vaddr && img.entry < s->vaddr + s->memsz) entry_ok = 1;
            for (int j = 0; j < i && ok; j++) {
                const struct exec_seg *t = &img.seg[j];
                uint64_t a0 = s->vaddr & ~0xfffull, a1 = (s->vaddr + s->memsz + 0xfff) & ~0xfffull;
                uint64_t b0 = t->vaddr & ~0xfffull, b1 = (t->vaddr + t->memsz + 0xfff) & ~0xfffull;
                ok = a1 <= b0 || b1 <= a0;
            }
        }
        ok = ok && entry_ok && memchr(img.personality, 0, sizeof img.personality);
        CHECK(ok);
        /* The kernel's own check agrees, at a slide that lifts a PIE over
         * USER_MIN; every relocation lands inside a segment. */
        uint64_t lo, hi, slide = 0;
        CHECK(exec_image_span(&img, &lo, &hi) == 0);
        if (img.flags & IMG_RELOC) {
            uint64_t a = img.align;
            slide = lo < USER_MIN ? (USER_MIN - lo + a - 1) & ~(a - 1) : 0;
        }
        if (hi + slide <= USER_IMAGE_TOP) CHECK(exec_image_check(&img, n, slide, 1) == EXEC_IMG_OK);
        nwrote = 0;
        CHECK(elf_relocate(buf, n, &img, slide, record, 0) == ELF_OK);
        for (int i = 0; i < nwrote && i < 64; i++) {
            int in = 0;
            for (int j = 0; j < img.nseg; j++)
                in |= wrote[i].va >= img.seg[j].vaddr + slide && wrote[i].va + 8 <= img.seg[j].vaddr + slide + img.seg[j].memsz;
            CHECK(in && !(wrote[i].va & 7));
        }
    }
    free(buf);
}

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    static uint8_t data[1 << 20];
    *len = fread(data, 1, sizeof data, fp);
    fclose(fp);
    return data;
}

int main(void) {
    test_good();
    test_probe();
    test_errors();
    test_notes();
    test_binfmt();
    test_personalities();
    test_pie();
    test_check();

    /* A real program built by our user Makefile rules. */
    size_t hlen = 0;
    uint8_t *hello = read_file(HELLO_ELF, &hlen);
    CHECK(hello != 0);
    if (hello) {
        struct exec_image img;
        CHECK(elf_probe(hello, hlen) == 1);
        CHECK(elf_load(hello, hlen, &img) == ELF_OK);
        CHECK_STR(img.personality, "c2o");
        int x = 0, w = 0;
        for (int i = 0; i < img.nseg; i++) {
            if (img.seg[i].flags & SEG_X) x++;
            if (img.seg[i].flags & SEG_W) w++;
        }
        CHECK(x == 1 && w <= 1);
    }

    size_t glen = good_build();
    static uint8_t good_copy[FILE_SIZE];
    memcpy(good_copy, file, glen);
    for (int i = 0; i < 100000; i++) fuzz_one(good_copy, glen);
    size_t plen = pie_build(4);
    static uint8_t pie_copy[FILE_SIZE];
    memcpy(pie_copy, file, plen);
    for (int i = 0; i < 100000; i++) fuzz_one(pie_copy, plen);
    if (hello)
        for (int i = 0; i < 100000; i++) fuzz_one(hello, hlen);
    printf("elf fuzz: 300000 inputs, %d accepted\n", accepted);
    CHECK(accepted > 1000);   /* the fuzzer reaches the accept path */
    CHECK_DONE("elf");
}
