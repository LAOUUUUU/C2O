/* Host tests for the NT personality's image preparation
 * (packs/windows/nt/nt_image.c, W1): bases, binding the program's ntdll
 * imports, the loader entry, on our real ntdll.dll and W1 test programs
 * (build/win) and on hand-made image descriptions. Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "nt_image.h"
#include "nt_layout.h"

struct loaded {
    uint8_t *file, *view;
    size_t len;
    struct pe_image img;
};

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = (size_t)n;
    return b;
}

static int load(const char *name, struct loaded *l) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", WIN_DIR, name);
    memset(l, 0, sizeof *l);
    l->file = read_file(path, &l->len);
    if (!l->file || pe_parse(l->file, l->len, &l->img) != PE_OK) return -1;
    l->view = malloc(l->img.size_of_image);
    return pe_map(l->file, l->len, &l->img, l->view, l->img.size_of_image) == PE_OK ? 0 : -1;
}

static void unload(struct loaded *l) { free(l->file); free(l->view); }

static uint64_t get64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; }

/* Bind exe against ntdll as the kernel will (both relocated to the bases
 * given: the kernel picks them); then check every import slot
 * independently through the export table. */
static int prepare(struct loaded *exe, struct loaded *nt, uint64_t *eb, uint64_t *nb, const char **what) {
    if (pe_relocate(exe->view, exe->img.size_of_image, &exe->img, *eb) ||
        pe_relocate(nt->view, nt->img.size_of_image, &nt->img, *nb)) return 100;
    return nt_bind_imports(exe->view, &exe->img, nt->view, &nt->img, *nb, what);
}

static void check_slots(struct loaded *exe, struct loaded *nt, uint64_t nb) {
    struct pe_import_dll d;
    struct pe_import_sym s;
    struct pe_exports ex;
    struct pe_export e;
    int n = 0;
    CHECK(pe_exports(nt->view, nt->img.size_of_image, &nt->img, &ex) == PE_OK);
    for (unsigned i = 0; pe_import_dll(exe->view, exe->img.size_of_image, &exe->img, i, &d) == PE_OK; i++)
        for (unsigned k = 0; pe_import_sym(exe->view, exe->img.size_of_image, &d, k, &s) == PE_OK; k++) {
            CHECK(s.name && pe_export_by_name(nt->view, nt->img.size_of_image, &ex, s.name, 0, &e) == PE_OK);
            CHECK(get64(exe->view + s.iat_slot_rva) == nb + e.rva);
            n++;
        }
    CHECK(n == 2);   /* NtTerminateProcess, NtWriteFile */
}

