/* Host tests for the module loader (kernel/module/modload.c) on hand-built
 * relocatable objects: layout, copying, the descriptor, every relocation
 * type with its instruction encoding and both edges of its range (values
 * computed here from the AArch64 ELF spec's formulas), veneers for far
 * calls, everything the loader must refuse, and a mutation fuzzer under
 * ASan/UBSan. Real clang-built modules are checked byte for byte against
 * ld.lld by tests/host/k7/lld_oracle.py. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "module.h"

/* ---- a small ET_REL writer ---- */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_STRTAB 3
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHT_REL 9
#define SHT_INIT_ARRAY 14
#define SHF_WRITE 1
#define SHF_ALLOC 2
#define SHF_EXECINSTR 4
#define SHF_TLS 0x400
#define STB_LOCAL 0
#define STB_GLOBAL 1
#define STT_NOTYPE 0
#define STT_OBJECT 1
#define STT_FUNC 2
#define STT_SECTION 3
#define SHN_UNDEF 0
#define SHN_ABS 0xfff1
#define SHN_COMMON 0xfff2

/* Section numbers in every test object. */
enum { S_NULL, S_TEXT, S_RODATA, S_DATA, S_BSS, S_SYMTAB, S_STRTAB, S_RELA_TEXT, S_RELA_DATA,
       S_DEBUG, S_RELA_DEBUG, S_SHSTRTAB, S_COUNT };

struct tsec { const char *name; uint32_t type; uint64_t flags, align, size; uint32_t link, info; uint64_t entsize; };
struct tsym { const char *name; uint8_t bind, type; uint16_t shndx; uint64_t value, size; };
struct trel { int sec; uint64_t off; uint32_t sym, type; int64_t addend; };

struct obj {
    struct tsec sec[S_COUNT];
    uint8_t text[256], rodata[64], data[128], debug[32];
    struct tsym sym[16];
    int nsym;
    struct trel rel[16];
    int nrel;
};

/* Symbols every object has. */
enum { Y_NULL, Y_TEXT, Y_DATA, Y_DESC, Y_INIT, Y_EXIT, Y_KPRINTF, Y_REG, Y_BASE_COUNT };
#define KPRINTF_ADDR 0xffff000040201000ull
#define REG_ADDR 0xffff000040202000ull
static const struct ksym exports[] = { { "kprintf", KPRINTF_ADDR }, { "register_thing", REG_ADDR },
                                       { "target", 0 } };   /* "target" is set per test */
static struct ksym ex[3];

