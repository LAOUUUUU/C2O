/* Host test for our ntdll loader's pure core (packs/windows/ntdll/ldr_core.c,
 * W2): DLL names, UTF-8/UTF-16, the API set rule, forwarders, export
 * lookup and import binding. The real W2 test programs and DLLs
 * (build/win/w2) are laid out in memory, each at its own made-up base, and
 * bound the way ntdll binds them; every slot is checked against the target
 * module's export table independently. Then the refusals, a forwarder
 * loop, a hostile import table (bounded), and a fuzz of damaged import and
 * export tables under ASan. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ldr_core.h"
#include "pe.h"

static uint64_t get64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static char *find(uint8_t *h, size_t n, const char *needle, size_t k) {
    for (size_t i = 0; i + k <= n; i++)
        if (!memcmp(h + i, needle, k)) return (char *)h + i;
    return NULL;
}

/* ---- names, strings, API sets, forwarders ---- */
static void test_names(void) {
    char b[64];
    CHECK(ldr_dll_name("w2d", 0, b, sizeof b) == 7 && !strcmp(b, "w2d.dll"));
    CHECK(ldr_dll_name("W2D", 1, b, sizeof b) == 7 && !strcmp(b, "w2d.dll"));
    CHECK(ldr_dll_name("w2d.", 0, b, sizeof b) == 3 && !strcmp(b, "w2d"));            /* "." = no extension */
    CHECK(ldr_dll_name("a.b.exe", 0, b, sizeof b) == 7 && !strcmp(b, "a.b.exe"));
    CHECK(ldr_dll_name("/x.y/lib", 0, b, sizeof b) == 12 && !strcmp(b, "/x.y/lib.dll"));   /* dots in folders don't count */
    CHECK(ldr_dll_name("/dir/", 0, b, sizeof b) == -1);
    CHECK(ldr_dll_name("", 0, b, sizeof b) == -1);
    CHECK(ldr_dll_name(".", 0, b, sizeof b) == -1);
    CHECK(ldr_dll_name("abcdef", 0, b, 10) == -1 && ldr_dll_name("abcde", 0, b, 10) == 9);
    CHECK(ldr_name_eq("NTDLL.dll", "ntdll.DLL") && !ldr_name_eq("ntdll.dll", "ntdll.dl") && !ldr_name_eq("a", "b"));
    CHECK(!strcmp(ldr_basename("/a/b\\c.dll"), "c.dll") && !strcmp(ldr_basename("c.dll"), "c.dll"));
    CHECK(ldr_has_dir("a/b") && ldr_has_dir("a\\b") && !ldr_has_dir("ab"));

    /* UTF-16 <-> UTF-8, surrogates and refusals. */
    uint16_t w[16];
    char u[32];
    int n = ldr_utf16("a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80", 10, w, 16);
    CHECK(n == 5 && w[0] == 'a' && w[1] == 0xe9 && w[2] == 0x20ac && w[3] == 0xd83d && w[4] == 0xde00);
    CHECK(ldr_utf8(w, 5, u, sizeof u) == 10 && !memcmp(u, "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80", 11));
    uint16_t lone[2] = { 0xd800, 'x' };
    CHECK(ldr_utf8(lone, 2, u, sizeof u) == 4 && !memcmp(u, "\xef\xbf\xbdx", 5));
    CHECK(ldr_utf8(w, 5, u, 10) == -1 && ldr_utf8(w, 5, u, 11) == 10);
    CHECK(ldr_utf16("\xc0\x80" "b", 3, w, 16) == 2 && w[0] == 0xfffd && w[1] == 'b');   /* overlong */
    CHECK(ldr_utf16("\xed\xa0\x80", 3, w, 16) == 1 && w[0] == 0xfffd);                  /* encoded surrogate */
    CHECK(ldr_utf16("\xe2\x82", 2, w, 16) == 1 && w[0] == 0xfffd);                      /* cut short */
    CHECK(ldr_utf16("abc", 3, w, 2) == -1);
    for (uint32_t c = 1; c < 0x110000; c += (c < 0x3000 ? 1 : 37)) {    /* every BMP start, a sample above */
        if (c >= 0xd800 && c < 0xe000) continue;
        uint16_t ww[2] = { (uint16_t)c, 0 };
        size_t wn = 1;
        if (c >= 0x10000) { ww[0] = (uint16_t)(0xd800 + ((c - 0x10000) >> 10)); ww[1] = (uint16_t)(0xdc00 + ((c - 0x10000) & 0x3ff)); wn = 2; }
        int k = ldr_utf8(ww, wn, u, sizeof u);
        uint16_t back[2];
        CHECK(k > 0 && ldr_utf16(u, (size_t)k, back, 2) == (int)wn && back[0] == ww[0] && (wn == 1 || back[1] == ww[1]));
    }

    /* API sets: case, ".dll" and the minor version don't matter. */
    CHECK(ldr_is_apiset("api-ms-win-core-x") && ldr_is_apiset("EXT-x") && !ldr_is_apiset("apix-") && !ldr_is_apiset("w2d"));
    CHECK(ldr_apiset_host("ext-c2o-w2test-l1-1-0.dll") && !strcmp(ldr_apiset_host("ext-c2o-w2test-l1-1-0.dll"), "w2-apihost.dll"));
    CHECK(ldr_apiset_host("EXT-C2O-W2TEST-L1-1-9") != NULL);
    CHECK(ldr_apiset_host("ext-c2o-w2test-l1-1-12.DLL") != NULL);
    CHECK(ldr_apiset_host("ext-c2o-w2test-l1-2-0") == NULL);          /* another major/level: not ours */
    CHECK(ldr_apiset_host("ext-c2o-w2test-l1-1") == NULL);            /* no minor version: a different name */
    CHECK(ldr_apiset_host("ext-c2o-w2test-l1-12-0") == NULL);         /* a longer name, not a prefix match */
    CHECK(ldr_apiset_host("api-ms-win-core-nothing-l1-1-0.dll") == NULL);
    CHECK(ldr_apiset_host("w2d.dll") == NULL);

    /* Forwarders. */
    char dll[64];
    const char *sym;
    uint32_t ord;
    CHECK(ldr_forwarder("w2d.d_value", dll, sizeof dll, &sym, &ord) == 0 && !strcmp(dll, "w2d.dll") && !strcmp(sym, "d_value"));
    CHECK(ldr_forwarder("NTDLL.#27", dll, sizeof dll, &sym, &ord) == 0 && !strcmp(dll, "NTDLL.dll") && !sym && ord == 27);
    CHECK(ldr_forwarder("a.b.c", dll, sizeof dll, &sym, &ord) == 0 && !strcmp(dll, "a.b") && !strcmp(sym, "c"));
    CHECK(ldr_forwarder("ext-c2o-w2test-l1-1-7.h_value", dll, sizeof dll, &sym, &ord) == 0 &&
          !strcmp(dll, "ext-c2o-w2test-l1-1-7.dll"));
    static const char *const badf[] = { "nodot", ".x", "x.", "x.#", "x.#1a", "x.#65536", "a/b.c", "a\\b.c" };
    for (unsigned i = 0; i < sizeof badf / sizeof *badf; i++) CHECK(ldr_forwarder(badf[i], dll, sizeof dll, &sym, &ord) == -1);
    CHECK(ldr_forwarder("abcdefgh.x", dll, 8, &sym, &ord) == -1);
}

