/* NT image preparation (W1). See nt_image.h. Our own code. */
#include "nt_image.h"
#include "nt_layout.h"

/* ASCII case-insensitive equality, as Windows compares DLL names. */
static int same_dll(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

int nt_bind_imports(uint8_t *exe_view, const struct pe_image *exe, const uint8_t *nt_view,
                    const struct pe_image *nt, uint64_t nt_base, const char **what) {
    struct pe_exports ex;
    struct pe_import_dll d;
    struct pe_import_sym s;
    struct pe_export e;
    size_t elen = exe->size_of_image, nlen = nt->size_of_image;
    *what = 0;
    int r = pe_exports(nt_view, nlen, nt, &ex);
    if (r && r != PE_END) return NT_EPE;
    int have_exports = r == PE_OK;
    uint32_t ndesc = exe->dir[PE_DIR_IMPORT].size / 20, slots = 0;
    for (unsigned i = 0;; i++) {
        r = i < ndesc ? pe_import_dll(exe_view, elen, exe, i, &d) : PE_END;
        if (r == PE_END) return NT_OK;
        if (r) return NT_EPE;
        if (!same_dll(d.name, "ntdll.dll")) { *what = d.name; return NT_EDLL; }
        for (unsigned k = 0;; k++) {
            r = pe_import_sym(exe_view, elen, &d, k, &s);
            if (r == PE_END) break;
            if (r) return NT_EPE;
            if (++slots > NT_MAX_IMPORTS) return NT_EMANY;
            r = !have_exports ? PE_ENOTFOUND
                : s.name ? pe_export_by_name(nt_view, nlen, &ex, s.name, s.hint, &e)
                         : pe_export_by_ordinal(nt_view, nlen, &ex, s.hint, &e);
            if (r || e.forwarder) { *what = s.name; return NT_ESYM; }
            put64(exe_view + s.iat_slot_rva, nt_base + e.rva);
        }
    }
}

int nt_entry(const uint8_t *nt_view, const struct pe_image *nt, uint64_t nt_base, uint64_t *va) {
    struct pe_exports ex;
    struct pe_export e;
    *va = 0;
    if (pe_exports(nt_view, nt->size_of_image, nt, &ex) != PE_OK) return NT_ENOENTRY;
    if (pe_export_by_name(nt_view, nt->size_of_image, &ex, "C2oLdrStart", 0, &e) != PE_OK || e.forwarder)
        return NT_ENOENTRY;
    /* It must be code. */
    for (unsigned i = 0; i < nt->nsections && i < PE_MAX_SECTIONS; i++) {
        const struct pe_section *sec = &nt->sec[i];
        if (e.rva >= sec->rva && e.rva - sec->rva < sec->vsize && (sec->prot & PE_PROT_X)) {
            *va = nt_base + e.rva;
            return NT_OK;
        }
    }
    return NT_ENOENTRY;
}

/* ---- UTF-8 to UTF-16 (RFC 3629 decoding; anything invalid is U+FFFD) ---- */
uint64_t nt_utf16(const char *str, uint64_t n, uint16_t *out) {
    const uint8_t *s = (const uint8_t *)str;
    uint64_t i = 0, u = 0;
    while (i < n) {
        uint32_t c = s[i], cp = 0xfffd;
        unsigned need = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 9;
        uint64_t step = 1;
        if (need == 0) {
            cp = c;
        } else if (need <= 3) {
            uint32_t v = c & (0x3fu >> need);
            unsigned k;
            for (k = 1; k <= need && i + k < n && (s[i + k] & 0xc0) == 0x80; k++) v = v << 6 | (s[i + k] & 0x3f);
            if (k == need + 1) {
                static const uint32_t min[4] = { 0, 0x80, 0x800, 0x10000 };
                if (v >= min[need] && v <= 0x10ffff && (v < 0xd800 || v > 0xdfff)) { cp = v; step = need + 1; }
                else step = need + 1;            /* overlong, a surrogate, too big: one U+FFFD */
            } else {
                step = k;                        /* cut short: skip what was read */
            }
        }
        if (cp >= 0x10000) {
            if (out) { out[u] = (uint16_t)(0xd800 + ((cp - 0x10000) >> 10)); out[u + 1] = (uint16_t)(0xdc00 + ((cp - 0x10000) & 0x3ff)); }
            u += 2;
        } else {
            if (out) out[u] = (uint16_t)cp;
            u += 1;
        }
        i += step;
    }
    return u;
}

/* ---- the command line ---- */
static uint64_t put_unit(uint16_t *out, uint64_t at, uint16_t c) { if (out) out[at] = c; return at + 1; }

/* One argument, in UTF-16, quoted when needed (Microsoft's rules: a run of
 * backslashes is literal unless a quote follows; then each pair is one
 * backslash and an odd one escapes the quote). */
static uint64_t put_arg(uint16_t *out, uint64_t at, const char *a, uint64_t len, int first) {
    int quote = len == 0;
    for (uint64_t i = 0; i < len; i++)
        if (a[i] == ' ' || a[i] == '\t' || a[i] == '"') quote = 1;
    if (first) {
        /* argv[0]: quotes only group; there's no way to write a quote. */
        if (quote) at = put_unit(out, at, '"');
        for (uint64_t i = 0; i < len;) {
            uint64_t j = i;
            while (j < len && a[j] != '"') j++;
            uint64_t u = nt_utf16(a + i, j - i, out ? out + at : 0);
            at += u;
            i = j + (j < len);
        }
        if (quote) at = put_unit(out, at, '"');
        return at;
    }
    if (!quote) return at + nt_utf16(a, len, out ? out + at : 0);
    at = put_unit(out, at, '"');
    for (uint64_t i = 0; i < len;) {
        uint64_t k = 0;
        while (i + k < len && a[i + k] == '\\') k++;
        if (i + k == len) {                      /* before the closing quote: double them */
            for (uint64_t j = 0; j < 2 * k; j++) at = put_unit(out, at, '\\');
            i += k;
        } else if (a[i + k] == '"') {            /* before a quote: double them, escape the quote */
            for (uint64_t j = 0; j < 2 * k + 1; j++) at = put_unit(out, at, '\\');
            at = put_unit(out, at, '"');
            i += k + 1;
        } else if (k) {                          /* elsewhere: literal */
            for (uint64_t j = 0; j < k; j++) at = put_unit(out, at, '\\');
            i += k;
        } else {
            uint64_t j = i;
            while (j < len && a[j] != '\\' && a[j] != '"') j++;
            at += nt_utf16(a + i, j - i, out ? out + at : 0);
            i = j;
        }
    }
    return put_unit(out, at, '"');
}

uint64_t nt_cmdline(const struct nt_block_in *in, uint16_t *out) {
    if (!in->args_len) return put_arg(out, 0, in->path, in->path_len, 1);
    uint64_t at = 0, i = 0;
    int first = 1;
    while (i < in->args_len) {
        uint64_t j = i;
        while (j < in->args_len && in->args[j]) j++;
        if (!first) at = put_unit(out, at, ' ');
        at = put_arg(out, at, in->args + i, j - i, first);
        first = 0;
        i = j + 1;
    }
    return at;
}

/* ---- the PEB/TEB/parameters block ---- */
#define PAGE 0x1000ull

static uint64_t strings_at(void) { return NT_BLOCK_PARAMS + ((sizeof(struct nt_process_parameters) + 15) & ~15ull); }

int nt_block_size(const struct nt_block_in *in, uint64_t *size) {
    uint64_t p = nt_utf16(in->path, in->path_len, 0), c = nt_cmdline(in, 0);
    *size = 0;
    if (p > NT_STRING_MAX || c > NT_STRING_MAX) return NT_E2BIG;
    uint64_t end = strings_at() + 2 * (p + 1) + 2 * (c + 1);
    *size = (end + PAGE - 1) & ~(PAGE - 1);
    return NT_OK;
}

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* A UNICODE_STRING at off in the block pointing at units written at *at. */
static void set_string(uint8_t *b, const struct nt_block_in *in, struct nt_unicode_string *us, uint64_t *at,
                       const uint16_t *units, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) wr16(b + *at + 2 * i, units[i]);
    wr16(b + *at + 2 * n, 0);
    us->length = (uint16_t)(2 * n);
    us->maximum_length = (uint16_t)(2 * n + 2);
    us->buffer = in->va + *at;
    *at += 2 * n + 2;
}

