/* The pure part of our ntdll's loader (W2). See ldr_core.h for the
 * contract and its sources. Our own code. */
#include "ldr_core.h"

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

/* ---- names ---- */

int ldr_name_eq(const char *a, const char *b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) == lower(*b);
}

const char *ldr_basename(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

int ldr_has_dir(const char *name) { return ldr_basename(name) != name; }

int ldr_dll_name(const char *name, int low, char *out, size_t cap) {
    size_t n = 0;
    while (name[n]) n++;
    const char *base = ldr_basename(name);
    if (!*base || !cap) return -1;
    int dot = 0;
    for (const char *p = base; *p; p++) dot |= *p == '.';
    size_t keep = n, add = 0;
    if (name[n - 1] == '.') keep = n - 1;      /* "x." : no extension */
    else if (!dot) add = 4;                    /* "x" -> "x.dll" */
    if (keep == (size_t)(base - name)) return -1;   /* only "." left */
    if (keep + add + 1 > cap) return -1;
    for (size_t i = 0; i < keep; i++) out[i] = low ? lower(name[i]) : name[i];
    if (add) { out[keep] = '.'; out[keep + 1] = 'd'; out[keep + 2] = 'l'; out[keep + 3] = 'l'; }
    out[keep + add] = 0;
    return (int)(keep + add);
}

int ldr_utf8(const uint16_t *s, size_t n, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (s[i + 1] - 0xdc00);
            i++;
        } else if (c >= 0xd800 && c < 0xe000) {
            c = 0xfffd;                         /* a lone surrogate */
        }
        uint8_t b[4];
        size_t k;
        if (c < 0x80) { b[0] = (uint8_t)c; k = 1; }
        else if (c < 0x800) { b[0] = (uint8_t)(0xc0 | c >> 6); b[1] = (uint8_t)(0x80 | (c & 0x3f)); k = 2; }
        else if (c < 0x10000) {
            b[0] = (uint8_t)(0xe0 | c >> 12); b[1] = (uint8_t)(0x80 | ((c >> 6) & 0x3f)); b[2] = (uint8_t)(0x80 | (c & 0x3f));
            k = 3;
        } else {
            b[0] = (uint8_t)(0xf0 | c >> 18); b[1] = (uint8_t)(0x80 | ((c >> 12) & 0x3f));
            b[2] = (uint8_t)(0x80 | ((c >> 6) & 0x3f)); b[3] = (uint8_t)(0x80 | (c & 0x3f));
            k = 4;
        }
        if (o + k + 1 > cap) return -1;
        for (size_t j = 0; j < k; j++) out[o++] = (char)b[j];
    }
    if (o + 1 > cap) return -1;
    out[o] = 0;
    return (int)o;
}

int ldr_utf16(const char *s, size_t n, uint16_t *out, size_t cap) {
    const uint8_t *u = (const uint8_t *)s;
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        uint32_t c = u[i], need, min;
        if (c < 0x80) { need = 0; min = 0; }
        else if ((c & 0xe0) == 0xc0) { need = 1; min = 0x80; c &= 0x1f; }
        else if ((c & 0xf0) == 0xe0) { need = 2; min = 0x800; c &= 0x0f; }
        else if ((c & 0xf8) == 0xf0) { need = 3; min = 0x10000; c &= 0x07; }
        else { need = 0; min = 0; c = 0xfffd; }
        size_t j = 1;
        for (; j <= need && i + j < n && (u[i + j] & 0xc0) == 0x80; j++) c = c << 6 | (u[i + j] & 0x3f);
        if (j <= need || c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;
        i += j;
        if (c >= 0x10000) {
            if (o + 2 > cap) return -1;
            out[o++] = (uint16_t)(0xd800 + ((c - 0x10000) >> 10));
            out[o++] = (uint16_t)(0xdc00 + ((c - 0x10000) & 0x3ff));
        } else {
            if (o + 1 > cap) return -1;
            out[o++] = (uint16_t)c;
        }
    }
    return (int)o;
}

/* ---- API sets ---- */

int ldr_is_apiset(const char *n) {
    return (lower(n[0]) == 'a' && lower(n[1]) == 'p' && lower(n[2]) == 'i' && n[3] == '-') ||
           (lower(n[0]) == 'e' && lower(n[1]) == 'x' && lower(n[2]) == 't' && n[3] == '-');
}

/* C2O's contract table. Hosts arrive with the DLLs that implement them
 * (kernelbase in W3); until then only our own test contract is here. */
static const struct { const char *contract, *host; } apisets[] = {
    { "ext-c2o-w2test-l1-1", "w2-apihost.dll" },   /* tests/boot/cases.d/win.sh */
};