/* ---- a fake process: modules laid out in memory ---- */
#ifdef WIN_DIR
struct ldr_mod {
    char name[64];
    uint8_t *view;
    struct pe_image pe;
    struct ldr_view v;
    int bound;
};
#define MAXM 32
static struct ldr_mod mods[MAXM];
static int nmods, get_calls;
static const char *subst_name;          /* fuzz: this module's file is replaced */
static const uint8_t *subst_file;
static size_t subst_len;

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n ? (size_t)n : 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = (size_t)n;
    return b;
}
static struct { char name[64]; uint8_t *b; size_t len; } cache[64];
static int ncache;
static const uint8_t *file_of(const char *name, size_t *len) {
    if (subst_name && !strcmp(name, subst_name)) { *len = subst_len; return subst_file; }
    for (int i = 0; i < ncache; i++)
        if (!strcmp(cache[i].name, name)) { *len = cache[i].len; return cache[i].b; }
    char path[512];
    snprintf(path, sizeof path, "%s/w2/%s", WIN_DIR, name);
    uint8_t *b = read_file(path, len);
    if (!b) { snprintf(path, sizeof path, "%s/%s", WIN_DIR, name); b = read_file(path, len); }
    if (!b || ncache == 64) return b;
    snprintf(cache[ncache].name, sizeof cache[ncache].name, "%s", name);
    cache[ncache].b = b;
    cache[ncache].len = *len;
    return cache[ncache++].b;
}

