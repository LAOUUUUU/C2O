/* The module loader (module.h): AArch64 ELF64 relocatable objects. Our own
 * code, written from the System V gABI (ELF header, section headers,
 * symbol tables, SHT_RELA, SHN_UNDEF/ABS/COMMON) and the Arm "ELF for the
 * Arm 64-bit Architecture" (AAELF64 2026Q3: relocation numbers, the
 * S + A - P formulas, Page(), which bits each one writes and its range
 * check, and when a call may go through a veneer). Like elf.c, every field
 * is read with explicit little-endian loads at offsets checked against the
 * file, and every size sum is checked for overflow. Nothing is allocated:
 * sections are placed by walking the section table again when needed. */
#include "module.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

#define EHDR 64
#define SHDR 64
#define SYM 24
#define RELA 24
#define MAX_SECTIONS 4096

#define ET_REL 1
#define EM_AARCH64 183
#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_STRTAB 3
#define SHT_RELA 4
#define SHT_NOTE 7
#define SHT_NOBITS 8
#define SHT_REL 9
#define SHF_WRITE 1u
#define SHF_ALLOC 2u
#define SHF_EXECINSTR 4u
#define SHF_TLS 0x400u
#define SHN_UNDEF 0
#define SHN_LORESERVE 0xff00
#define SHN_ABS 0xfff1
#define SHN_COMMON 0xfff2
#define STB_GLOBAL 1

/* AAELF64 relocation numbers. */
enum {
    R_NONE = 0, R_ABS64 = 257, R_ABS32 = 258, R_ABS16 = 259, R_PREL64 = 260, R_PREL32 = 261,
    R_PREL16 = 262, R_MOVW_UABS_G0 = 263, R_MOVW_UABS_G0_NC = 264, R_MOVW_UABS_G1 = 265,
    R_MOVW_UABS_G1_NC = 266, R_MOVW_UABS_G2 = 267, R_MOVW_UABS_G2_NC = 268, R_MOVW_UABS_G3 = 269,
    R_LD_PREL_LO19 = 273, R_ADR_PREL_LO21 = 274, R_ADR_PREL_PG_HI21 = 275,
    R_ADR_PREL_PG_HI21_NC = 276, R_ADD_ABS_LO12_NC = 277, R_LDST8_ABS_LO12_NC = 278,
    R_TSTBR14 = 279, R_CONDBR19 = 280, R_JUMP26 = 282, R_CALL26 = 283,
    R_LDST16_ABS_LO12_NC = 284, R_LDST32_ABS_LO12_NC = 285, R_LDST64_ABS_LO12_NC = 286,
    R_LDST128_ABS_LO12_NC = 299,
};

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/* [off, off+size) lies inside len bytes. */
static int in_file(uint64_t off, uint64_t size, size_t len) {
    return off <= len && size <= len - off;
}

struct sec {
    uint32_t type, link, info;
    uint64_t flags, off, size, align, entsize;
};

struct ctx {
    const uint8_t *f;
    size_t len;
    uint64_t shoff;
    unsigned shnum;
    unsigned symtab;          /* section index */
    const uint8_t *syms;
    uint64_t nsyms;
    const uint8_t *str;
    uint64_t strsize;
    struct mod_layout lay;
    uint64_t veneer_base;     /* offset of the first veneer in the text region */
    /* place() walks the section table; relocations mostly name the same
     * few sections in a row, so the last answer is kept. */
    unsigned cache_i;
    int cache_r;
    uint64_t cache_off;
};

static void sec_get(const struct ctx *c, unsigned i, struct sec *s) {
    const uint8_t *h = c->f + c->shoff + (uint64_t)i * SHDR;
    s->type = rd32(h + 4);
    s->flags = rd64(h + 8);
    s->off = rd64(h + 24);
    s->size = rd64(h + 32);
    s->link = rd32(h + 40);
    s->info = rd32(h + 44);
    s->align = rd64(h + 48);
    s->entsize = rd64(h + 56);
    if (s->align == 0) s->align = 1;
}

/* Loaded sections: allocated ones. Their region by permission. */
static int sec_region(const struct sec *s) {
    if (!(s->flags & SHF_ALLOC)) return -1;
    if (s->flags & SHF_EXECINSTR) return MOD_TEXT;
    if (s->flags & SHF_WRITE) return MOD_DATA;
    return MOD_RODATA;
}

static uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

/* Where loaded section i goes: regions are filled in section order, each
 * section at its own alignment. (Sizes were bounded when the layout was
 * made, so nothing here can overflow.) */