const char *ldr_apiset_host(const char *name) {
    if (!ldr_is_apiset(name)) return 0;
    char key[LDR_NAME_MAX];
    size_t n = 0;
    for (; name[n]; n++) {
        if (n + 1 >= sizeof key) return 0;
        key[n] = lower(name[n]);
    }
    key[n] = 0;
    if (n > 4 && key[n - 4] == '.' && key[n - 3] == 'd' && key[n - 2] == 'l' && key[n - 1] == 'l') key[n -= 4] = 0;
    /* drop the last "-<digits>" (the minor version) */
    size_t dash = n;
    while (dash > 0 && key[dash - 1] != '-') dash--;
    int digits = dash > 0 && dash < n;
    for (size_t i = dash; digits && i < n; i++) digits = key[i] >= '0' && key[i] <= '9';
    if (digits) key[dash - 1] = 0;
    for (unsigned i = 0; i < sizeof apisets / sizeof *apisets; i++) {
        const char *a = apisets[i].contract, *b = key;
        while (*a && *a == *b) { a++; b++; }
        if (!*a && !*b) return apisets[i].host;
    }
    return 0;
}

/* ---- forwarders ---- */

int ldr_forwarder(const char *fwd, char *dll, size_t cap, const char **sym, uint32_t *ordinal) {
    const char *dot = 0;
    for (const char *p = fwd; *p; p++)
        if (*p == '.') dot = p;
    if (!dot || dot == fwd || !dot[1]) return -1;
    size_t n = (size_t)(dot - fwd);
    char part[LDR_NAME_MAX];
    if (n + 1 > sizeof part) return -1;
    for (size_t i = 0; i < n; i++) part[i] = fwd[i];
    part[n] = 0;
    if (ldr_has_dir(part) || ldr_dll_name(part, 0, dll, cap) < 0) return -1;
    *sym = 0;
    *ordinal = 0;
    if (dot[1] == '#') {
        uint32_t v = 0;
        const char *p = dot + 2;
        if (!*p) return -1;
        for (; *p; p++) {
            if (*p < '0' || *p > '9') return -1;
            v = v * 10 + (uint32_t)(*p - '0');
            if (v > 0xffff) return -1;
        }
        *ordinal = v;
        return 0;
    }
    *sym = dot + 1;
    return 0;
}

/* ---- exports and binding ---- */

int ldr_view_init(struct ldr_view *v, const char *name, const uint8_t *view, const struct pe_image *pe, uint64_t base) {
    v->name = name;
    v->view = view;
    v->size = pe->size_of_image;
    v->base = base;
    v->has_exports = 0;
    if (!pe->dir[PE_DIR_EXPORT].size) return 0;
    if (pe_exports(view, pe->size_of_image, pe, &v->ex) != PE_OK) return -1;
    v->has_exports = 1;
    return 0;
}

/* Bounded string copy (a name read from an image): 0, or -1 if too long. */
static int copy_name(char *d, size_t cap, const char *s) {
    size_t i = 0;
    for (; s[i]; i++) {
        if (i + 1 >= cap) return -1;
        d[i] = s[i];
    }
    d[i] = 0;
    return 0;
}

static void say(struct ldr_what *w, const char *dll, const char *sym, uint32_t ordinal) {
    if (!w) return;
    size_t o = 0, cap = sizeof w->text;
    for (const char *p = dll ? dll : "?"; *p && o + 1 < cap; p++) w->text[o++] = *p;
    if (sym || ordinal) {
        if (o + 1 < cap) w->text[o++] = '!';
        if (sym) {
            for (const char *p = sym; *p && o + 1 < cap; p++) w->text[o++] = *p;
        } else {
            char num[8];
            int k = 0;
            do num[k++] = (char)('0' + ordinal % 10); while ((ordinal /= 10) && k < 7);
            if (o + 1 < cap) w->text[o++] = '#';
            while (k && o + 1 < cap) w->text[o++] = num[--k];
        }
    }
    w->text[o] = 0;
}