static void obj_init(struct obj *o) {
    memset(o, 0, sizeof *o);
    o->sec[S_TEXT] = (struct tsec){ ".text", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 4, 64, 0, 0, 0 };
    o->sec[S_RODATA] = (struct tsec){ ".rodata", SHT_PROGBITS, SHF_ALLOC, 8, 16, 0, 0, 0 };
    o->sec[S_DATA] = (struct tsec){ ".data", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 8, 64, 0, 0, 0 };
    o->sec[S_BSS] = (struct tsec){ ".bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, 16, 100, 0, 0, 0 };
    o->sec[S_SYMTAB] = (struct tsec){ ".symtab", SHT_SYMTAB, 0, 8, 0, S_STRTAB, 0, 24 };
    o->sec[S_STRTAB] = (struct tsec){ ".strtab", SHT_STRTAB, 0, 1, 0, 0, 0, 0 };
    o->sec[S_RELA_TEXT] = (struct tsec){ ".rela.text", SHT_RELA, 0, 8, 0, S_SYMTAB, S_TEXT, 24 };
    o->sec[S_RELA_DATA] = (struct tsec){ ".rela.data", SHT_RELA, 0, 8, 0, S_SYMTAB, S_DATA, 24 };
    o->sec[S_DEBUG] = (struct tsec){ ".debug_info", SHT_PROGBITS, 0, 1, 32, 0, 0, 0 };
    o->sec[S_RELA_DEBUG] = (struct tsec){ ".rela.debug_info", SHT_RELA, 0, 8, 0, S_SYMTAB, S_DEBUG, 24 };
    o->sec[S_SHSTRTAB] = (struct tsec){ ".shstrtab", SHT_STRTAB, 0, 1, 0, 0, 0, 0 };
    for (int i = 0; i < 64; i += 4) put32(o->text + i, 0xd503201f);   /* nop */
    put32(o->text + 0, 0xd65f03c0);   /* mod_init: ret */
    put32(o->text + 4, 0xd65f03c0);   /* mod_exit: ret */
    o->sym[Y_NULL] = (struct tsym){ "", 0, 0, 0, 0, 0 };
    o->sym[Y_TEXT] = (struct tsym){ "", STB_LOCAL, STT_SECTION, S_TEXT, 0, 0 };
    o->sym[Y_DATA] = (struct tsym){ "", STB_LOCAL, STT_SECTION, S_DATA, 0, 0 };
    o->sym[Y_DESC] = (struct tsym){ "c2o_module", STB_GLOBAL, STT_OBJECT, S_DATA, 0, MODULE_DESC_SIZE };
    o->sym[Y_INIT] = (struct tsym){ "mod_init", STB_GLOBAL, STT_FUNC, S_TEXT, 0, 4 };
    o->sym[Y_EXIT] = (struct tsym){ "mod_exit", STB_GLOBAL, STT_FUNC, S_TEXT, 4, 4 };
    o->sym[Y_KPRINTF] = (struct tsym){ "kprintf", STB_GLOBAL, STT_NOTYPE, SHN_UNDEF, 0, 0 };
    o->sym[Y_REG] = (struct tsym){ "register_thing", STB_GLOBAL, STT_NOTYPE, SHN_UNDEF, 0, 0 };
    o->nsym = Y_BASE_COUNT;
    /* The descriptor at .data+0. */
    put32(o->data, MODULE_MAGIC);
    put32(o->data + 4, MODULE_API_VERSION);
    memcpy(o->data + 8, "testmod", 8);
    o->rel[0] = (struct trel){ S_DATA, 40, Y_INIT, 257, 0 };   /* ABS64 */
    o->rel[1] = (struct trel){ S_DATA, 48, Y_EXIT, 257, 0 };
    o->nrel = 2;
    memcpy(ex, exports, sizeof ex);
}

static int add_sym(struct obj *o, struct tsym s) { o->sym[o->nsym] = s; return o->nsym++; }
static void add_rel(struct obj *o, struct trel r) { o->rel[o->nrel++] = r; }

static uint8_t file[8192];

/* Lay the object out: header, section contents, section headers. */
static size_t build(struct obj *o) {
    memset(file, 0, sizeof file);
    size_t at = 64;
    uint64_t off[S_COUNT] = { 0 };
    char strtab[512] = "", shstr[512] = "";
    size_t strn = 1, shn = 1;
    uint32_t symname[16], secname[S_COUNT];
    for (int i = 0; i < o->nsym; i++) {
        size_t l = strlen(o->sym[i].name);
        if (!l) { symname[i] = 0; continue; }
        symname[i] = (uint32_t)strn;
        memcpy(strtab + strn, o->sym[i].name, l + 1);
        strn += l + 1;
    }
    for (int i = 1; i < S_COUNT; i++) {
        size_t l = strlen(o->sec[i].name);
        secname[i] = (uint32_t)shn;
        memcpy(shstr + shn, o->sec[i].name, l + 1);
        shn += l + 1;
    }
    for (int i = 1; i < S_COUNT; i++) {
        struct tsec *s = &o->sec[i];
        at = (at + 7) & ~(size_t)7;
        off[i] = at;
        switch (i) {
        case S_TEXT: memcpy(file + at, o->text, s->size <= sizeof o->text ? s->size : sizeof o->text); break;
        case S_RODATA: memcpy(file + at, o->rodata, s->size <= sizeof o->rodata ? s->size : sizeof o->rodata); break;
        case S_DATA: memcpy(file + at, o->data, s->size <= sizeof o->data ? s->size : sizeof o->data); break;
        case S_DEBUG: memcpy(file + at, o->debug, sizeof o->debug); break;
        case S_SYMTAB:
            s->size = 24ull * o->nsym;
            s->info = Y_DESC;   /* first non-local */
            for (int k = 0; k < o->nsym; k++) {
                uint8_t *e = file + at + 24 * k;
                put32(e, symname[k]);
                e[4] = (uint8_t)(o->sym[k].bind << 4 | o->sym[k].type);
                put16(e + 6, o->sym[k].shndx);
                put64(e + 8, o->sym[k].value);
                put64(e + 16, o->sym[k].size);
            }
            break;
        case S_STRTAB: s->size = strn; memcpy(file + at, strtab, strn); break;
        case S_SHSTRTAB: s->size = shn; memcpy(file + at, shstr, shn); break;
        case S_RELA_TEXT: case S_RELA_DATA: case S_RELA_DEBUG: {
            int target = (int)s->info, n = 0;
            for (int k = 0; k < o->nrel; k++) {
                if (o->rel[k].sec != target) continue;
                uint8_t *e = file + at + 24 * n++;
                put64(e, o->rel[k].off);
                put64(e + 8, (uint64_t)o->rel[k].sym << 32 | o->rel[k].type);
                put64(e + 16, (uint64_t)o->rel[k].addend);
            }
            s->size = 24ull * n;
            break;
        }
        }
        if (s->type != SHT_NOBITS) at += s->size;
    }
    at = (at + 7) & ~(size_t)7;
    size_t shoff = at;
    for (int i = 1; i < S_COUNT; i++) {
        uint8_t *h = file + shoff + 64 * i;
        struct tsec *s = &o->sec[i];
        put32(h, secname[i]); put32(h + 4, s->type); put64(h + 8, s->flags);
        put64(h + 24, off[i]); put64(h + 32, s->size); put32(h + 40, s->link); put32(h + 44, s->info);
        put64(h + 48, s->align); put64(h + 56, s->entsize);
    }
    memcpy(file, "\x7f" "ELF", 4);
    file[4] = 2; file[5] = 1; file[6] = 1;
    put16(file + 16, 1);      /* ET_REL */
    put16(file + 18, 183);    /* EM_AARCH64 */
    put32(file + 20, 1);
    put64(file + 40, shoff);
    put16(file + 52, 64);
    put16(file + 58, 64);
    put16(file + 60, S_COUNT);
    put16(file + 62, S_SHSTRTAB);
    return shoff + 64 * S_COUNT;
}

/* Regions run here (text near the kernel, as part 2 will place them). */
#define RUN_TEXT 0xffff000044000000ull
#define RUN_RODATA 0xffff000044200000ull
#define RUN_DATA 0xffff000044400000ull

static uint8_t *region[MOD_NREGIONS];
static struct mod_layout lay;
static struct mod_mem mem;
static struct mod_linked lk;

/* Layout + link with exact-size buffers. */
static int load(const void *elf, size_t len) {
    for (int r = 0; r < MOD_NREGIONS; r++) { free(region[r]); region[r] = 0; }
    int e = mod_layout(elf, len, &lay);
    if (e) return e;
    for (int r = 0; r < MOD_NREGIONS; r++) {
        region[r] = malloc(lay.size[r] ? lay.size[r] : 1);
        memset(region[r], 0xa5, lay.size[r]);   /* the loader must fill all of it */
        mem.write[r] = region[r];
    }
    mem.run[MOD_TEXT] = RUN_TEXT;
    mem.run[MOD_RODATA] = RUN_RODATA;
    mem.run[MOD_DATA] = RUN_DATA;
    return mod_link(elf, len, &lay, &mem, ex, 3, &lk);
}

static int load_obj(struct obj *o) { return load(file, build(o)); }

static void basics(void) {
    struct obj o;
    obj_init(&o);
    put32(o.rodata, 0x11223344);
    CHECK(load_obj(&o) == MOD_OK);
    CHECK(lay.nveneers == 2 + 0);   /* kprintf and register_thing (and "target", unused: not referenced) */
    CHECK(lay.size[MOD_TEXT] == 64 + 2 * MOD_VENEER_SIZE);
    CHECK(lay.size[MOD_RODATA] == 16);
    CHECK(lay.size[MOD_DATA] == 64 + 100 + 0 /* bss at 64, 16-aligned */);
    CHECK(lay.align[MOD_TEXT] >= 4 && lay.align[MOD_DATA] == 16);
    CHECK(lk.desc_region == MOD_DATA && lk.desc_off == 0);
    CHECK(lk.init == RUN_TEXT && lk.exit == RUN_TEXT + 4);
    CHECK_STR(lk.name, "testmod");
    CHECK(get64(region[MOD_DATA] + 40) == RUN_TEXT && get64(region[MOD_DATA] + 48) == RUN_TEXT + 4);
    CHECK(get32(region[MOD_RODATA]) == 0x11223344);
    int bss_zero = 1;
    for (int i = 64; i < 164; i++) bss_zero &= region[MOD_DATA][i] == 0;
    CHECK(bss_zero);
    int ven_zero = 1;   /* unused veneers are zero (they hold no stale bytes) */
    for (int i = 64; i < 96; i++) ven_zero &= region[MOD_TEXT][i] == 0;
    CHECK(ven_zero);
    int place_region;
    uint64_t place_off;
    CHECK(mod_section_place(file, build(&o), S_BSS, &place_region, &place_off) == MOD_OK);
    CHECK(place_region == MOD_DATA && place_off == 64);
    CHECK(mod_section_place(file, build(&o), S_DEBUG, &place_region, &place_off) == MOD_OK && place_region == -1);

    /* Regions must be at aligned addresses. */
    mem.run[MOD_DATA] = RUN_DATA + 8;
    CHECK(mod_link(file, build(&o), &lay, &mem, ex, 3, &lk) == MOD_EARG);
    mem.run[MOD_DATA] = RUN_DATA;
    CHECK(mod_link(file, build(&o), &lay, &mem, ex, 3, &lk) == MOD_OK);
    CHECK(mod_link(file, build(&o), &lay, &mem, 0, 3, &lk) == MOD_EARG);
    CHECK(mod_link(0, 100, &lay, &mem, ex, 3, &lk) == MOD_EARG);
    CHECK(mod_layout(file, build(&o), 0) == MOD_EARG);
    /* A layout from another object doesn't fit this one. */
    struct mod_layout other = lay;
    other.size[MOD_TEXT] -= 4;
    CHECK(mod_link(file, build(&o), &other, &mem, ex, 3, &lk) == MOD_EARG);
}

/* ---- one relocation at text+16 (or data+56 for data-sized fields) ---- */
struct one { int err; uint32_t word; uint64_t v64; };

static struct one reloc1(uint32_t type, uint32_t insn, uint64_t target, int64_t addend, int in_data) {
    struct obj o;
    obj_init(&o);
    ex[2].addr = target;
    int y = add_sym(&o, (struct tsym){ "target", STB_GLOBAL, STT_NOTYPE, SHN_UNDEF, 0, 0 });
    if (in_data) {
        o.sec[S_DATA].size = 72;
        add_rel(&o, (struct trel){ S_DATA, 56, (uint32_t)y, type, addend });
    } else {
        put32(o.text + 16, insn);
        add_rel(&o, (struct trel){ S_TEXT, 16, (uint32_t)y, type, addend });
    }
    struct one r = { load_obj(&o), 0, 0 };
    if (r.err == MOD_OK) {
        r.word = in_data ? get32(region[MOD_DATA] + 56) : get32(region[MOD_TEXT] + 16);
        r.v64 = in_data ? get64(region[MOD_DATA] + 56) : 0;
    }
    return r;
}

#define P_TEXT (RUN_TEXT + 16)
#define P_DATA (RUN_DATA + 56)

static uint32_t imm19(int64_t x) { return (uint32_t)((x >> 2) & 0x7ffff) << 5; }
static uint32_t adr_imm(int64_t x) { return (uint32_t)(x & 3) << 29 | (uint32_t)((x >> 2) & 0x7ffff) << 5; }

static void relocs(void) {
    struct one r;
    /* ABS64 / ABS32 / ABS16 */
    r = reloc1(257, 0, 0x123456789abcdef0ull, 0x10, 1);
    CHECK(r.err == MOD_OK && r.v64 == 0x123456789abcdf00ull);
    r = reloc1(258, 0, 0xffffffffull, 0, 1);            CHECK(r.err == MOD_OK && r.word == 0xffffffffu);
    r = reloc1(258, 0, 0x100000000ull, 0, 1);           CHECK(r.err == MOD_ERANGE);
    r = reloc1(258, 0, (uint64_t)-0x80000000ll, 0, 1);  CHECK(r.err == MOD_OK && r.word == 0x80000000u);
    r = reloc1(258, 0, (uint64_t)-0x80000001ll, 0, 1);  CHECK(r.err == MOD_ERANGE);
    r = reloc1(259, 0, 0xffff, 0, 1);                   CHECK(r.err == MOD_OK && (r.word & 0xffff) == 0xffff);
    r = reloc1(259, 0, 0x10000, 0, 1);                  CHECK(r.err == MOD_ERANGE);
    r = reloc1(259, 0, (uint64_t)-0x8001ll, 0, 1);      CHECK(r.err == MOD_ERANGE);
    /* ABS16 writes two bytes only: the next two keep their value. */
    r = reloc1(259, 0, 0x1234, 0, 1);                   CHECK(r.err == MOD_OK && r.word == 0x1234);
    /* PREL64 / PREL32 / PREL16 (signed ranges, AAELF64 2026Q3) */
    r = reloc1(260, 0, 0x1000, 0, 1);                   CHECK(r.err == MOD_OK && r.v64 == 0x1000 - P_DATA);
    r = reloc1(261, 0, P_DATA + 0x7fffffff, 0, 1);      CHECK(r.err == MOD_OK && r.word == 0x7fffffffu);
    r = reloc1(261, 0, P_DATA + 0x80000000ull, 0, 1);   CHECK(r.err == MOD_ERANGE);
    r = reloc1(261, 0, P_DATA - 0x80000000ull, 0, 1);   CHECK(r.err == MOD_OK && r.word == 0x80000000u);
    r = reloc1(261, 0, P_DATA - 0x80000001ull, 0, 1);   CHECK(r.err == MOD_ERANGE);
    r = reloc1(262, 0, P_DATA + 0x7fff, 0, 1);          CHECK(r.err == MOD_OK && (r.word & 0xffff) == 0x7fff);
    r = reloc1(262, 0, P_DATA + 0x8000, 0, 1);          CHECK(r.err == MOD_ERANGE);
    r = reloc1(262, 0, P_DATA - 0x8000, -0, 1);         CHECK(r.err == MOD_OK && (r.word & 0xffff) == 0x8000);
    /* MOVW_UABS_G0..G3 (movz x0 / movk x0) */
    r = reloc1(263, 0xd2800000, 0xffff, 0, 0);          CHECK(r.err == MOD_OK && r.word == (0xd2800000u | 0xffffu << 5));
    r = reloc1(263, 0xd2800000, 0x10000, 0, 0);         CHECK(r.err == MOD_ERANGE);
    r = reloc1(264, 0xd2800000, 0x12345678, 0, 0);      CHECK(r.err == MOD_OK && r.word == (0xd2800000u | 0x5678u << 5));
    r = reloc1(265, 0xf2a00000, 0xffffffffull, 0, 0);   CHECK(r.err == MOD_OK && r.word == (0xf2a00000u | 0xffffu << 5));
    r = reloc1(265, 0xf2a00000, 0x100000000ull, 0, 0);  CHECK(r.err == MOD_ERANGE);
    r = reloc1(266, 0xf2a00000, 0x123456789ull, 0, 0);  CHECK(r.err == MOD_OK && r.word == (0xf2a00000u | 0x2345u << 5));
    r = reloc1(267, 0xf2c00000, 0xffffffffffffull, 0, 0); CHECK(r.err == MOD_OK && r.word == (0xf2c00000u | 0xffffu << 5));
    r = reloc1(267, 0xf2c00000, 1ull << 48, 0, 0);      CHECK(r.err == MOD_ERANGE);
    r = reloc1(268, 0xf2c00000, 0x123456789abcull, 0, 0); CHECK(r.err == MOD_OK && r.word == (0xf2c00000u | 0x1234u << 5));
    r = reloc1(269, 0xf2e00000, RUN_TEXT, 0, 0);        CHECK(r.err == MOD_OK && r.word == (0xf2e00000u | 0xffffu << 5));
    /* The large model's chain for a kernel address, piece by piece. */
    r = reloc1(264, 0xd2800000, KPRINTF_ADDR, 0, 0);    CHECK(r.err == MOD_OK && r.word == (0xd2800000u | 0x1000u << 5));
    r = reloc1(266, 0xf2a00000, KPRINTF_ADDR, 0, 0);    CHECK(r.err == MOD_OK && r.word == (0xf2a00000u | 0x4020u << 5));
    r = reloc1(268, 0xf2c00000, KPRINTF_ADDR, 0, 0);    CHECK(r.err == MOD_OK && r.word == (0xf2c00000u | 0x0000u << 5));
    /* LD_PREL_LO19 (ldr x0, literal): +/-1 MiB, 4-aligned */
    r = reloc1(273, 0x58000000, P_TEXT + 0xffffc, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x58000000u | imm19(0xffffc)));
    r = reloc1(273, 0x58000000, P_TEXT + 0x100000, 0, 0); CHECK(r.err == MOD_ERANGE);
    r = reloc1(273, 0x58000000, P_TEXT - 0x100000, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x58000000u | imm19(-0x100000)));
    r = reloc1(273, 0x58000000, P_TEXT + 2, 0, 0);      CHECK(r.err == MOD_ERANGE);
    /* ADR_PREL_LO21 (adr x0): +/-1 MiB, any byte */
    r = reloc1(274, 0x10000000, P_TEXT + 0xfffff, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x10000000u | adr_imm(0xfffff)));
    r = reloc1(274, 0x10000000, P_TEXT + 0x100000, 0, 0); CHECK(r.err == MOD_ERANGE);
    r = reloc1(274, 0x10000000, P_TEXT - 0x100000, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x10000000u | adr_imm(-0x100000)));
    /* ADR_PREL_PG_HI21 (adrp x0): page difference +/-4 GiB */
    uint64_t pg = P_TEXT & ~0xfffull;
    r = reloc1(275, 0x90000000, KPRINTF_ADDR + 0x123, 0, 0);
    CHECK(r.err == MOD_OK && r.word == (0x90000000u | adr_imm((int64_t)(((KPRINTF_ADDR + 0x123) & ~0xfffull) - pg) >> 12)));
    r = reloc1(275, 0x90000000, pg + 0xfffff000ull, 0xfff, 0);  CHECK(r.err == MOD_OK);
    r = reloc1(275, 0x90000000, pg + 0x100000000ull, 0, 0);     CHECK(r.err == MOD_ERANGE);
    r = reloc1(275, 0x90000000, pg - 0x100000000ull, 0, 0);
    CHECK(r.err == MOD_OK && r.word == (0x90000000u | adr_imm(-0x100000)));
    r = reloc1(275, 0x90000000, pg - 0x100001000ull, 0, 0);     CHECK(r.err == MOD_ERANGE);
    r = reloc1(276, 0x90000000, pg + 0x100000000ull, 0, 0);     CHECK(r.err == MOD_OK);   /* _NC: no check */
    /* ADD_ABS_LO12_NC and the scaled loads/stores */
    r = reloc1(277, 0x91000000, 0x12345abc, 0, 0);     CHECK(r.err == MOD_OK && r.word == (0x91000000u | 0xabcu << 10));
    r = reloc1(278, 0x39400000, 0x12345abd, 0, 0);     CHECK(r.err == MOD_OK && r.word == (0x39400000u | 0xabdu << 10));
    r = reloc1(284, 0x79400000, 0x12345abe, 0, 0);     CHECK(r.err == MOD_OK && r.word == (0x79400000u | (0xabeu >> 1) << 10));
    r = reloc1(284, 0x79400000, 0x12345abf, 0, 0);     CHECK(r.err == MOD_ERANGE);
    r = reloc1(285, 0xb9400000, 0x12345abc, 0, 0);     CHECK(r.err == MOD_OK && r.word == (0xb9400000u | (0xabcu >> 2) << 10));
    r = reloc1(285, 0xb9400000, 0x12345abe, 0, 0);     CHECK(r.err == MOD_ERANGE);
    r = reloc1(286, 0xf9400000, 0x12345ab8, 0, 0);     CHECK(r.err == MOD_OK && r.word == (0xf9400000u | (0xab8u >> 3) << 10));
    r = reloc1(286, 0xf9400000, 0x12345abc, 0, 0);     CHECK(r.err == MOD_ERANGE);
    r = reloc1(299, 0x3dc00000, 0x12345ab0, 0, 0);     CHECK(r.err == MOD_OK && r.word == (0x3dc00000u | (0xab0u >> 4) << 10));
    r = reloc1(299, 0x3dc00000, 0x12345ab8, 0, 0);     CHECK(r.err == MOD_ERANGE);
    /* The 12-bit field replaces the old immediate, keeping the registers. */
    r = reloc1(277, 0x91000000 | 0xfffu << 10 | 0x21, 0x1, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x91000000u | 1u << 10 | 0x21));
    /* TSTBR14 (tbz w0, #0): +/-32 KiB */
    r = reloc1(279, 0x36000000, P_TEXT + 0x7ffc, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x36000000u | (0x7ffcu >> 2) << 5));
    r = reloc1(279, 0x36000000, P_TEXT + 0x8000, 0, 0); CHECK(r.err == MOD_ERANGE);
    r = reloc1(279, 0x36000000, P_TEXT - 0x8000, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x36000000u | 0x2000u << 5));
    /* CONDBR19 (b.eq): +/-1 MiB */
    r = reloc1(280, 0x54000000, P_TEXT + 0xffffc, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x54000000u | imm19(0xffffc)));
    r = reloc1(280, 0x54000000, P_TEXT + 0x100000, 0, 0); CHECK(r.err == MOD_ERANGE);
    r = reloc1(280, 0x54000000, P_TEXT + 6, 0, 0);      CHECK(r.err == MOD_ERANGE);
    /* CALL26 / JUMP26: +/-128 MiB, else through a veneer (target is undefined) */
    r = reloc1(283, 0x94000000, P_TEXT + 0x7fffffc, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x94000000u | 0x1ffffffu));
    r = reloc1(283, 0x94000000, P_TEXT - 0x8000000, 0, 0); CHECK(r.err == MOD_OK && r.word == (0x94000000u | 0x2000000u));
    r = reloc1(282, 0x14000000, KPRINTF_ADDR, 0, 0);
    CHECK(r.err == MOD_OK && r.word == (0x14000000u | (uint32_t)(((int64_t)(KPRINTF_ADDR - P_TEXT) >> 2) & 0x3ffffff)));
    r = reloc1(283, 0x94000000, P_TEXT + 0x8000000, 0, 0);   /* out of range: veneer */
    CHECK(r.err == MOD_OK);
    {
        /* The veneers sit after the 64 bytes of text, one per undefined
         * symbol in symbol order: kprintf, register_thing, target. */
        uint64_t v = RUN_TEXT + 64 + 2 * MOD_VENEER_SIZE;
        CHECK(r.word == (0x94000000u | (uint32_t)(((int64_t)(v - P_TEXT) >> 2) & 0x3ffffff)));
        const uint8_t *vb = region[MOD_TEXT] + 64 + 2 * MOD_VENEER_SIZE;
        CHECK(get32(vb) == 0x58000050u);       /* ldr x16, #8 */
        CHECK(get32(vb + 4) == 0xd61f0200u);   /* br x16 */
        CHECK(get64(vb + 8) == P_TEXT + 0x8000000);
    }
    r = reloc1(283, 0x94000000, P_TEXT + 0x8000000, 4, 0);   /* the addend goes into the veneer */
    CHECK(r.err == MOD_OK && get64(region[MOD_TEXT] + 64 + 2 * MOD_VENEER_SIZE + 8) == P_TEXT + 0x8000004);
    r = reloc1(282, 0x14000000, 0x1000, 0, 0);               CHECK(r.err == MOD_OK);   /* b to a far export */
    r = reloc1(283, 0x94000000, P_TEXT + 2, 0, 0);           CHECK(r.err == MOD_ERANGE);
    /* NONE */
    r = reloc1(0, 0x12345678, 0, 0, 0);                      CHECK(r.err == MOD_OK && r.word == 0x12345678);
    /* GOT, TLS and anything unknown are refused. */
    r = reloc1(311, 0x90000000, 0x1000, 0, 0);               CHECK(r.err == MOD_ERELOC);   /* ADR_GOT_PAGE */
    r = reloc1(1024, 0, 0x1000, 0, 1);                       CHECK(r.err == MOD_ERELOC);   /* COPY */
    r = reloc1(512, 0, 0x1000, 0, 1);                        CHECK(r.err == MOD_ERELOC);
    r = reloc1(270, 0xd2800000, 0x1000, 0, 0);               CHECK(r.err == MOD_ERELOC);   /* MOVW_SABS_G0 */
}