static int place(struct ctx *c, unsigned i, int *region, uint64_t *off) {
    if (i && i == c->cache_i) {
        *region = c->cache_r;
        *off = c->cache_off;
        return c->cache_r < 0 ? -1 : 0;
    }
    struct sec s;
    sec_get(c, i, &s);
    int r = sec_region(&s);
    *region = r;
    if (r < 0) {
        c->cache_i = i;
        c->cache_r = -1;
        c->cache_off = 0;
        return -1;
    }
    uint64_t at = 0;
    for (unsigned k = 1; k <= i; k++) {
        struct sec t;
        sec_get(c, k, &t);
        if (sec_region(&t) != r) continue;
        at = align_up(at, t.align);
        if (k == i) break;
        at += t.size;
    }
    *off = at;
    c->cache_i = i;
    c->cache_r = r;
    c->cache_off = at;
    return 0;
}

static int known_reloc(uint32_t type, unsigned *width) {
    switch (type) {
    case R_NONE: *width = 0; return 1;
    case R_ABS64: case R_PREL64: *width = 8; return 1;
    case R_ABS32: case R_PREL32: *width = 4; return 1;
    case R_ABS16: case R_PREL16: *width = 2; return 1;
    case R_MOVW_UABS_G0: case R_MOVW_UABS_G0_NC: case R_MOVW_UABS_G1: case R_MOVW_UABS_G1_NC:
    case R_MOVW_UABS_G2: case R_MOVW_UABS_G2_NC: case R_MOVW_UABS_G3: case R_LD_PREL_LO19:
    case R_ADR_PREL_LO21: case R_ADR_PREL_PG_HI21: case R_ADR_PREL_PG_HI21_NC: case R_ADD_ABS_LO12_NC:
    case R_LDST8_ABS_LO12_NC: case R_TSTBR14: case R_CONDBR19: case R_JUMP26: case R_CALL26:
    case R_LDST16_ABS_LO12_NC: case R_LDST32_ABS_LO12_NC: case R_LDST64_ABS_LO12_NC:
    case R_LDST128_ABS_LO12_NC:
        *width = 4;
        return 1;
    }
    return 0;
}

/* The name at off in the string table, or 0. parse() checked that the
 * table ends in a NUL, so every name inside it is terminated. */
static const char *str_at(const struct ctx *c, uint32_t off) {
    return off < c->strsize ? (const char *)c->str + off : 0;
}