uint32_t ldr_resolve(const struct ldr_ops *o, struct ldr_mod *m, const char *name, uint16_t hint, uint32_t ordinal,
                     uint64_t *va, struct ldr_what *what) {
    char sym[LDR_NAME_MAX], fwd[LDR_NAME_MAX], dll[LDR_NAME_MAX];
    int by_name = name != 0;
    if (by_name && copy_name(sym, sizeof sym, name)) return LDR_INVALID_IMAGE_FORMAT;
    struct ldr_mod *cur = m;
    for (int hop = 0; hop <= LDR_FORWARD_MAX; hop++) {
        const struct ldr_view *v = o->view(o->ctx, cur);
        struct pe_export e;
        int r = !v->has_exports ? PE_ENOTFOUND
              : by_name ? pe_export_by_name(v->view, v->size, &v->ex, sym, hint, &e)
                        : pe_export_by_ordinal(v->view, v->size, &v->ex, ordinal, &e);
        if (r) {
            say(what, v->name, by_name ? sym : 0, ordinal);
            if (r != PE_ENOTFOUND && r != PE_END) return LDR_INVALID_IMAGE_FORMAT;
            return by_name ? LDR_ENTRYPOINT_NOT_FOUND : LDR_ORDINAL_NOT_FOUND;
        }
        if (!e.forwarder) {
            *va = v->base + e.rva;
            return LDR_SUCCESS;
        }
        /* "DLL.name" / "DLL.#n": copied out of the image before use. */
        const char *fs;
        uint32_t ford;
        if (copy_name(fwd, sizeof fwd, e.forwarder) || ldr_forwarder(fwd, dll, sizeof dll, &fs, &ford)) {
            say(what, v->name, e.forwarder, 0);
            return LDR_INVALID_IMAGE_FORMAT;
        }
        uint32_t st;
        struct ldr_mod *next = o->get(o->ctx, cur, dll, &st);
        if (!next) {
            say(what, dll, 0, 0);
            return st;
        }
        cur = next;
        by_name = fs != 0;
        if (by_name && copy_name(sym, sizeof sym, fs)) return LDR_INVALID_IMAGE_FORMAT;
        ordinal = ford;
        hint = 0;
    }
    say(what, o->view(o->ctx, cur)->name, by_name ? sym : "forwarder loop", by_name ? 0 : ordinal);
    return by_name ? LDR_ENTRYPOINT_NOT_FOUND : LDR_ORDINAL_NOT_FOUND;
}

uint32_t ldr_bind(const struct ldr_ops *o, struct ldr_mod *m, const uint8_t *view, const struct pe_image *pe,
                  struct ldr_what *what) {
    size_t size = pe->size_of_image;
    uint64_t base = o->view(o->ctx, m)->base;
    uint32_t slots = 0;
    char dllname[LDR_NAME_MAX], symname[LDR_NAME_MAX];
    /* Only the descriptors the directory's size covers (a table running on
     * past it, to a terminator far away, is not read). */
    unsigned ndesc = pe->dir[PE_DIR_IMPORT].size / 20;
    for (unsigned i = 0;; i++) {
        struct pe_import_dll dll;
        int r = i < ndesc ? pe_import_dll(view, size, pe, i, &dll) : PE_END;
        if (r == PE_END) return LDR_SUCCESS;
        if (r || copy_name(dllname, sizeof dllname, dll.name) || ++slots > LDR_MAX_SLOTS) {
            say(what, o->view(o->ctx, m)->name, "import table", 0);
            return LDR_INVALID_IMAGE_FORMAT;
        }
        uint32_t st;
        struct ldr_mod *dep = o->get(o->ctx, m, dllname, &st);
        if (!dep) {
            say(what, dllname, 0, 0);
            return st;
        }
        for (unsigned k = 0;; k++) {
            struct pe_import_sym sym;
            r = pe_import_sym(view, size, &dll, k, &sym);
            if (r == PE_END) break;
            if (r || (sym.name && copy_name(symname, sizeof symname, sym.name)) || ++slots > LDR_MAX_SLOTS) {
                say(what, dllname, "import table", 0);
                return LDR_INVALID_IMAGE_FORMAT;
            }
            uint64_t va;
            st = ldr_resolve(o, dep, sym.name ? symname : 0, sym.name ? sym.hint : 0, sym.name ? 0 : sym.hint, &va, what);
            if (st) return st;
            if (o->write(o->ctx, base + sym.iat_slot_rva, va)) {
                say(what, dllname, "import slot", 0);
                return LDR_INVALID_IMAGE_FORMAT;
            }
        }
    }
}

int ldr_delay_slot(const uint8_t *view, const struct pe_image *pe, uint32_t desc_rva, uint32_t slot_rva,
                   struct ldr_delay *out) {
    const struct pe_dir *d = &pe->dir[PE_DIR_DELAY_IMPORT];
    if (desc_rva < d->rva || desc_rva - d->rva >= d->size || (desc_rva - d->rva) % 32) return -1;
    if (pe_delay_dll(view, pe->size_of_image, pe, (desc_rva - d->rva) / 32, &out->dll) != PE_OK) return -1;
    if (slot_rva < out->dll.iat_rva || (slot_rva - out->dll.iat_rva) % 8) return -1;
    uint32_t idx = (slot_rva - out->dll.iat_rva) / 8;
    if (idx >= LDR_MAX_SLOTS) return -1;
    /* No terminator before it: the slot really belongs to this DLL. */
    for (uint32_t k = 0; k <= idx; k++)
        if (pe_import_sym(view, pe->size_of_image, &out->dll, k, &out->sym) != PE_OK) return -1;
    return 0;
}