static void test_real(void) {
    struct loaded nt, exe;
    uint64_t eb, nb, va;
    const char *what;
    CHECK(load("ntdll.dll", &nt) == 0);
    CHECK(nt_entry(nt.view, &nt.img, nt.img.image_base, &va) == NT_OK);
    CHECK(va == nt.img.image_base + 0x1000);    /* C2oLdrStart is ntdll's first function */

    /* Both at their preferred bases. */
    CHECK(load("w1/w1-hello.exe", &exe) == 0);
    eb = 0x140000000ull; nb = 0x180000000ull;
    CHECK(prepare(&exe, &nt, &eb, &nb, &what) == NT_OK);
    check_slots(&exe, &nt, nb);
    unload(&exe); unload(&nt);

    /* Both moved (as the kernel moves them when their places are taken). */
    CHECK(load("ntdll.dll", &nt) == 0);
    CHECK(load("w1/w1-reloc-nt.exe", &exe) == 0);
    eb = 0x180000000ull; nb = 0x7ffe00000000ull;
    CHECK(prepare(&exe, &nt, &eb, &nb, &what) == NT_OK);
    check_slots(&exe, &nt, nb);
    CHECK(nt_entry(nt.view, &nt.img, nb, &va) == NT_OK && va == nb + 0x1000);
    unload(&exe); unload(&nt);
    CHECK(load("ntdll.dll", &nt) == 0);
    CHECK(load("w1/w1-reloc-zero.exe", &exe) == 0);
    eb = 0x10000ull; nb = 0x20000ull;
    CHECK(prepare(&exe, &nt, &eb, &nb, &what) == NT_OK);
    check_slots(&exe, &nt, nb);
    unload(&exe);

    /* Import names are matched in any case; a missing symbol is named. */
    CHECK(load("w1/w1-hello.exe", &exe) == 0);
    struct pe_import_dll d;
    struct pe_import_sym s;
    CHECK(pe_import_dll(exe.view, exe.img.size_of_image, &exe.img, 0, &d) == PE_OK);
    memcpy((char *)d.name, "NTDLL.DLL", 9);
    eb = 0x140000000ull; nb = 0x180000000ull;
    CHECK(prepare(&exe, &nt, &eb, &nb, &what) == NT_OK);
    CHECK(pe_import_sym(exe.view, exe.img.size_of_image, &d, 1, &s) == PE_OK && s.name);
    ((char *)s.name)[2] = 'X';                 /* NtWriteFile -> NtXriteFile (or the other) */
    CHECK(prepare(&exe, &nt, &eb, &nb, &what) == NT_ESYM && what == s.name);
    unload(&exe);

    /* W0's hello.exe imports testdll.dll: refused in W1, the DLL named. */
    CHECK(load("hello.exe", &exe) == 0);
    CHECK(prepare(&exe, &nt, &eb, &nb, &what) == NT_EDLL && what && !strcmp(what, "testdll.dll"));
    unload(&exe);

    /* A DLL without C2oLdrStart. */
    struct loaded td;
    CHECK(load("testdll.dll", &td) == 0);
    CHECK(nt_entry(td.view, &td.img, td.img.image_base, &va) == NT_ENOENTRY);
    unload(&td);
    unload(&nt);
}

/* ---- UTF-8 to UTF-16 ---- */
static void test_utf16(void) {
    uint16_t u[16];
    CHECK(nt_utf16("abc", 3, u) == 3 && u[0] == 'a' && u[2] == 'c');
    CHECK(nt_utf16("\xc3\xa9", 2, u) == 1 && u[0] == 0x00e9);                 /* e acute */
    CHECK(nt_utf16("\xe2\x82\xac", 3, u) == 1 && u[0] == 0x20ac);             /* euro */
    CHECK(nt_utf16("\xf0\x9f\x98\x80", 4, u) == 2 && u[0] == 0xd83d && u[1] == 0xde00);
    CHECK(nt_utf16("\xff", 1, u) == 1 && u[0] == 0xfffd);                       /* not UTF-8 */
    CHECK(nt_utf16("\xc0\x80", 2, u) >= 1 && u[0] == 0xfffd);                  /* overlong NUL */
    CHECK(nt_utf16("\xe2\x82", 2, u) >= 1 && u[0] == 0xfffd);                  /* cut short */
    CHECK(nt_utf16("\xed\xa0\x80", 3, u) >= 1 && u[0] == 0xfffd);             /* a surrogate */
    CHECK(nt_utf16("\xf4\x90\x80\x80", 4, u) >= 1 && u[0] == 0xfffd);         /* past U+10FFFF */
    CHECK(nt_utf16("a\xe2\x82\xac" "b", 5, 0) == 3);                              /* counting only */
    CHECK(nt_utf16("", 0, u) == 0);
}

/* ---- the command line, checked with a parser written from Microsoft's
 * "Parsing C command-line arguments" rules (independent of nt_cmdline) ---- */