/* Check everything that doesn't need the exports, and compute the layout. */
static int parse(struct ctx *c, const void *elf, size_t len) {
    memset(c, 0, sizeof *c);
    c->f = elf;
    c->len = len;
    const uint8_t *h = elf;
    if (len < EHDR) return MOD_ESHORT;
    if (h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F' || h[4] != 2 || h[5] != 1 || h[6] != 1 ||
        rd16(h + 16) != ET_REL || rd16(h + 18) != EM_AARCH64 || rd32(h + 20) != 1 || rd16(h + 58) != SHDR)
        return MOD_EFORMAT;
    c->shoff = rd64(h + 40);
    c->shnum = rd16(h + 60);
    if (c->shnum < 2 || c->shnum > MAX_SECTIONS) return MOD_EFORMAT;
    if (!in_file(c->shoff, (uint64_t)c->shnum * SHDR, len)) return MOD_ESHORT;

    /* Sections. */
    uint64_t size[MOD_NREGIONS] = { 0, 0, 0 }, align[MOD_NREGIONS] = { 1, 1, 1 };
    for (unsigned i = 1; i < c->shnum; i++) {
        struct sec s;
        sec_get(c, i, &s);
        if (s.type == SHT_REL) return MOD_ERELOC;   /* AArch64 objects use RELA */
        if (s.type == SHT_SYMTAB) {
            if (c->symtab) return MOD_ESYMBOL;
            c->symtab = i;
        }
        int r = sec_region(&s);
        if (r < 0) continue;
        if ((s.type != SHT_PROGBITS && s.type != SHT_NOBITS && s.type != SHT_NOTE) || (s.flags & SHF_TLS) ||
            ((s.flags & SHF_WRITE) && (s.flags & SHF_EXECINSTR)) || s.align > MOD_MAX_ALIGN ||
            (s.align & (s.align - 1)))
            return MOD_ESECTION;
        if (s.type != SHT_NOBITS && !in_file(s.off, s.size, len)) return MOD_ESHORT;
        if (s.size > MOD_MAX_SIZE) return MOD_ETOOBIG;
        size[r] = align_up(size[r], s.align) + s.size;
        if (size[r] > MOD_MAX_SIZE) return MOD_ETOOBIG;
        if (s.align > align[r]) align[r] = s.align;
    }

    /* The symbol table and its strings. */
    if (!c->symtab) return MOD_ESYMBOL;
    struct sec st, ss;
    sec_get(c, c->symtab, &st);
    if (st.entsize != SYM || st.size % SYM || st.size < SYM || !in_file(st.off, st.size, len) ||
        st.link == 0 || st.link >= c->shnum)
        return MOD_ESYMBOL;
    sec_get(c, st.link, &ss);
    if (ss.type != SHT_STRTAB || !in_file(ss.off, ss.size, len) || ss.size == 0 || c->f[ss.off + ss.size - 1])
        return MOD_ESYMBOL;
    c->syms = c->f + st.off;
    c->nsyms = st.size / SYM;
    c->str = c->f + ss.off;
    c->strsize = ss.size;

    int nundef = 0;
    for (uint64_t k = 1; k < c->nsyms; k++) {
        const uint8_t *y = c->syms + k * SYM;
        uint16_t shndx = rd16(y + 6);
        if (!str_at(c, rd32(y))) return MOD_ESYMBOL;
        if (shndx == SHN_UNDEF) { nundef++; continue; }
        if (shndx == SHN_COMMON) return MOD_ECOMMON;
        if (shndx == SHN_ABS) continue;
        if (shndx >= SHN_LORESERVE || shndx >= c->shnum) return MOD_ESYMBOL;
        struct sec s;
        sec_get(c, shndx, &s);
        if (sec_region(&s) >= 0 && rd64(y + 8) > s.size) return MOD_ESYMBOL;
    }

    /* Relocation sections. */
    for (unsigned i = 1; i < c->shnum; i++) {
        struct sec s, t;
        sec_get(c, i, &s);
        if (s.type != SHT_RELA) continue;
        if (s.info == 0 || s.info >= c->shnum) return MOD_ERELOC;
        sec_get(c, s.info, &t);
        if (sec_region(&t) < 0) continue;   /* debug information and the like: not loaded */
        if (s.entsize != RELA || s.size % RELA || !in_file(s.off, s.size, len) || s.link != c->symtab)
            return MOD_ERELOC;
        for (uint64_t k = 0; k < s.size / RELA; k++) {
            const uint8_t *e = c->f + s.off + k * RELA;
            uint64_t off = rd64(e), info = rd64(e + 8);
            unsigned width;
            if ((info >> 32) >= c->nsyms) return MOD_ESYMBOL;
            if (!known_reloc((uint32_t)info, &width)) return MOD_ERELOC;
            if (t.type == SHT_NOBITS || !in_file(off, width, t.size)) return MOD_ERELOC;
        }
    }

    /* Veneers for far calls: one slot per undefined symbol, after the text. */
    c->veneer_base = align_up(size[MOD_TEXT], 8);
    if (nundef) {
        size[MOD_TEXT] = c->veneer_base + (uint64_t)nundef * MOD_VENEER_SIZE;
        if (align[MOD_TEXT] < 8) align[MOD_TEXT] = 8;
    }
    if (size[MOD_TEXT] + size[MOD_RODATA] + size[MOD_DATA] > MOD_MAX_SIZE) return MOD_ETOOBIG;
    for (int r = 0; r < MOD_NREGIONS; r++) {
        c->lay.size[r] = size[r];
        c->lay.align[r] = align[r];
    }
    c->lay.nveneers = nundef;
    return MOD_OK;
}

int mod_layout(const void *elf, size_t len, struct mod_layout *out) {
    if (!elf || !out) return MOD_EARG;
    struct ctx c;
    int r = parse(&c, elf, len);
    if (r == MOD_OK) *out = c.lay;
    return r;
}

int mod_section_place(const void *elf, size_t len, int i, int *region, uint64_t *off) {
    if (!elf || !region || !off) return MOD_EARG;
    struct ctx c;
    int r = parse(&c, elf, len);
    if (r) return r;
    if (i <= 0 || (unsigned)i >= c.shnum) return MOD_EARG;
    *off = 0;
    place(&c, (unsigned)i, region, off);
    return MOD_OK;
}