/* A call inside the module that can't reach gets no veneer. */
static void internal_far(void) {
    struct obj o;
    obj_init(&o);
    put32(o.text + 16, 0x94000000);
    add_rel(&o, (struct trel){ S_TEXT, 16, Y_TEXT, 283, 0x8000000 + 16 });   /* X = 2^27: one past */
    CHECK(load_obj(&o) == MOD_ERANGE);
    obj_init(&o);
    put32(o.text + 16, 0x94000000);
    add_rel(&o, (struct trel){ S_TEXT, 16, Y_TEXT, 283, 32 });   /* bl .text+32 */
    CHECK(load_obj(&o) == MOD_OK && get32(region[MOD_TEXT] + 16) == (0x94000000u | 4));
    /* Section symbols and plain symbols in other regions. */
    obj_init(&o);
    add_rel(&o, (struct trel){ S_DATA, 56, Y_DATA, 257, 8 });
    o.sec[S_DATA].size = 64;
    CHECK(load_obj(&o) == MOD_OK && get64(region[MOD_DATA] + 56) == RUN_DATA + 8);
    obj_init(&o);
    int y = add_sym(&o, (struct tsym){ "abs", STB_LOCAL, STT_NOTYPE, SHN_ABS, 0x1234, 0 });
    add_rel(&o, (struct trel){ S_DATA, 56, (uint32_t)y, 257, 1 });
    CHECK(load_obj(&o) == MOD_OK && get64(region[MOD_DATA] + 56) == 0x1235);
    /* Symbol 0 is allowed and is 0. */
    obj_init(&o);
    add_rel(&o, (struct trel){ S_DATA, 56, 0, 257, 77 });
    CHECK(load_obj(&o) == MOD_OK && get64(region[MOD_DATA] + 56) == 77);
    /* A 2-byte relocation in the last two bytes of a region, and R_NONE
     * right at the end: nothing past the region may be read (the buffers
     * are exact-size, so ASan sees it). .bss is made unloaded so .data
     * ends the region. */
    obj_init(&o);
    o.sec[S_BSS].flags = 0;
    o.sec[S_DATA].size = 58;
    add_rel(&o, (struct trel){ S_DATA, 56, Y_KPRINTF, 259, -(int64_t)KPRINTF_ADDR + 0x1234 });   /* ABS16 */
    add_rel(&o, (struct trel){ S_DATA, 58, 0, 0, 0 });                                         /* NONE at the end */
    CHECK(load_obj(&o) == MOD_OK && lay.size[MOD_DATA] == 58 && region[MOD_DATA][56] == 0x34 &&
          region[MOD_DATA][57] == 0x12);
    obj_init(&o);
    o.sec[S_BSS].flags = 0;
    o.sec[S_DATA].size = 58;
    add_rel(&o, (struct trel){ S_DATA, 56, Y_KPRINTF, 262, 0 });   /* PREL16, far: out of range, still no over-read */
    CHECK(load_obj(&o) == MOD_ERANGE);
    /* Two far calls to one import with different addends can't share its
     * veneer; the same target twice can. */
    obj_init(&o);
    ex[2].addr = 0x1000;
    int far = add_sym(&o, (struct tsym){ "target", STB_GLOBAL, STT_NOTYPE, SHN_UNDEF, 0, 0 });
    put32(o.text + 16, 0x94000000);
    put32(o.text + 20, 0x94000000);
    add_rel(&o, (struct trel){ S_TEXT, 16, (uint32_t)far, 283, 0 });
    add_rel(&o, (struct trel){ S_TEXT, 20, (uint32_t)far, 283, 0 });
    CHECK(load_obj(&o) == MOD_OK);
    o.rel[o.nrel - 1].addend = 4;
    CHECK(load_obj(&o) == MOD_ERELOC);
    /* A relocation in .bss (NOBITS) has nothing to patch. */
    obj_init(&o);
    o.sec[S_RELA_DATA].info = S_BSS;
    o.rel[0].sec = o.rel[1].sec = S_BSS;
    CHECK(load_obj(&o) == MOD_ERELOC);
}