#define MAXA 16
static int parse_cmdline(const uint16_t *c, uint64_t n, char out[MAXA][256]) {
    int argc = 0;
    uint64_t i = 0;
    /* argv[0]: quotes group, no escapes. */
    int q = 0, len = 0;
    while (i < n && (q || (c[i] != ' ' && c[i] != '\t'))) {
        if (c[i] == '"') q = !q; else out[argc][len++] = (char)c[i];
        i++;
    }
    out[argc++][len] = 0;
    for (;;) {
        while (i < n && (c[i] == ' ' || c[i] == '\t')) i++;
        if (i >= n || argc == MAXA) return argc;
        len = 0; q = 0;
        while (i < n && (q || (c[i] != ' ' && c[i] != '\t'))) {
            if (c[i] == '\\') {
                uint64_t k = 0;
                while (i < n && c[i] == '\\') { k++; i++; }
                if (i < n && c[i] == '"') {
                    for (uint64_t j = 0; j < k / 2; j++) out[argc][len++] = '\\';
                    if (k % 2) { out[argc][len++] = '"'; i++; }
                } else {
                    for (uint64_t j = 0; j < k; j++) out[argc][len++] = '\\';
                }
                continue;
            }
            if (c[i] == '"') {
                if (q && i + 1 < n && c[i + 1] == '"') { out[argc][len++] = '"'; i += 2; continue; }
                q = !q; i++; continue;
            }
            out[argc][len++] = (char)c[i++];
        }
        out[argc++][len] = 0;
    }
}

static uint64_t widen(const char *s, uint16_t *u) { uint64_t n = 0; while (s[n]) { u[n] = (uint8_t)s[n]; n++; } return n; }

static void test_cmdline(void) {
    char got[MAXA][256];
    uint16_t c[4096];
    /* The parser itself, on the page's own examples. */
    static const char *const ex[][4] = {
        { "\"a b c\" d e", "a b c", "d", "e" },
        { "\"ab\\\"c\" \"\\\\\" d", "ab\"c", "\\", "d" },
        { "a\\\\\\b d\"e f\"g h", "a\\\\\\b", "de fg", "h" },
        { "a\\\\\\\"b c d", "a\\\"b", "c", "d" },
        { "a\\\\\\\\\"b c\" d e", "a\\\\b c", "d", "e" },
    };
    for (int t = 0; t < 5; t++) {
        uint16_t line[256];
        uint64_t n = widen("prog ", line);
        n += widen(ex[t][0], line + n);
        CHECK(parse_cmdline(line, n, got) == 4);
        for (int k = 1; k < 4; k++) CHECK_STR(got[k], ex[t][k]);
    }
    /* Ours: argv = { path } when there are no arguments. */
    struct nt_block_in in;
    memset(&in, 0, sizeof in);
    in.path = "/win/my prog.exe"; in.path_len = 16;
    uint64_t n = nt_cmdline(&in, c);
    CHECK(n == nt_cmdline(&in, 0));
    CHECK(parse_cmdline(c, n, got) == 1);
    CHECK_STR(got[0], "/win/my prog.exe");
    /* Random arguments of spaces, tabs, quotes, backslashes and letters
     * survive the round trip. */
    static const char alphabet[] = "ab \t\"\\\\x";
    uint32_t seed = 12345;
    for (int round = 0; round < 20000; round++) {
        char block[1024];
        uint64_t bl = 0;
        int argc = 1 + (int)((seed = seed * 1103515245 + 12345) >> 16) % 6;
        char want[MAXA][256];
        for (int a = 0; a < argc; a++) {
            int len = (int)((seed = seed * 1103515245 + 12345) >> 16) % 12;
            int w = 0;
            for (int k = 0; k < len; k++) {
                char ch = alphabet[((seed = seed * 1103515245 + 12345) >> 16) % (sizeof alphabet - 1)];
                if (a == 0 && ch == '"') ch = 'q';    /* argv[0] can't hold a quote */
                want[a][w++] = ch;
            }
            if (a == 0 && w == 0) want[a][w++] = 'p';
            want[a][w] = 0;
            memcpy(block + bl, want[a], (size_t)w + 1);
            bl += (uint64_t)w + 1;
        }
        in.args = block; in.args_len = bl;
        n = nt_cmdline(&in, c);
        int pc = parse_cmdline(c, n, got);
        int ok = pc == argc;
        for (int a = 0; ok && a < argc; a++) ok = !strcmp(got[a], want[a]);
        CHECK(ok);
        if (!ok) { fprintf(stderr, "  round %d failed\n", round); break; }
    }
}