static const struct ksym *find_export(const struct ksym *ex, int n, const char *name) {
    for (int i = 0; i < n; i++)
        if (ex[i].name && strcmp(ex[i].name, name) == 0) return &ex[i];
    return 0;
}

/* The value S of symbol k, and whether it is undefined (a kernel export). */
static int sym_value(struct ctx *c, const struct mod_mem *m, const struct ksym *ex, int nex,
                     uint64_t k, uint64_t *s, int *undef) {
    *undef = 0;
    *s = 0;
    if (k == 0) return MOD_OK;
    const uint8_t *y = c->syms + k * SYM;
    uint16_t shndx = rd16(y + 6);
    uint64_t value = rd64(y + 8);
    if (shndx == SHN_UNDEF) {
        const struct ksym *e = find_export(ex, nex, str_at(c, rd32(y)));
        if (!e) return MOD_EUNDEF;
        *s = e->addr;
        *undef = 1;
        return MOD_OK;
    }
    if (shndx == SHN_ABS) { *s = value; return MOD_OK; }
    int r;
    uint64_t off;
    if (place(c, shndx, &r, &off) < 0) return MOD_ESYMBOL;   /* in a section that isn't loaded */
    *s = m->run[r] + off + value;
    return MOD_OK;
}

/* Rank of undefined symbol k among the undefined symbols: its veneer. */
static uint64_t veneer_index(const struct ctx *c, uint64_t k) {
    uint64_t n = 0;
    for (uint64_t i = 1; i < k; i++)
        if (rd16(c->syms + i * SYM + 6) == SHN_UNDEF) n++;
    return n;
}

static int fits_signed(int64_t x, int bits) {
    return x >= -((int64_t)1 << (bits - 1)) && x < ((int64_t)1 << (bits - 1));
}

static uint32_t patch(uint32_t insn, uint32_t mask, uint32_t val) { return (insn & ~mask) | (val & mask); }

/* ADR/ADRP: the low 2 bits go to immlo [30:29], the next 19 to immhi
 * [23:5]. Each piece is masked before it is shifted, so a negative value's
 * sign bits can't spill into the other field. */
static uint32_t adr_imm(int64_t x) {
    return (uint32_t)(x & 3) << 29 | (uint32_t)((x >> 2) & 0x7ffff) << 5;
}

