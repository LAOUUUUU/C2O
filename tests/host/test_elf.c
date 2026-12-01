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
    good_build(); put16(file + 16, 3); CHECK(elf_load(file, len, &img) == ELF_ETYPE);     /* ET_DYN */
    good_build(); put16(file + 16, 1); CHECK(elf_load(file, len, &img) == ELF_ETYPE);     /* ET_REL */
    good_build(); put16(file + 54, 32); CHECK(elf_load(file, len, &img) == ELF_EPHDR);
    good_build(); put16(file + 56, 0); CHECK(elf_load(file, len, &img) == ELF_EPHDR);
    good_build(); put16(file + 56, 17); CHECK(elf_load(file, len, &img) == ELF_EPHDR);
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
        struct ph many[9];
        for (int i = 0; i < 9; i++)
            many[i] = (struct ph){ PT_LOAD, PF_R, 0x1000, 0x400000 + 0x1000 * (uint64_t)i, 0x10, 0x10 };
        many[0].flags = PF_R | PF_X;
        len = build(many, 9, 0x400000);
        CHECK(elf_load(file, len, &img) == ELF_ENOSEG);
        len = build(many, 8, 0x400000);
        CHECK(elf_load(file, len, &img) == ELF_OK && img.nseg == 8);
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

/* ---- registries ---- */
static size_t last_probe_len;
static int probe_mz(const void *h, size_t n) { last_probe_len = n; return n >= 2 && !memcmp(h, "MZ", 2); }
static int probe_any(const void *h, size_t n) { (void)h; (void)n; return 1; }
static int load_none(const void *f, size_t n, struct exec_image *i) { (void)f; (void)n; (void)i; return -1; }

static void test_binfmt(void) {
    static const struct binfmt mz = { "pe", probe_mz, load_none }, any = { "any", probe_any, load_none },
                               any2 = { "any2", probe_any, load_none }, noprobe = { "x", 0, load_none };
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
        fill[i] = (struct binfmt){ "fill", probe_any, load_none };
        if (binfmt_register(&fill[i]) == 0) added++;
    }
    CHECK(added == BINFMT_MAX - 4);                 /* the table holds BINFMT_MAX */
    binfmt_reset();
}

static void disp(struct trap_frame *f) { (void)f; }
static void test_personalities(void) {
    static const struct personality a = { "c2o", 0xC2, 8, disp }, b = { "test", 0x7E, 16, disp },
        same_gate = { "other", 0xC2, 8, disp }, same_name = { "c2o", 0x10, 8, disp },
        bad_reg = { "r", 0x11, 31, disp }, no_disp = { "n", 0x12, 8, 0 }, no_name = { 0, 0x13, 8, disp };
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
        fill[i] = (struct personality){ names[i], (uint16_t)(0x20 + i), 8, disp };
        if (personality_register(&fill[i]) == 0) added++;
    }
    CHECK(added == PERSONALITY_MAX - 2);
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
                 s->offset + s->filesz <= n && s->vaddr >= USER_MIN && s->vaddr + s->memsz > s->vaddr &&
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
    for (int i = 0; i < 150000; i++) fuzz_one(good_copy, glen);
    if (hello)
        for (int i = 0; i < 150000; i++) fuzz_one(hello, hlen);
    printf("elf fuzz: 300000 inputs, %d accepted\n", accepted);
    CHECK(accepted > 1000);   /* the fuzzer reaches the accept path */
    CHECK_DONE("elf");
}