static void refusals(void) {
    struct obj o;
    size_t n;
#define REFUSE(setup, want) do { obj_init(&o); setup; n = build(&o); (void)n; int e_ = load(file, n); \
    if (e_ != (want)) fprintf(stderr, "line %d: got %d, want %d\n", __LINE__, e_, (want)); CHECK(e_ == (want)); } while (0)
    REFUSE((void)0, MOD_OK);
    REFUSE(o.sec[S_TEXT].flags |= SHF_WRITE, MOD_ESECTION);                 /* W+X */
    REFUSE(o.sec[S_DATA].flags |= SHF_TLS, MOD_ESECTION);
    REFUSE(o.sec[S_RODATA].type = SHT_INIT_ARRAY, MOD_ESECTION);            /* constructors */
    REFUSE(o.sec[S_DATA].align = 8192, MOD_ESECTION);
    REFUSE(o.sec[S_DATA].align = 24, MOD_ESECTION);
    REFUSE(o.sec[S_BSS].flags |= SHF_EXECINSTR, MOD_ESECTION);              /* executable NOBITS */
    REFUSE(o.sec[S_BSS].size = MOD_MAX_SIZE, MOD_ETOOBIG);
    REFUSE(o.sec[S_BSS].size = ~0ull - 8, MOD_ETOOBIG);
    REFUSE(o.sym[Y_KPRINTF].shndx = SHN_COMMON, MOD_ECOMMON);
    REFUSE(o.sym[Y_KPRINTF].name = "not_exported", MOD_EUNDEF);
    REFUSE(o.sym[Y_INIT].shndx = 40, MOD_ESYMBOL);                          /* no such section */
    REFUSE(o.sym[Y_INIT].shndx = 0xfff3, MOD_ESYMBOL);                      /* reserved index */
    REFUSE(o.sym[Y_INIT].shndx = S_DEBUG, MOD_ESYMBOL);                     /* not loaded, but used */
    REFUSE(o.sym[Y_INIT].value = 65, MOD_ESYMBOL);                          /* past its section */
    REFUSE(o.rel[0].sym = 99, MOD_ESYMBOL);
    REFUSE(o.rel[0].off = 60, MOD_ERELOC);                                  /* field past the section */
    REFUSE(o.rel[0].off = ~0ull - 3, MOD_ERELOC);
    REFUSE(o.sec[S_RELA_DATA].type = SHT_REL, MOD_ERELOC);
    REFUSE(o.sec[S_RELA_DATA].entsize = 16, MOD_ERELOC);
    REFUSE(o.sec[S_RELA_DATA].link = S_STRTAB, MOD_ERELOC);                 /* not the symbol table */
    REFUSE(o.sec[S_SYMTAB].entsize = 16, MOD_ESYMBOL);
    REFUSE(o.sec[S_SYMTAB].link = S_TEXT, MOD_ESYMBOL);                     /* names not in a strtab */
    REFUSE(o.sec[S_SYMTAB].type = SHT_PROGBITS, MOD_ESYMBOL);               /* no symbol table */
    /* Relocations aimed at a section that isn't loaded are skipped, even
     * of types we don't know. */
    REFUSE(add_rel(&o, (struct trel){ S_DEBUG, 0, Y_KPRINTF, 0x7777, 0 }), MOD_OK);
    /* The descriptor. */
    REFUSE(put32(o.data, 0x12345678), MOD_EDESC);
    REFUSE(put32(o.data + 4, MODULE_API_VERSION + 1), MOD_EDESC);
    REFUSE(memset(o.data + 8, 'x', 32), MOD_EDESC);                        /* name not terminated */
    REFUSE(o.data[8] = 0, MOD_EDESC);                                       /* empty name */
    REFUSE(o.sym[Y_DESC].name = "something_else", MOD_EDESC);
    REFUSE(o.sym[Y_DESC].size = 48, MOD_EDESC);
    REFUSE(o.sym[Y_DESC].value = 16, MOD_EDESC);                            /* runs past .data */
    REFUSE(o.sym[Y_DESC].bind = STB_LOCAL, MOD_EDESC);
    REFUSE(o.rel[0].sym = Y_DATA, MOD_EDESC);                               /* init points at data */
    REFUSE(o.nrel = 1, MOD_EDESC);                                          /* exit left 0 */
    REFUSE((o.sym[Y_DESC].shndx = S_TEXT, o.sym[Y_DESC].value = 0), MOD_EDESC);   /* in text */
    /* A complete, valid descriptor placed in .text is still refused: only
     * rodata and data may hold it. */
    REFUSE((memcpy(o.text + 8, o.data, 40), o.sym[Y_DESC].shndx = S_TEXT, o.sym[Y_DESC].value = 8,
            o.rel[0] = (struct trel){ S_TEXT, 48, Y_INIT, 257, 0 }, o.rel[1] = (struct trel){ S_TEXT, 56, Y_EXIT, 257, 0 }),
           MOD_EDESC);
    REFUSE(o.sym[Y_DESC].shndx = S_BSS, MOD_EDESC);
    REFUSE(add_sym(&o, (struct tsym){ "c2o_module", STB_GLOBAL, STT_OBJECT, S_DATA, 0, 56 }), MOD_EDESC);
    /* A descriptor in .rodata is fine. */
    REFUSE((memcpy(o.rodata, o.data, 40), o.sec[S_RODATA].size = 56, o.sym[Y_DESC].shndx = S_RODATA,
            o.rel[0].sec = o.rel[1].sec = S_RODATA,
            o.sec[S_RELA_DATA].info = S_RODATA), MOD_OK);

    /* The file header. */
    obj_init(&o);
    n = build(&o);
    uint8_t save[64];
    memcpy(save, file, 64);
    struct { int at, val, want; } hd[] = {
        { 0, 0x7e, MOD_EFORMAT }, { 4, 1, MOD_EFORMAT }, { 5, 2, MOD_EFORMAT }, { 6, 2, MOD_EFORMAT },
        { 16, 2, MOD_EFORMAT }, { 18, 62, MOD_EFORMAT }, { 58, 40, MOD_EFORMAT }, { 60, 0, MOD_EFORMAT },
        { 41, 0x7f, MOD_ESHORT },
    };
    for (size_t i = 0; i < sizeof hd / sizeof hd[0]; i++) {
        memcpy(file, save, 64);
        file[hd[i].at] = (uint8_t)hd[i].val;
        int e = load(file, n);
        if (e != hd[i].want) fprintf(stderr, "header byte %d: got %d want %d\n", hd[i].at, e, hd[i].want);
        CHECK(e == hd[i].want);
    }
    memcpy(file, save, 64);
    /* A section running past the end of the file. */
    uint8_t *texthdr = file + get64(file + 40) + 64 * S_TEXT;
    put64(texthdr + 32, n);
    CHECK(load(file, n) == MOD_ESHORT);
    put64(texthdr + 32, 64);
    /* A string table that doesn't end in a NUL: its last name would run
     * on into whatever follows. */
    uint8_t *strhdr = file + get64(file + 40) + 64 * S_STRTAB;
    uint64_t strsize = get64(strhdr + 32);
    put64(strhdr + 32, strsize - 1);
    CHECK(load(file, n) == MOD_ESYMBOL);
    put64(strhdr + 32, strsize);
    for (size_t k = 0; k < n; k++) {   /* every truncation */
        uint8_t *t = malloc(k ? k : 1);
        memcpy(t, file, k);
        CHECK(load(t, k) != MOD_OK);
        free(t);
    }
    CHECK(load(file, n) == MOD_OK);
}