static int apply(struct ctx *c, const struct mod_mem *m, const struct ksym *ex, int nex,
                 int region, uint8_t *place_w, uint64_t p, uint32_t type, uint64_t symk, int64_t addend) {
    uint64_t s;
    int undef;
    int e = sym_value(c, m, ex, nex, symk, &s, &undef);
    if (e) return e;
    uint64_t sa = s + (uint64_t)addend;
    int64_t x;
    /* The instruction word is read only by the 4-byte relocations below:
     * a 2-byte field may end its region (the review's over-read). */
#define INSN rd32(place_w)
    switch (type) {
    case R_NONE:
        return MOD_OK;
    case R_ABS64: wr64(place_w, sa); return MOD_OK;
    case R_PREL64: wr64(place_w, sa - p); return MOD_OK;
    case R_ABS32:
        x = (int64_t)sa;
        if (x < -((int64_t)1 << 31) || x >= ((int64_t)1 << 32)) return MOD_ERANGE;
        wr32(place_w, (uint32_t)sa);
        return MOD_OK;
    case R_ABS16:
        x = (int64_t)sa;
        if (x < -((int64_t)1 << 15) || x >= ((int64_t)1 << 16)) return MOD_ERANGE;
        wr16(place_w, (uint16_t)sa);
        return MOD_OK;
    case R_PREL32:
        x = (int64_t)(sa - p);
        if (!fits_signed(x, 32)) return MOD_ERANGE;
        wr32(place_w, (uint32_t)x);
        return MOD_OK;
    case R_PREL16:
        x = (int64_t)(sa - p);
        if (!fits_signed(x, 16)) return MOD_ERANGE;
        wr16(place_w, (uint16_t)x);
        return MOD_OK;
    case R_MOVW_UABS_G0: case R_MOVW_UABS_G0_NC: case R_MOVW_UABS_G1: case R_MOVW_UABS_G1_NC:
    case R_MOVW_UABS_G2: case R_MOVW_UABS_G2_NC: case R_MOVW_UABS_G3: {
        static const uint8_t shift[7] = { 0, 0, 16, 16, 32, 32, 48 };
        unsigned g = type - R_MOVW_UABS_G0;
        unsigned sh = shift[g];
        int checked = (g == 0 || g == 2 || g == 4);   /* G0, G1, G2; G3 has no check */
        if (checked && (sa >> (sh + 16)) != 0) return MOD_ERANGE;
        wr32(place_w, patch(INSN, 0xffffu << 5, (uint32_t)((sa >> sh) & 0xffff) << 5));
        return MOD_OK;
    }
    case R_LD_PREL_LO19: case R_CONDBR19:
        x = (int64_t)(sa - p);
        if (!fits_signed(x, 21) || (x & 3)) return MOD_ERANGE;
        wr32(place_w, patch(INSN, 0x7ffffu << 5, (uint32_t)((x >> 2) & 0x7ffff) << 5));
        return MOD_OK;
    case R_TSTBR14:
        x = (int64_t)(sa - p);
        if (!fits_signed(x, 16) || (x & 3)) return MOD_ERANGE;
        wr32(place_w, patch(INSN, 0x3fffu << 5, (uint32_t)((x >> 2) & 0x3fff) << 5));
        return MOD_OK;
    case R_ADR_PREL_LO21:
        x = (int64_t)(sa - p);
        if (!fits_signed(x, 21)) return MOD_ERANGE;
        wr32(place_w, patch(INSN, 3u << 29 | 0x7ffffu << 5, adr_imm(x)));
        return MOD_OK;
    case R_ADR_PREL_PG_HI21: case R_ADR_PREL_PG_HI21_NC:
        x = (int64_t)((sa & ~0xfffull) - (p & ~0xfffull));
        if (type == R_ADR_PREL_PG_HI21 && !fits_signed(x, 33)) return MOD_ERANGE;
        x >>= 12;
        wr32(place_w, patch(INSN, 3u << 29 | 0x7ffffu << 5, adr_imm(x)));
        return MOD_OK;
    case R_ADD_ABS_LO12_NC: case R_LDST8_ABS_LO12_NC: case R_LDST16_ABS_LO12_NC:
    case R_LDST32_ABS_LO12_NC: case R_LDST64_ABS_LO12_NC: case R_LDST128_ABS_LO12_NC: {
        unsigned scale = type == R_LDST16_ABS_LO12_NC ? 1 : type == R_LDST32_ABS_LO12_NC ? 2 :
                         type == R_LDST64_ABS_LO12_NC ? 3 : type == R_LDST128_ABS_LO12_NC ? 4 : 0;
        uint64_t lo = sa & 0xfff;
        if (lo & ((1u << scale) - 1)) return MOD_ERANGE;   /* the access can't encode it */
        wr32(place_w, patch(INSN, 0xfffu << 10, (uint32_t)(lo >> scale) << 10));
        return MOD_OK;
    }
    case R_JUMP26: case R_CALL26:
        x = (int64_t)(sa - p);
        if (!fits_signed(x, 28) && undef) {
            /* Out of reach: go through this symbol's veneer, which loads
             * the full address into x16 (the AAPCS64 scratch register for
             * exactly this) and branches. */
            uint64_t vo = c->veneer_base + veneer_index(c, symk) * MOD_VENEER_SIZE;
            uint8_t *v = m->write[MOD_TEXT] + vo;
            /* One slot per import: a second far call with another addend
             * would need its own, so it is refused, never overwritten. */
            if (rd32(v) == 0x58000050u && rd64(v + 8) != sa) return MOD_ERELOC;
            wr32(v, 0x58000050u);       /* ldr x16, #8 */
            wr32(v + 4, 0xd61f0200u);   /* br x16 */
            wr64(v + 8, sa);
            x = (int64_t)(m->run[MOD_TEXT] + vo - p);
        }
        (void)region;
        if (!fits_signed(x, 28) || (x & 3)) return MOD_ERANGE;
        wr32(place_w, patch(INSN, 0x3ffffffu, (uint32_t)((x >> 2) & 0x3ffffff)));
        return MOD_OK;
    }
#undef INSN
    return MOD_ERELOC;
}