/* Lay a module out at a base of its own (each 4 GiB apart) and relocate it there. */
static struct ldr_mod *add_module(const char *name, uint32_t *st) {
    size_t len;
    const uint8_t *f = file_of(name, &len);
    if (!f) { *st = LDR_DLL_NOT_FOUND; return 0; }
    if (nmods == MAXM) { *st = LDR_NO_MEMORY; return 0; }
    struct ldr_mod *m = &mods[nmods];
    memset(m, 0, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", name);
    if (pe_parse(f, len, &m->pe) || m->pe.size_of_image > (64u << 20)) { *st = LDR_INVALID_IMAGE_FORMAT; return 0; }
    m->view = malloc(m->pe.size_of_image);
    uint64_t base = 0x100000000ull * (uint64_t)(nmods + 1);
    if (pe_map(f, len, &m->pe, m->view, m->pe.size_of_image) ||
        pe_relocate(m->view, m->pe.size_of_image, &m->pe, base) ||
        ldr_view_init(&m->v, m->name, m->view, &m->pe, base)) {
        free(m->view);
        *st = LDR_INVALID_IMAGE_FORMAT;
        return 0;
    }
    nmods++;
    return m;
}
static struct ldr_mod *f_get(void *ctx, struct ldr_mod *from, const char *name, uint32_t *st) {
    (void)ctx; (void)from;
    get_calls++;
    const char *n = name;
    if (ldr_is_apiset(n) && !(n = ldr_apiset_host(n))) { *st = LDR_DLL_NOT_FOUND; return 0; }
    char file[LDR_NAME_MAX];
    if (ldr_dll_name(n, 1, file, sizeof file) < 0) { *st = LDR_DLL_NOT_FOUND; return 0; }
    for (int i = 0; i < nmods; i++)
        if (ldr_name_eq(mods[i].name, file)) return &mods[i];
    if (!strcmp(file, "ntdll.dll")) {          /* ours, from build/win */
        struct ldr_mod *m = add_module("ntdll.dll", st);
        if (m) m->bound = 1;
        return m;
    }
    return add_module(file, st);
}
static const struct ldr_view *f_view(void *ctx, struct ldr_mod *m) { (void)ctx; return &m->v; }
static int writes;
static int f_write(void *ctx, uint64_t va, uint64_t value) {
    (void)ctx;
    for (int i = 0; i < nmods; i++)
        if (va >= mods[i].v.base && va + 8 <= mods[i].v.base + mods[i].v.size) {
            put64(mods[i].view + (va - mods[i].v.base), value);
            writes++;
            return 0;
        }
    return -1;
}
static const struct ldr_ops fops = { 0, f_get, f_view, f_write };

static void reset(void) {
    for (int i = 0; i < nmods; i++) free(mods[i].view);
    nmods = 0;
}
/* Load a program and bind everything it pulls in, as ntdll does. */
static uint32_t run(const char *exe, struct ldr_what *what) {
    reset();
    uint32_t st;
    if (!add_module(exe, &st)) return st;
    for (int i = 0; i < nmods; i++) {
        if (mods[i].bound) continue;
        mods[i].bound = 1;
        st = ldr_bind(&fops, &mods[i], mods[i].view, &mods[i].pe, what);
        if (st) return st;
    }
    return LDR_SUCCESS;
}
static struct ldr_mod *mod(const char *name) {
    for (int i = 0; i < nmods; i++)
        if (!strcmp(mods[i].name, name)) return &mods[i];
    return 0;
}
static uint64_t export_va(const char *dll, const char *sym) {
    struct ldr_mod *m = mod(dll);
    struct pe_export e;
    if (!m || !m->v.has_exports || pe_export_by_name(m->view, m->v.size, &m->v.ex, sym, 0, &e) || e.forwarder) return 0;
    return m->v.base + e.rva;
}

/* Every bound slot of every module, checked against the export it names. */
static int check_all_slots(void) {
    int checked = 0;
    for (int i = 0; i < nmods; i++) {
        struct ldr_mod *m = &mods[i];
        struct pe_import_dll d;
        for (unsigned k = 0; pe_import_dll(m->view, m->v.size, &m->pe, k, &d) == PE_OK; k++) {
            struct pe_import_sym s;
            const char *host = ldr_is_apiset(d.name) ? ldr_apiset_host(d.name) : d.name;
            char file[64];
            ldr_dll_name(host, 1, file, sizeof file);
            for (unsigned j = 0; pe_import_sym(m->view, m->v.size, &d, j, &s) == PE_OK; j++) {
                uint64_t got = get64(m->view + s.iat_slot_rva);
                struct ldr_mod *t = mod(file);
                CHECK(t != NULL);
                if (!t) continue;
                struct pe_export e;
                int r = s.name ? pe_export_by_name(t->view, t->v.size, &t->v.ex, s.name, 0, &e)
                               : pe_export_by_ordinal(t->view, t->v.size, &t->v.ex, s.hint, &e);
                CHECK(r == PE_OK);
                if (!r && !e.forwarder) CHECK(got == t->v.base + e.rva);
                checked++;
            }
        }
    }
    return checked;
}

static void test_bind_real(void) {
    struct ldr_what what;
    CHECK(run("w2-load.exe", &what) == 0);
    CHECK(mod("w2a.dll") && mod("w2b.dll") && mod("w2c.dll") && mod("w2d.dll") && mod("w2tls.dll") && mod("ntdll.dll"));
    CHECK(nmods == 7);
    CHECK(check_all_slots() >= 8);
    /* Forwarders: by name, ordinal, two hops (through w2e, loaded only for
     * it) and to an API set contract with a later minor version. */
    CHECK(run("w2-fwd.exe", &what) == 0);
    CHECK(mod("w2e.dll") && mod("w2-apihost.dll") && mod("w2d.dll"));
    struct ldr_mod *x = mod("w2-fwd.exe");
    struct pe_import_dll d;
    struct pe_import_sym s;
    int seen = 0;
    for (unsigned k = 0; pe_import_dll(x->view, x->v.size, &x->pe, k, &d) == PE_OK; k++)
        for (unsigned j = 0; pe_import_sym(x->view, x->v.size, &d, j, &s) == PE_OK; j++) {
            uint64_t got = get64(x->view + s.iat_slot_rva);
            if (!strcmp(s.name, "f_value") || !strcmp(s.name, "f_chain")) { CHECK(got == export_va("w2d.dll", "d_value")); seen++; }
            if (!strcmp(s.name, "f_api")) { CHECK(got == export_va("w2-apihost.dll", "h_value")); seen++; }
            if (!strcmp(s.name, "f_ord")) {
                struct ldr_mod *dd = mod("w2d.dll");
                struct pe_export e;
                CHECK(dd && pe_export_by_ordinal(dd->view, dd->v.size, &dd->v.ex, 5, &e) == PE_OK && got == dd->v.base + e.rva);
                seen++;
            }
        }
    CHECK(seen == 4);
    CHECK(run("w2-apiset.exe", &what) == 0 && mod("w2-apihost.dll"));
    CHECK(check_all_slots() >= 1);
    /* A cycle binds (each finds the other already there). */
    reset();
    uint32_t st;
    CHECK(add_module("w2cyc1.dll", &st) != NULL);
    for (int i = 0; i < nmods; i++)
        if (!mods[i].bound) { mods[i].bound = 1; CHECK(ldr_bind(&fops, &mods[i], mods[i].view, &mods[i].pe, &what) == 0); }
    CHECK(nmods == 3 && mod("w2cyc2.dll"));
    check_all_slots();
    /* Delay-load slots of w2-delay.exe: each found from its descriptor. */
    CHECK(run("w2-delay.exe", &what) == 0 && !mod("w2d.dll"));       /* delay-loads aren't bound at start */
    x = mod("w2-delay.exe");
    int slots = 0;
    for (unsigned k = 0; pe_delay_dll(x->view, x->v.size, &x->pe, k, &d) == PE_OK; k++)
        for (unsigned j = 0; pe_import_sym(x->view, x->v.size, &d, j, &s) == PE_OK; j++) {
            struct ldr_delay dl;
            uint32_t desc = x->pe.dir[PE_DIR_DELAY_IMPORT].rva + 32 * k;
            CHECK(ldr_delay_slot(x->view, &x->pe, desc, s.iat_slot_rva, &dl) == 0);
            CHECK(!strcmp(dl.dll.name, "w2d.dll") && dl.sym.iat_slot_rva == s.iat_slot_rva && (dl.sym.name != 0) == (s.name != 0));
            CHECK(ldr_delay_slot(x->view, &x->pe, desc + 1, s.iat_slot_rva, &dl) == -1);
            CHECK(ldr_delay_slot(x->view, &x->pe, desc, s.iat_slot_rva + 4, &dl) == -1);
            CHECK(ldr_delay_slot(x->view, &x->pe, desc + 32 * 8, s.iat_slot_rva, &dl) == -1);
            slots++;
        }
    CHECK(slots == 2);
    /* A slot past the descriptor's terminator isn't the DLL's, even when
     * the name table goes on after it. */
    if (pe_delay_dll(x->view, x->v.size, &x->pe, 0, &d) == PE_OK) {
        struct ldr_delay dl;
        CHECK(ldr_delay_slot(x->view, &x->pe, x->pe.dir[PE_DIR_DELAY_IMPORT].rva, d.iat_rva + 8 * 2, &dl) == -1);
        memcpy(x->view + d.lookup_rva + 8 * 3, x->view + d.lookup_rva, 8);
        CHECK(ldr_delay_slot(x->view, &x->pe, x->pe.dir[PE_DIR_DELAY_IMPORT].rva, d.iat_rva + 8 * 3, &dl) == -1);
    }
}

static void test_refusals(void) {
    struct ldr_what what;
    CHECK(run("w2-missdll.exe", &what) == LDR_DLL_NOT_FOUND && !strcmp(what.text, "w2missing.dll"));
    CHECK(run("w2-misssym.exe", &what) == LDR_ENTRYPOINT_NOT_FOUND && !strcmp(what.text, "w2d.dll!d_nope"));
    CHECK(run("w2-missord.exe", &what) == LDR_ORDINAL_NOT_FOUND && !strcmp(what.text, "w2d.dll!#99"));
    CHECK(run("w2-apimiss.exe", &what) == LDR_DLL_NOT_FOUND && !strcmp(what.text, "ext-c2o-nothere-l1-1-0.dll"));
    CHECK(run("w2-baddll.exe", &what) == LDR_INVALID_IMAGE_FORMAT && !strcmp(what.text, "w2bad.dll"));
    /* A forwarder to a symbol that isn't there; a forwarder loop. */
    reset();
    uint32_t st;
    struct ldr_mod *f = add_module("w2fwd.dll", &st);
    uint64_t va;
    CHECK(f && ldr_resolve(&fops, f, "f_missing", 0, 0, &va, &what) == LDR_ENTRYPOINT_NOT_FOUND && !strcmp(what.text, "w2d.dll!d_nope"));
    CHECK(ldr_resolve(&fops, f, "f_chain", 0, 0, &va, &what) == 0 && va == export_va("w2d.dll", "d_value"));
    CHECK(ldr_resolve(&fops, f, 0, 0, 1000, &va, &what) == LDR_ORDINAL_NOT_FOUND);
    struct ldr_mod *e = mod("w2e.dll");
    CHECK(e != NULL);
    if (e) {
        char *p = find(e->view, e->v.size, "w2d.d_value", 12);
        CHECK(p != NULL);
        if (p) memcpy(p, "w2e.e_chain", 12);                       /* e_chain -> itself */
        get_calls = 0;
        CHECK(ldr_resolve(&fops, f, "f_chain", 0, 0, &va, &what) == LDR_ENTRYPOINT_NOT_FOUND);
        CHECK(get_calls == LDR_FORWARD_MAX + 1);                   /* bounded: 16 hops, then refused */
        if (p) memcpy(p, "w2d.#5\0\0\0\0\0", 12);
        CHECK(ldr_resolve(&fops, f, "f_chain", 0, 0, &va, &what) == 0);
        if (p) memcpy(p, "w2d\\x.y\0\0\0\0", 12);                  /* a path in a forwarder */
        CHECK(ldr_resolve(&fops, f, "f_chain", 0, 0, &va, &what) == LDR_INVALID_IMAGE_FORMAT);
    }
    reset();
}

/* A hostile import table: binding stays bounded (LDR_MAX_SLOTS). ndesc
 * descriptors (ncover inside the directory) share one table of nsym names. */
static int hostile(unsigned ndesc, unsigned ncover, unsigned nsym, int *n_gets) {
    reset();
    uint32_t st;
    struct ldr_mod *nt = f_get(0, 0, "ntdll.dll", &st);
    CHECK(nt != NULL);
    struct ldr_mod *m = &mods[nmods++];
    memset(m, 0, sizeof *m);
    strcpy(m->name, "hostile.exe");
    m->pe.size_of_image = 2u << 20;
    m->pe.dir[PE_DIR_IMPORT].rva = 0x1000;
    m->pe.dir[PE_DIR_IMPORT].size = 20 * ncover;
    m->view = calloc(1, m->pe.size_of_image);
    memcpy(m->view + 0x800, "ntdll.dll", 10);
    memcpy(m->view + 0x902, "NtClose", 8);
    for (unsigned i = 0; i < ndesc; i++) {
        put32(m->view + 0x1000 + 20 * i, 0x10000);
        put32(m->view + 0x1000 + 20 * i + 12, 0x800);
        put32(m->view + 0x1000 + 20 * i + 16, 0x100000);
    }
    for (unsigned k = 0; k < nsym; k++) put32(m->view + 0x10000 + 8 * k, 0x900);
    ldr_view_init(&m->v, m->name, m->view, &m->pe, 0x140000000ull);
    struct ldr_what what;
    get_calls = 0;
    int r = (int)ldr_bind(&fops, m, m->view, &m->pe, &what);
    *n_gets = get_calls;
    return r;
}
static void test_hostile(void) {
    int g;
    CHECK(hostile(1, 1, 1000, &g) == 0 && g == 1);
    CHECK(hostile(60, 60, 1000, &g) == 0 && g == 60);
    CHECK(hostile(100, 60, 1000, &g) == 0 && g == 60);                     /* only what the directory covers */
    CHECK(hostile(100, 100, 1000, &g) == (int)LDR_INVALID_IMAGE_FORMAT);   /* over LDR_MAX_SLOTS: refused */
    CHECK(hostile(1, 1, LDR_MAX_SLOTS - 1, &g) == 0);
    CHECK(hostile(2, 2, LDR_MAX_SLOTS / 2 + 1, &g) == (int)LDR_INVALID_IMAGE_FORMAT);
    reset();
}

/* Damaged import and export tables, under ASan: never a read outside a
 * view, never a write outside a module, always a clean answer. */
static uint64_t rng = 0x123456789abcdefull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }

static void fuzz(int rounds) {
    static const char *const victims[] = { "w2-load.exe", "w2a.dll", "w2d.dll", "w2fwd.dll", "w2e.dll", "w2-fwd.exe" };
    static const char *const roots[] = { "w2-load.exe", "w2-load.exe", "w2-load.exe", "w2-fwd.exe", "w2-fwd.exe", "w2-fwd.exe" };
    int ok = 0, refused = 0;
    for (int i = 0; i < rounds; i++) {
        int v = (int)(rnd() % 6);
        size_t len;
        const uint8_t *src = file_of(victims[v], &len);
        CHECK(src != NULL);
        if (!src) return;
        struct pe_image pe;
        if (pe_parse(src, len, &pe)) continue;
        uint8_t *f = malloc(len);
        memcpy(f, src, len);
        /* Aim at the import and export tables (through their file offsets). */
        int edits = 1 + (int)(rnd() % 4);
        for (int k = 0; k < edits; k++) {
            const struct pe_dir *d = &pe.dir[rnd() % 2 ? PE_DIR_IMPORT : PE_DIR_EXPORT];
            uint32_t at = 0;
            for (unsigned s = 0; s < pe.nsections; s++)
                if (d->size && d->rva >= pe.sec[s].rva && d->rva < pe.sec[s].rva + pe.sec[s].raw_size)
                    at = pe.sec[s].raw_off + (d->rva - pe.sec[s].rva) + rnd() % (d->size + 64);
            if (!at || at + 4 > len) at = rnd() % (uint32_t)len;
            if (rnd() % 3 == 0 && at + 4 <= len) {
                static const uint32_t vals[] = { 0, 1, 0xffffffffu, 0x80000000u, 0x1000, 0x7fffffff, 0x10 };
                put32(f + at, vals[rnd() % 7]);
            } else {
                f[at] ^= (uint8_t)(1u << (rnd() % 8));
            }
        }
        subst_name = victims[v];
        subst_file = f;
        subst_len = len;
        struct ldr_what what;
        uint32_t st = run(roots[v], &what);
        if (st) refused++;
        else ok++;
        CHECK(st == 0 || st == LDR_INVALID_IMAGE_FORMAT || st == LDR_DLL_NOT_FOUND || st == LDR_ENTRYPOINT_NOT_FOUND ||
              st == LDR_ORDINAL_NOT_FOUND || st == LDR_NO_MEMORY);
        subst_name = 0;
        free(f);
    }
    reset();
    printf("ldr fuzz: %d damaged tables, %d bound, %d refused\n", rounds, ok, refused);
}
#endif

int main(void) {
    test_names();
#ifdef WIN_DIR
    test_bind_real();
    test_refusals();
    test_hostile();
    fuzz(30000);
    for (int i = 0; i < ncache; i++) free(cache[i].b);
#endif
    CHECK_DONE("ldr");
}