/* ---- the PEB/TEB/parameters block ---- */
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void test_block(void) {
    struct nt_block_in in;
    memset(&in, 0, sizeof in);
    in.va = 0x50000000ull;
    in.exe_base = 0x140000000ull;
    in.path = "/win/w1/hello.exe"; in.path_len = 17;
    static const char args[] = "hello.exe\0two words\0";
    in.args = args; in.args_len = sizeof args - 1;
    in.stack_top = 0x7ffffff00000ull; in.stack_size = 0x100000;
    in.pid = 7;
    uint64_t size;
    CHECK(nt_block_size(&in, &size) == NT_OK && size % 0x1000 == 0 && size >= 0x4000);
    uint8_t *b = calloc(1, size);
    memset(b, 0xaa, size);
    CHECK(nt_build_block(&in, b, size - 1) == NT_E2BIG);           /* too small a buffer */
    CHECK(nt_build_block(&in, b, size) == NT_OK);
    const struct nt_peb *peb = (const void *)(b + NT_BLOCK_PEB);
    const struct nt_teb *teb = (const void *)(b + NT_BLOCK_TEB);
    const struct nt_process_parameters *pp = (const void *)(b + NT_BLOCK_PARAMS);
    CHECK(peb->image_base_address == in.exe_base && peb->being_debugged == 0);
    CHECK(peb->process_parameters == in.va + NT_BLOCK_PARAMS && peb->ldr == 0);
    CHECK(teb->tib.self == in.va + NT_BLOCK_TEB && teb->peb == in.va + NT_BLOCK_PEB);
    CHECK(teb->tib.stack_base == in.stack_top && teb->tib.stack_limit == in.stack_top - in.stack_size);
    CHECK(teb->client_id_process == 7 && teb->client_id_thread == 7 && teb->thread_local_storage == 0);
    CHECK(teb->last_error == 0 && teb->rest[0] == 0 && teb->rest[sizeof teb->rest - 1] == 0);
    CHECK(pp->standard_input == NT_HANDLE_STDIN && pp->standard_output == NT_HANDLE_STDOUT);
    CHECK(pp->standard_error == NT_HANDLE_STDERR);
    /* The strings: inside the block, after the parameters, NUL-terminated. */
    const struct nt_unicode_string *ip = &pp->image_path_name, *cl = &pp->command_line;
    CHECK(ip->length == 17 * 2 && ip->maximum_length == ip->length + 2);
    CHECK(ip->buffer >= in.va + NT_BLOCK_PARAMS + sizeof *pp && ip->buffer + ip->maximum_length <= in.va + size);
    const uint8_t *ips = b + (ip->buffer - in.va);
    CHECK(rd16(ips) == '/' && rd16(ips + 2 * 16) == 'e' && rd16(ips + 2 * 17) == 0);
    CHECK(cl->buffer + cl->maximum_length <= in.va + size && cl->maximum_length == cl->length + 2);
    char got[MAXA][256];
    uint16_t line[256];
    const uint8_t *cls = b + (cl->buffer - in.va);
    for (int i = 0; i < cl->length / 2; i++) line[i] = rd16(cls + 2 * i);
    CHECK(rd16(cls + cl->length) == 0);
    CHECK(parse_cmdline(line, cl->length / 2, got) == 2);
    CHECK_STR(got[0], "hello.exe");
    CHECK_STR(got[1], "two words");
    CHECK(b[size - 1] == 0);                                         /* padding zeroed, nothing left over */
    free(b);
    /* Too long: a path of 32,768 units. */
    static char longpath[40000];
    memset(longpath, 'a', sizeof longpath);
    in.path = longpath; in.path_len = NT_STRING_MAX + 1; in.args_len = 0;
    CHECK(nt_block_size(&in, &size) == NT_E2BIG);
    in.path_len = NT_STRING_MAX - 2;          /* fits as a path; the command line adds quotes? no spaces: fits */
    CHECK(nt_block_size(&in, &size) == NT_OK);
    /* The longest that fits: MaximumLength (the terminator too) must not wrap. */
    in.path_len = NT_STRING_MAX;
    CHECK(nt_block_size(&in, &size) == NT_OK);
    b = malloc(size);
    CHECK(nt_build_block(&in, b, size) == NT_OK);
    const struct nt_process_parameters *lp = (const void *)(b + NT_BLOCK_PARAMS);
    CHECK(lp->image_path_name.length == 2 * NT_STRING_MAX && lp->image_path_name.maximum_length == 2 * NT_STRING_MAX + 2);
    CHECK(lp->command_line.length == 2 * NT_STRING_MAX && lp->command_line.maximum_length == 2 * NT_STRING_MAX + 2);
    free(b);
    in.path_len = NT_STRING_MAX + 1;
    CHECK(nt_block_size(&in, &size) == NT_E2BIG);
    CHECK(0xFFFF >= 2 * NT_STRING_MAX + 2);
}