int nt_build_block(const struct nt_block_in *in, uint8_t *out, uint64_t out_len) {
    uint64_t size;
    int r = nt_block_size(in, &size);
    if (r) return r;
    if (out_len < size) return NT_E2BIG;
    for (uint64_t i = 0; i < out_len; i++) out[i] = 0;
    struct nt_peb *peb = (struct nt_peb *)(out + NT_BLOCK_PEB);
    struct nt_teb *teb = (struct nt_teb *)(out + NT_BLOCK_TEB);
    struct nt_process_parameters *pp = (struct nt_process_parameters *)(out + NT_BLOCK_PARAMS);
    peb->image_base_address = in->exe_base;
    peb->process_parameters = in->va + NT_BLOCK_PARAMS;
    teb->tib.self = in->va + NT_BLOCK_TEB;
    teb->tib.stack_base = in->stack_top;
    teb->tib.stack_limit = in->stack_top - in->stack_size;
    teb->client_id_process = in->pid;
    teb->client_id_thread = in->pid;              /* one thread per process for now */
    teb->peb = in->va + NT_BLOCK_PEB;
    pp->maximum_length = pp->length = sizeof *pp;
    pp->flags = 1;                    /* RTL_USER_PROC_PARAMS_NORMALIZED: the pointers are addresses */
    pp->standard_input = NT_HANDLE_STDIN;
    pp->standard_output = NT_HANDLE_STDOUT;
    pp->standard_error = NT_HANDLE_STDERR;
    /* The strings are converted straight into the block's string area,
     * then described (set_string copies units in place: same address). */
    uint64_t at = strings_at();
    uint16_t *path = (uint16_t *)(void *)(out + at);
    uint64_t pn = nt_utf16(in->path, in->path_len, path);
    set_string(out, in, &pp->image_path_name, &at, path, pn);
    uint16_t *cmd = (uint16_t *)(void *)(out + at);
    uint64_t cn = nt_cmdline(in, cmd);
    set_string(out, in, &pp->command_line, &at, cmd, cn);
    return NT_OK;
}