/* Find and check the c2o_module descriptor. */
static int descriptor(struct ctx *c, const struct mod_mem *m, struct mod_linked *out) {
    int found = 0;
    for (uint64_t k = 1; k < c->nsyms; k++) {
        const uint8_t *y = c->syms + k * SYM;
        if (strcmp(str_at(c, rd32(y)), MODULE_DESC_SYMBOL) != 0) continue;
        if (found++) return MOD_EDESC;   /* two of them */
        uint16_t shndx = rd16(y + 6);
        if (y[4] >> 4 != STB_GLOBAL || shndx == SHN_UNDEF || shndx >= SHN_LORESERVE || rd64(y + 16) != MODULE_DESC_SIZE)
            return MOD_EDESC;
        struct sec s;
        sec_get(c, shndx, &s);
        int r;
        uint64_t off, value = rd64(y + 8);
        if (s.type == SHT_NOBITS || place(c, shndx, &r, &off) < 0 || r == MOD_TEXT ||
            value > s.size || MODULE_DESC_SIZE > s.size - value)
            return MOD_EDESC;
        out->desc_region = r;
        out->desc_off = off + value;
    }
    if (!found) return MOD_EDESC;
    const uint8_t *d = m->write[out->desc_region] + out->desc_off;
    if (rd32(d) != MODULE_MAGIC || rd32(d + 4) != MODULE_API_VERSION) return MOD_EDESC;
    int n = 0;
    while (n < MODULE_NAME_MAX && d[8 + n]) n++;
    if (n == 0 || n == MODULE_NAME_MAX) return MOD_EDESC;
    memset(out->name, 0, sizeof out->name);
    memcpy(out->name, d + 8, (size_t)n);
    out->init = rd64(d + 40);
    out->exit = rd64(d + 48);
    /* Both must point into the module's own code (not the veneers). */
    uint64_t lo = m->run[MOD_TEXT], hi = lo + (c->lay.nveneers ? c->veneer_base : c->lay.size[MOD_TEXT]);
    if (out->init < lo || out->init >= hi || (out->init & 3) || out->exit < lo || out->exit >= hi || (out->exit & 3))
        return MOD_EDESC;
    return MOD_OK;
}

int mod_link(const void *elf, size_t len, const struct mod_layout *lay, const struct mod_mem *mem,
             const struct ksym *exports, int nexports, struct mod_linked *out) {
    if (!elf || !lay || !mem || !out || nexports < 0 || (nexports && !exports)) return MOD_EARG;
    struct ctx c;
    int e = parse(&c, elf, len);
    if (e) return e;
    for (int r = 0; r < MOD_NREGIONS; r++) {
        if (lay->size[r] != c.lay.size[r] || lay->align[r] != c.lay.align[r]) return MOD_EARG;
        if ((c.lay.size[r] && !mem->write[r]) || (mem->run[r] & (c.lay.align[r] - 1))) return MOD_EARG;
    }
    if (lay->nveneers != c.lay.nveneers) return MOD_EARG;

    /* Every import must be a kernel export, used or not. This is a link-time
     * policy (the module API is the export table), not a sandbox: a module
     * runs native code with kernel rights, and its signature is the guard. */
    for (uint64_t k = 1; k < c.nsyms; k++)
        if (rd16(c.syms + k * SYM + 6) == SHN_UNDEF && !find_export(exports, nexports, str_at(&c, rd32(c.syms + k * SYM))))
            return MOD_EUNDEF;

    /* Copy the sections; everything else (gaps, .bss, veneers) is zero. */
    for (int r = 0; r < MOD_NREGIONS; r++)
        if (c.lay.size[r]) memset(mem->write[r], 0, (size_t)c.lay.size[r]);
    for (unsigned i = 1; i < c.shnum; i++) {
        struct sec s;
        int r;
        uint64_t off;
        sec_get(&c, i, &s);
        if (place(&c, i, &r, &off) < 0 || s.type == SHT_NOBITS || !s.size) continue;
        memcpy(mem->write[r] + off, c.f + s.off, (size_t)s.size);
    }

    /* Relocate. */
    for (unsigned i = 1; i < c.shnum; i++) {
        struct sec s;
        sec_get(&c, i, &s);
        if (s.type != SHT_RELA) continue;
        int r;
        uint64_t toff;
        if (place(&c, s.info, &r, &toff) < 0) continue;   /* not loaded */
        for (uint64_t k = 0; k < s.size / RELA; k++) {
            const uint8_t *rel = c.f + s.off + k * RELA;
            uint64_t off = rd64(rel), info = rd64(rel + 8);
            int64_t addend = (int64_t)rd64(rel + 16);
            if ((uint32_t)info == R_NONE) continue;   /* nothing to patch, nothing to read */
            e = apply(&c, mem, exports, nexports, r, mem->write[r] + toff + off, mem->run[r] + toff + off,
                      (uint32_t)info, info >> 32, addend);
            if (e) return e;
        }
    }
    return descriptor(&c, mem, out);
}