/* ---- a hostile import table: binding must stay bounded ---- */
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/* ndesc descriptors (the directory covering ncover of them), all sharing
 * one lookup table of nsym "NtClose" entries and one IAT. */
static int hostile(struct loaded *nt, unsigned ndesc, unsigned ncover, unsigned nsym) {
    struct loaded exe;
    CHECK(load("w1/w1-hello.exe", &exe) == 0);
    struct pe_image im = exe.img;
    unload(&exe);
    im.size_of_image = 2u << 20;
    im.dir[PE_DIR_IMPORT].rva = 0x1000;
    im.dir[PE_DIR_IMPORT].size = 20 * ncover;
    uint8_t *v = calloc(1, im.size_of_image);
    memcpy(v + 0x800, "ntdll.dll", 10);
    memcpy(v + 0x902, "NtClose", 8);
    for (unsigned i = 0; i < ndesc; i++) {
        put32(v + 0x1000 + 20 * i, 0x10000);         /* lookup table */
        put32(v + 0x1000 + 20 * i + 12, 0x800);      /* name */
        put32(v + 0x1000 + 20 * i + 16, 0x100000);   /* IAT, past the largest lookup table */
    }
    for (unsigned k = 0; k < nsym; k++) put32(v + 0x10000 + 8 * k, 0x900);
    const char *what;
    int r = nt_bind_imports(v, &im, nt->view, &nt->img, 0x180000000ull, &what);
    free(v);
    return r;
}

static void test_hostile(void) {
    struct loaded nt;
    CHECK(load("ntdll.dll", &nt) == 0);
    CHECK(hostile(&nt, 1, 1, 1000) == NT_OK);
    CHECK(hostile(&nt, 60, 60, 1000) == NT_OK);                    /* 60,000 slots */
    CHECK(hostile(&nt, 100, 60, 1000) == NT_OK);                   /* only the 60 the directory covers */
    CHECK(hostile(&nt, 100, 100, 1000) == NT_EMANY);               /* 100,000 slots: refused */
    CHECK(hostile(&nt, 1, 1, NT_MAX_IMPORTS) == NT_OK);
    CHECK(hostile(&nt, 2, 2, NT_MAX_IMPORTS / 2 + 1) == NT_EMANY);
    unload(&nt);
}

/* ---- the damaged copies the boot cases feed the kernel ---- */
static void test_bad(void) {
    static const struct { const char *name; int parse; int reloc; } bad[] = {
        { "w1/bad-trunc.exe", PE_EHEADER, 0 },     /* headers cut short */
        { "w1/bad-wx.exe", PE_EWX, 0 },
        { "w1/bad-x64.exe", PE_EMACHINE, 0 },
        { "w1/bad-reloc.exe", PE_OK, PE_ERELOC },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char path[256];
        size_t len;
        struct pe_image im;
        snprintf(path, sizeof path, "%s/%s", WIN_DIR, bad[i].name);
        uint8_t *f = read_file(path, &len);
        CHECK(f != NULL);
        if (!f) continue;
        int r = pe_parse(f, len, &im);
        CHECK(r == bad[i].parse);
        if (r == PE_OK) {
            uint8_t *v = malloc(im.size_of_image);
            CHECK(pe_map(f, len, &im, v, im.size_of_image) == PE_OK);
            CHECK(pe_relocate(v, im.size_of_image, &im, 0x140000000ull) == bad[i].reloc);
            free(v);
        }
        free(f);
    }
}

int main(void) {
    test_real();
    test_utf16();
    test_cmdline();
    test_block();
    test_bad();
    test_hostile();
    CHECK_DONE("ntimage");
}