/* ---- fuzzing ---- */
static uint64_t rng = 0x853c49e6748fea9bull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void fuzz(int rounds) {
    struct obj o;
    obj_init(&o);
    put32(o.text + 16, 0x94000000);
    add_rel(&o, (struct trel){ S_TEXT, 16, Y_KPRINTF, 283, 0 });
    put32(o.text + 20, 0x90000000);
    add_rel(&o, (struct trel){ S_TEXT, 20, Y_REG, 275, 0 });
    put32(o.text + 24, 0x91000000);
    add_rel(&o, (struct trel){ S_TEXT, 24, Y_REG, 277, 0 });
    size_t len = build(&o);
    uint8_t *good = malloc(len);
    memcpy(good, file, len);
    ex[2].addr = 0x5000;
    int accepted = 0;
    for (int r = 0; r < rounds; r++) {
        size_t n = rnd() % 8 == 0 ? rnd() % (len + 1) : len;
        uint8_t *buf = malloc(n ? n : 1);
        memcpy(buf, good, n);
        int flips = 1 + (int)(rnd() % 6);
        for (int i = 0; i < flips && n; i++) {
            size_t at = rnd() % 3 == 0 ? (len - 64 * S_COUNT + rnd() % (64 * S_COUNT)) % n : rnd() % n;
            switch (rnd() % 3) {
            case 0: buf[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
            case 1: buf[at] = (uint8_t)rnd(); break;
            default: buf[at] = (uint8_t)(rnd() % 2 ? 0xff : 0); break;
            }
        }
        if (load(buf, n) == MOD_OK) {
            accepted++;
            CHECK(lk.desc_region >= 0 && lk.desc_region < MOD_NREGIONS &&
                  lk.desc_off + MODULE_DESC_SIZE <= lay.size[lk.desc_region]);
            CHECK(lk.init >= RUN_TEXT && lk.init < RUN_TEXT + lay.size[MOD_TEXT]);
            CHECK(lk.exit >= RUN_TEXT && lk.exit < RUN_TEXT + lay.size[MOD_TEXT]);
            CHECK(lay.size[0] + lay.size[1] + lay.size[2] <= MOD_MAX_SIZE);
        }
        free(buf);
    }
    printf("module fuzz: %d rounds, %d accepted\n", rounds, accepted);
    free(good);
}

/* The real clang-built objects from lld_oracle.py, mutated. */
static void fuzz_real(int rounds) {
    static const char *variants[] = { "O2", "O0", "Os", "O2-sections", "O2-large", "O1-debug" };
    static const struct ksym sample_ex[] = {
        { "kprintf", 0xffff000040201000ull }, { "memcpy", 0xffff000040202040ull },
        { "memset", 0xffff000040203080ull }, { "personality_register", 0xffff0000402040c0ull },
    };
    int files = 0;
    for (size_t v = 0; v < sizeof variants / sizeof variants[0]; v++) {
        char path[512];
        snprintf(path, sizeof path, "%s/k7/oracle/%s/sample.o", K7_BUILD, variants[v]);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        size_t len = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *good = malloc(len);
        if (fread(good, 1, len, f) != len) exit(2);
        fclose(f);
        files++;
        static struct ksym all[4];
        memcpy(all, sample_ex, sizeof all);
        int accepted = 0;
        for (int r = 0; r < rounds; r++) {
            size_t n = rnd() % 16 == 0 ? rnd() % (len + 1) : len;
            uint8_t *buf = malloc(n ? n : 1);
            memcpy(buf, good, n);
            int flips = 1 + (int)(rnd() % 4);
            for (int i = 0; i < flips && n; i++) {
                size_t at = rnd() % n;
                switch (rnd() % 3) {
                case 0: buf[at] ^= (uint8_t)(1u << (rnd() % 8)); break;
                case 1: buf[at] = (uint8_t)rnd(); break;
                default: buf[at] = (uint8_t)(rnd() % 2 ? 0xff : 0); break;
                }
            }
            for (int k = 0; k < MOD_NREGIONS; k++) { free(region[k]); region[k] = 0; }
            if (mod_layout(buf, n, &lay) == MOD_OK) {
                for (int k = 0; k < MOD_NREGIONS; k++) {
                    region[k] = malloc(lay.size[k] ? lay.size[k] : 1);
                    mem.write[k] = region[k];
                }
                mem.run[MOD_TEXT] = RUN_TEXT;
                mem.run[MOD_RODATA] = RUN_RODATA;
                mem.run[MOD_DATA] = RUN_DATA;
                if (mod_link(buf, n, &lay, &mem, all, 4, &lk) == MOD_OK) {
                    accepted++;
                    CHECK(lk.init >= RUN_TEXT && lk.init < RUN_TEXT + lay.size[MOD_TEXT]);
                }
            }
            free(buf);
        }
        printf("module fuzz %s: %d rounds, %d accepted\n", variants[v], rounds, accepted);
        free(good);
    }
    if (!files) printf("module fuzz: no clang-built objects (run k7-oracle first)\n");
}

int main(int argc, char **argv) {
    basics();
    relocs();
    internal_far();
    refusals();
    fuzz(argc > 1 ? atoi(argv[1]) : 300000);
    fuzz_real(argc > 1 ? atoi(argv[1]) / 6 : 50000);
    for (int r = 0; r < MOD_NREGIONS; r++) free(region[r]);
    CHECK_DONE("test_module");
}
