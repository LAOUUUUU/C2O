/* PE32+ images for ARM64: a pure parser. See pe.h for the contract and the
 * sources it was written from (Microsoft's PE Format and ARM64 exception
 * handling pages). Our own code. */
#include "pe.h"

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static void zero(void *p, size_t n) { uint8_t *b = p; while (n--) *b++ = 0; }

#define DOS_HEADER 64     /* e_lfanew sits at 0x3c inside it */

/* e_lfanew: past the DOS header, 4-aligned, not absurdly far. Our policy:
 * the spec only says the offset is stored at 0x3c. */
static int lfanew_ok(uint32_t off) {
    return off >= DOS_HEADER && (off & 3) == 0 && off <= PE_LFANEW_MAX;
}

int pe_probe(const void *head, size_t len) {
    const uint8_t *h = head;
    if (!h || len < DOS_HEADER) return 0;
    return h[0] == 'M' && h[1] == 'Z' && lfanew_ok(rd32(h + 0x3c));
}

/* COFF file header (20 bytes) and PE32+ optional header offsets. */
#define COFF_SIZE 20
#define OPT_FIXED 112          /* PE32+ optional header up to the directories */
#define SECTION_SIZE 40

static uint8_t prot_of(uint32_t flags) {
    return (uint8_t)(((flags & PE_SCN_MEM_READ) ? PE_PROT_R : 0) |
                     ((flags & PE_SCN_MEM_WRITE) ? PE_PROT_W : 0) |
                     ((flags & PE_SCN_MEM_EXECUTE) ? PE_PROT_X : 0));
}

static int pow2(uint32_t v) { return v && !(v & (v - 1)); }

/* mapped: the buffer is an image view (section data at its RVA), not a file.
 * avail: the bytes of file in hand (headers are read only from these);
 * len: the whole file's length (section data and certificates are checked
 * against it). pe_parse and pe_parse_view have both equal. */
static int parse(const void *file, size_t avail, size_t len, struct pe_image *img, int mapped) {
    const uint8_t *f = file;
    zero(img, sizeof *img);
    if (avail > len) return PE_EVIEW;
    if (!f || avail < DOS_HEADER) return PE_ESHORT;
    if (f[0] != 'M' || f[1] != 'Z') return PE_EMAGIC;
    uint32_t pe = rd32(f + 0x3c);
    if (!lfanew_ok(pe)) return PE_EMAGIC;
    /* Signature, COFF header and the fixed part of the optional header. */
    if ((uint64_t)pe + 4 + COFF_SIZE + OPT_FIXED > avail) return PE_ESHORT;
    if (f[pe] != 'P' || f[pe + 1] != 'E' || f[pe + 2] || f[pe + 3]) return PE_EMAGIC;
    const uint8_t *coff = f + pe + 4, *opt = coff + COFF_SIZE;
    img->machine = rd16(coff);
    if (img->machine != PE_MACHINE_ARM64) return PE_EMACHINE;
    img->characteristics = rd16(coff + 18);
    if (rd16(opt) != 0x20b || !(img->characteristics & PE_FILE_EXECUTABLE)) return PE_ECLASS;
    unsigned nsec = rd16(coff + 2), opt_size = rd16(coff + 16);
    /* The spec defines 16 directories; more is refused (our policy), and
     * those present must fit in the optional header. */
    uint32_t ndirs = rd32(opt + 108);
    if (ndirs > PE_DIR_COUNT || opt_size < OPT_FIXED + 8 * ndirs) return PE_EHEADER;
    if (nsec == 0 || nsec > PE_MAX_SECTIONS) return PE_ESECTION;
    uint64_t table = (uint64_t)pe + 4 + COFF_SIZE + opt_size, table_end = table + (uint64_t)SECTION_SIZE * nsec;
    if (table_end > avail) return PE_ESHORT;

    img->entry_rva = rd32(opt + 16);
    img->image_base = rd64(opt + 24);
    img->section_align = rd32(opt + 32);
    img->file_align = rd32(opt + 36);
    img->size_of_image = rd32(opt + 56);
    img->size_of_headers = rd32(opt + 60);
    img->subsystem = rd16(opt + 68);
    img->dll_characteristics = rd16(opt + 70);
    img->stack_reserve = rd64(opt + 72);
    img->stack_commit = rd64(opt + 80);
    img->heap_reserve = rd64(opt + 88);
    img->heap_commit = rd64(opt + 96);
    /* Alignment: sections on whole pages (we map with page protections),
     * file alignment a power of 2 in [512, 64K] and no larger. */
    uint32_t sa = img->section_align, fa = img->file_align;
    if (!pow2(sa) || sa < PE_PAGE || !pow2(fa) || fa < 512 || fa > 0x10000 || fa > sa) return PE_EHEADER;
    if (img->image_base & 0xffff) return PE_EHEADER;
    uint32_t size = img->size_of_image;
    if (!size || size > PE_IMAGE_MAX || (size & (sa - 1))) return PE_EHEADER;
    if (img->image_base + size < img->image_base) return PE_EHEADER;
    uint32_t hdr = img->size_of_headers;
    if (hdr < table_end || (hdr & (fa - 1)) || hdr > avail) return PE_EHEADER;
    /* A commit larger than its reserve is clamped to it (not refused). */
    if (img->stack_commit > img->stack_reserve) img->stack_commit = img->stack_reserve;
    if (img->heap_commit > img->heap_reserve) img->heap_commit = img->heap_reserve;

    const uint8_t *st = f + table;
    img->nsections = nsec;
    uint64_t next = hdr;                       /* the lowest RVA the next section may use */
    for (unsigned i = 0; i < nsec; i++) {
        const uint8_t *s = st + SECTION_SIZE * i;
        struct pe_section *sec = &img->sec[i];
        for (int k = 0; k < 8; k++) sec->name[k] = (char)s[k];
        uint32_t vsize = rd32(s + 8), rva = rd32(s + 12), raw_size = rd32(s + 16), raw_off = rd32(s + 20);
        sec->flags = rd32(s + 36);
        if (!vsize) vsize = raw_size;          /* older linkers: the raw size is the size */
        if (!vsize) return PE_ESECTION;
        /* Ascending, never sharing a page with the headers or the section
         * before (the spec asks for adjacent; we allow gaps), inside the image. */
        if ((rva & (sa - 1)) || rva < next) return PE_ESECTION;
        uint64_t end = (uint64_t)rva + vsize;
        if (end > size) return PE_ESECTION;
        next = (end + sa - 1) & ~(uint64_t)(sa - 1);
        /* Only min(raw, virtual) bytes come from the file; in a view the
         * whole section is already at its RVA. */
        uint32_t copy = raw_size < vsize ? raw_size : vsize;
        if (mapped) {
            copy = vsize;
            raw_off = rva;
        } else if (copy) {
            if (raw_off & (fa - 1)) return PE_ESECTION;
            if ((uint64_t)raw_off + copy > len) return PE_ESECTION;
        } else {
            raw_off = 0;
        }
        if ((sec->flags & PE_SCN_MEM_WRITE) && (sec->flags & PE_SCN_MEM_EXECUTE)) return PE_EWX;
        sec->rva = rva;
        sec->vsize = vsize;
        sec->raw_off = raw_off;
        sec->raw_size = copy;
        sec->prot = prot_of(sec->flags);
    }

    /* The entry point lies in an executable section (only a DLL may have none). */
    if (img->entry_rva || !(img->characteristics & PE_FILE_DLL)) {
        int found = 0;
        for (unsigned i = 0; i < nsec; i++) {
            const struct pe_section *sec = &img->sec[i];
            if (img->entry_rva >= sec->rva && img->entry_rva - sec->rva < sec->vsize)
                found = (sec->prot & PE_PROT_X) != 0;
        }
        if (!found) return PE_EENTRY;
    }

    /* Data directories: inside the image (the certificate table is a file
     * range, inside the file). Size 0 means absent. */
    for (unsigned d = 0; d < ndirs; d++) {
        uint32_t rva = rd32(opt + OPT_FIXED + 8 * d), dsize = rd32(opt + OPT_FIXED + 8 * d + 4);
        if (!dsize || (mapped && d == PE_DIR_SECURITY)) continue;   /* certificates aren't mapped */
        uint64_t limit = d == PE_DIR_SECURITY ? len : size;
        if ((uint64_t)rva + dsize > limit) return PE_EDIR;
        img->dir[d].rva = rva;
        img->dir[d].size = dsize;
    }
    return PE_OK;
}

/* Public entry points: img is all zero unless the image was accepted. */
int pe_parse(const void *file, size_t len, struct pe_image *img) {
    int r = parse(file, len, len, img, 0);
    if (r) zero(img, sizeof *img);
    return r;
}

int pe_parse_head(const void *head, size_t head_len, uint64_t file_len, struct pe_image *img) {
    int r = file_len > (size_t)-1 ? PE_EHEADER : parse(head, head_len, (size_t)file_len, img, 0);
    if (r) zero(img, sizeof *img);
    return r;
}

int pe_parse_view(const void *view, size_t view_len, struct pe_image *img) {
    int r = parse(view, view_len, view_len, img, 1);
    if (r) zero(img, sizeof *img);
    return r;
}

int pe_movable(const struct pe_image *img) {
    if (img->characteristics & PE_FILE_RELOCS_STRIPPED) return 0;
    return img->dir[PE_DIR_BASERELOC].size || (img->dll_characteristics & PE_DLLCHAR_DYNAMIC_BASE);
}

static void copy(uint8_t *d, const uint8_t *s, size_t n) { while (n--) *d++ = *s++; }

int pe_map(const void *file, size_t len, const struct pe_image *img, void *view, size_t view_len) {
    const uint8_t *f = file;
    uint8_t *v = view;
    if (view_len != img->size_of_image) return PE_EVIEW;
    /* img came from pe_parse() on this file, but check every copy against
     * len anyway: a caller passing a shorter buffer must not make us overread. */
    if (img->size_of_headers > len || img->size_of_headers > view_len) return PE_ESHORT;
    if (img->nsections > PE_MAX_SECTIONS) return PE_ESECTION;
    for (unsigned i = 0; i < img->nsections; i++) {
        const struct pe_section *s = &img->sec[i];
        if ((uint64_t)s->raw_off + s->raw_size > len) return PE_ESHORT;
        if (s->raw_size > s->vsize || (uint64_t)s->rva + s->vsize > view_len) return PE_ESECTION;
    }
    zero(v, view_len);
    copy(v, f, img->size_of_headers);
    for (unsigned i = 0; i < img->nsections; i++) {
        const struct pe_section *s = &img->sec[i];
        copy(v + s->rva, f + s->raw_off, s->raw_size);
    }
    return PE_OK;
}

#define REL_ABSOLUTE 0
#define REL_DIR64 10

static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/* One pass over the base relocation table: check it (apply == 0) or
 * apply delta to every DIR64 field (apply == 1). */
static int walk_relocs(uint8_t *v, size_t vlen, const struct pe_image *img, int apply, uint64_t delta) {
    const struct pe_dir *d = &img->dir[PE_DIR_BASERELOC];
    uint64_t at = d->rva, end = (uint64_t)d->rva + d->size;
    if (end > vlen) return PE_ERELOC;
    while (at < end) {
        if (end - at < 8) return PE_ERELOC;
        uint32_t page = rd32(v + at), bsize = rd32(v + at + 4);
        /* Blocks start on 32-bit boundaries, so sizes are multiples of 4. */
        if (bsize < 8 || (bsize & 3) || bsize > end - at) return PE_ERELOC;
        for (uint64_t e = at + 8; e < at + bsize; e += 2) {
            uint16_t ent = rd16(v + e);
            unsigned type = ent >> 12;
            uint64_t target = (uint64_t)page + (ent & 0xfff);
            if (type == REL_ABSOLUTE) continue;
            if (type != REL_DIR64 || target + 8 > vlen) return PE_ERELOC;
            /* Never a field of the table itself: the apply pass re-reads it. */
            if (target + 8 > d->rva && target < end) return PE_ERELOC;
            if (apply) wr64(v + target, rd64(v + target) + delta);
        }
        at += bsize;
    }
    return PE_OK;
}

int pe_relocate(void *view, size_t view_len, const struct pe_image *img, uint64_t new_base) {
    uint8_t *v = view;
    if (view_len != img->size_of_image) return PE_EVIEW;
    int r = walk_relocs(v, view_len, img, 0, 0);
    if (r) return r;
    if (new_base == img->image_base) return PE_OK;
    /* Images sit on 64 KiB boundaries (the spec's rule for ImageBase); one
     * whose relocations were stripped can't move at all. */
    if ((new_base & 0xffff) || (img->characteristics & PE_FILE_RELOCS_STRIPPED)) return PE_ERELOC;
    return walk_relocs(v, view_len, img, 1, new_base - img->image_base);
}

/* The relocation table on its own (a copy of the directory's bytes), for
 * callers that patch an image they can't hold whole: the same rules as
 * walk_relocs, with the table's own RVA and the image size from img. */
int pe_reloc_begin(const void *table, size_t len, const struct pe_image *img, struct pe_reloc_iter *it) {
    zero(it, sizeof *it);
    const struct pe_dir *d = &img->dir[PE_DIR_BASERELOC];
    if (len != d->size || (uint64_t)d->rva + d->size > img->size_of_image) return PE_ERELOC;
    const uint8_t *t = table;
    uint64_t at = 0;
    while (at < len) {
        if (len - at < 8) return PE_ERELOC;
        uint32_t page = rd32(t + at), bsize = rd32(t + at + 4);
        if (bsize < 8 || (bsize & 3) || bsize > len - at) return PE_ERELOC;
        for (uint64_t e = at + 8; e < at + bsize; e += 2) {
            uint16_t ent = rd16(t + e);
            unsigned type = ent >> 12;
            uint64_t target = (uint64_t)page + (ent & 0xfff);
            if (type == REL_ABSOLUTE) continue;
            if (type != REL_DIR64 || target + 8 > img->size_of_image) return PE_ERELOC;
            if (target + 8 > d->rva && target < (uint64_t)d->rva + d->size) return PE_ERELOC;
        }
        at += bsize;
    }
    it->table = t;
    it->len = (uint32_t)len;
    it->at = 8;
    it->block = 0;
    return PE_OK;
}

int pe_reloc_next(struct pe_reloc_iter *it, uint32_t *rva) {
    /* begin checked every block and entry: only the walk is left. */
    while (it->table && it->block < it->len) {
        uint32_t bsize = rd32(it->table + it->block + 4);
        if (it->at >= bsize) {
            it->block += bsize;
            it->at = 8;
            continue;
        }
        uint16_t ent = rd16(it->table + it->block + it->at);
        it->at += 2;
        if (ent >> 12 == REL_DIR64) {
            *rva = rd32(it->table + it->block) + (ent & 0xfff);
            return PE_OK;
        }
    }
    return PE_END;
}

/* A non-empty NUL-terminated name at rva, shorter than PE_NAME_MAX, inside the view. */
static int name_at(const uint8_t *v, size_t vlen, uint64_t rva, const char **out) {
    if (rva >= vlen) return PE_ESTRING;
    for (uint64_t i = 0; i < PE_NAME_MAX && rva + i < vlen; i++)
        if (!v[rva + i]) {
            if (!i) return PE_ESTRING;          /* empty */
            *out = (const char *)(v + rva);
            return PE_OK;
        }
    return PE_ESTRING;
}

static int all_zero(const uint8_t *p, unsigned n) {
    while (n--) if (*p++) return 0;
    return 1;
}

#define IMPORT_DESC 20
#define DELAY_DESC 32

/* The idx-th descriptor of a table of n-byte entries ending in an all-zero
 * one: PE_END at the terminator, PE_EIMPORT if the table runs off the view.
 * Constant time: callers walk idx = 0, 1, ... and stop at PE_END (an idx
 * past the terminator reads whatever follows, still inside the view). */
static int descriptor(const uint8_t *v, size_t vlen, const struct pe_dir *d, unsigned n, unsigned idx,
                      const uint8_t **out) {
    if (!d->size) return PE_END;
    uint64_t at = d->rva + (uint64_t)n * idx;
    if (at + n > vlen) return PE_EIMPORT;
    if (all_zero(v + at, n)) return PE_END;
    *out = v + at;
    return PE_OK;
}

static int import_dll(const uint8_t *v, size_t view_len, const struct pe_image *img, unsigned idx,
                      struct pe_import_dll *out) {
    const uint8_t *e;
    if (view_len != img->size_of_image) return PE_EVIEW;
    int r = descriptor(v, view_len, &img->dir[PE_DIR_IMPORT], IMPORT_DESC, idx, &e);
    if (r) return r;
    uint32_t ilt = rd32(e), name = rd32(e + 12), iat = rd32(e + 16);
    if (!name || !iat || (uint64_t)iat + 8 > view_len) return PE_EIMPORT;
    out->lookup_rva = ilt ? ilt : iat;
    out->iat_rva = iat;
    return name_at(v, view_len, name, &out->name);
}

static int delay_dll(const uint8_t *v, size_t view_len, const struct pe_image *img, unsigned idx,
                     struct pe_import_dll *out) {
    const uint8_t *e;
    if (view_len != img->size_of_image) return PE_EVIEW;
    int r = descriptor(v, view_len, &img->dir[PE_DIR_DELAY_IMPORT], DELAY_DESC, idx, &e);
    if (r) return r;
    /* Attributes: bit 0 (RvaBased) set, the rest reserved. We take only
     * the RVA-based form (the old VA-based one predates PE32+). */
    uint32_t attr = rd32(e), name = rd32(e + 4), handle = rd32(e + 8), iat = rd32(e + 12), names = rd32(e + 16);
    if (attr != 1 || !name || !handle || !iat || !names) return PE_EIMPORT;
    if ((uint64_t)handle + 8 > view_len || (uint64_t)iat + 8 > view_len) return PE_EIMPORT;
    out->delay = 1;
    out->handle_rva = handle;
    out->iat_rva = iat;
    out->lookup_rva = names;
    return name_at(v, view_len, name, &out->name);
}

static int import_sym(const uint8_t *v, size_t view_len, const struct pe_import_dll *dll, unsigned idx,
                      struct pe_import_sym *out) {
    /* Constant time, like descriptor(): walk idx = 0, 1, ... to PE_END. */
    uint64_t at = dll->lookup_rva + 8ull * idx, slot = dll->iat_rva + 8ull * idx;
    if (at + 8 > view_len || slot + 8 > view_len) return PE_EIMPORT;
    uint64_t ent = rd64(v + at);
    if (!ent) return PE_END;
    out->iat_slot_rva = (uint32_t)(dll->iat_rva + 8ull * idx);
    if (ent >> 63) {
        /* By ordinal: the low 16 bits (the spec's "bits 62-15 must be 0"
         * would leave 15; ordinals are 16-bit, so we require bits 62-16). */
        if (ent & 0x7fffffffffff0000ull) return PE_EIMPORT;
        out->hint = (uint16_t)ent;
        return PE_OK;
    }
    if (ent >> 31) return PE_EIMPORT;          /* bits 62-31 must be 0 */
    uint64_t rva = ent;
    if (rva + 2 > view_len) return PE_ESTRING;
    out->hint = rd16(v + rva);
    return name_at(v, view_len, rva + 2, &out->name);
}

/* Public entry points: out is all zero unless the call returns PE_OK. */
int pe_import_dll(const void *view, size_t view_len, const struct pe_image *img, unsigned idx,
                  struct pe_import_dll *out) {
    zero(out, sizeof *out);
    int r = import_dll(view, view_len, img, idx, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_delay_dll(const void *view, size_t view_len, const struct pe_image *img, unsigned idx,
                 struct pe_import_dll *out) {
    zero(out, sizeof *out);
    int r = delay_dll(view, view_len, img, idx, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_import_sym(const void *view, size_t view_len, const struct pe_import_dll *dll, unsigned idx,
                  struct pe_import_sym *out) {
    zero(out, sizeof *out);
    int r = import_sym(view, view_len, dll, idx, out);
    if (r) zero(out, sizeof *out);
    return r;
}

#define EXPORT_DIR 40

static int str_cmp(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}

static int exports(const uint8_t *v, size_t view_len, const struct pe_image *img, struct pe_exports *out) {
    const struct pe_dir *d = &img->dir[PE_DIR_EXPORT];
    if (view_len != img->size_of_image) return PE_EVIEW;
    if (!d->size) return PE_END;
    if (d->size < EXPORT_DIR || (uint64_t)d->rva + d->size > view_len) return PE_EEXPORT;
    const uint8_t *e = v + d->rva;
    out->dir_rva = d->rva;
    out->dir_size = d->size;
    out->ordinal_base = rd32(e + 16);
    out->nfuncs = rd32(e + 20);
    out->nnames = rd32(e + 24);
    out->funcs_rva = rd32(e + 28);
    out->names_rva = rd32(e + 32);
    out->ordinals_rva = rd32(e + 36);
    /* Name-table entries index the address table with 16 bits, so it has
     * at most 65,536 slots; ordinals (base + index) stay 32-bit. */
    if (out->nfuncs > 0x10000 || (uint64_t)out->ordinal_base + out->nfuncs > 0x100000000ull) return PE_EEXPORT;
    if ((uint64_t)out->funcs_rva + 4ull * out->nfuncs > view_len) return PE_EEXPORT;
    if ((uint64_t)out->names_rva + 4ull * out->nnames > view_len) return PE_EEXPORT;
    if ((uint64_t)out->ordinals_rva + 2ull * out->nnames > view_len) return PE_EEXPORT;
    uint32_t name = rd32(e + 12);
    return name ? name_at(v, view_len, name, &out->dll_name) : PE_OK;
}

/* Address-table slot idx: the symbol's RVA, or a forwarder string. Every
 * table read is re-checked against the view, so a pe_exports struct that
 * didn't come from this view can't make us read outside it. */
static int export_slot(const uint8_t *v, size_t vlen, const struct pe_exports *ex, uint32_t idx,
                       struct pe_export *out) {
    if (idx >= ex->nfuncs) return PE_ENOTFOUND;
    uint64_t at = (uint64_t)ex->funcs_rva + 4ull * idx;
    if (at + 4 > vlen) return PE_EEXPORT;
    uint32_t rva = rd32(v + at);
    out->ordinal = ex->ordinal_base + idx;
    if (!rva) return PE_ENOTFOUND;              /* an unused ordinal */
    if (rva >= ex->dir_rva && rva - ex->dir_rva < ex->dir_size) {
        /* A forwarder: "DLL.name" or "DLL.#ordinal", inside the directory. */
        const char *f;
        if (name_at(v, vlen, rva, &f)) return PE_EEXPORT;
        uint64_t n = 0;
        int dot = 0;
        while (f[n]) dot |= f[n++] == '.';
        if (rva + n >= (uint64_t)ex->dir_rva + ex->dir_size || !dot) return PE_EEXPORT;
        out->forwarder = f;
        return PE_OK;
    }
    if (rva >= vlen) return PE_EEXPORT;
    out->rva = rva;
    return PE_OK;
}

/* The idx-th name and its slot. */
static int export_name(const uint8_t *v, size_t vlen, const struct pe_exports *ex, unsigned idx,
                       struct pe_export *out) {
    const char *name;
    if (idx >= ex->nnames) return PE_END;
    uint64_t at = (uint64_t)ex->names_rva + 4ull * idx, ord = (uint64_t)ex->ordinals_rva + 2ull * idx;
    if (at + 4 > vlen || ord + 2 > vlen) return PE_EEXPORT;
    int r = name_at(v, vlen, rd32(v + at), &name);
    if (r) return r;
    r = export_slot(v, vlen, ex, rd16(v + ord), out);
    if (r == PE_ENOTFOUND) return PE_EEXPORT;  /* a name for a slot that isn't there */
    out->name = name;
    return r;
}

static int export_by_name(const uint8_t *v, size_t vlen, const struct pe_exports *ex, const char *name,
                          uint16_t hint, struct pe_export *out) {
    /* The hint first (the importer's guess of the name-table index), then
     * a binary search: the name table is sorted. */
    if (hint < ex->nnames && export_name(v, vlen, ex, hint, out) == PE_OK && !str_cmp(out->name, name))
        return PE_OK;
    zero(out, sizeof *out);
    uint32_t lo = 0, hi = ex->nnames;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint64_t at = (uint64_t)ex->names_rva + 4ull * mid;
        const char *probe;
        if (at + 4 > vlen) return PE_EEXPORT;
        int r = name_at(v, vlen, rd32(v + at), &probe);
        if (r) return r;
        int c = str_cmp(name, probe);
        if (!c) return export_name(v, vlen, ex, mid, out);
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return PE_ENOTFOUND;
}

/* Public entry points: out is all zero unless the call returns PE_OK. */
int pe_exports(const void *view, size_t view_len, const struct pe_image *img, struct pe_exports *out) {
    zero(out, sizeof *out);
    int r = exports(view, view_len, img, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_export_by_ordinal(const void *view, size_t view_len, const struct pe_exports *ex,
                         uint32_t ordinal, struct pe_export *out) {
    zero(out, sizeof *out);
    int r = ordinal < ex->ordinal_base ? PE_ENOTFOUND
                                       : export_slot(view, view_len, ex, ordinal - ex->ordinal_base, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_export_name(const void *view, size_t view_len, const struct pe_exports *ex, unsigned idx,
                   struct pe_export *out) {
    zero(out, sizeof *out);
    int r = export_name(view, view_len, ex, idx, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_export_by_name(const void *view, size_t view_len, const struct pe_exports *ex,
                      const char *name, uint16_t hint, struct pe_export *out) {
    zero(out, sizeof *out);
    int r = export_by_name(view, view_len, ex, name, hint, out);
    if (r) zero(out, sizeof *out);
    return r;
}

#define TLS_DIR 40

/* va -> RVA for an image at base, if [va, va+n) lies inside the image. */
static int va_rva(uint64_t va, uint64_t n, uint64_t base, size_t vlen, uint32_t *rva) {
    if (va < base || va - base > vlen || n > vlen - (va - base)) return 0;
    *rva = (uint32_t)(va - base);
    return 1;
}

static int in_exec_section(const struct pe_image *img, uint32_t rva) {
    unsigned n = img->nsections < PE_MAX_SECTIONS ? img->nsections : PE_MAX_SECTIONS;
    for (unsigned i = 0; i < n; i++) {
        const struct pe_section *s = &img->sec[i];
        if (rva >= s->rva && rva - s->rva < s->vsize) return (s->prot & PE_PROT_X) != 0;
    }
    return 0;
}

static int tls(const uint8_t *v, size_t view_len, const struct pe_image *img, uint64_t base, struct pe_tls *out) {
    const struct pe_dir *d = &img->dir[PE_DIR_TLS];
    if (view_len != img->size_of_image) return PE_EVIEW;
    if (!d->size) return PE_END;
    if (d->size < TLS_DIR || (uint64_t)d->rva + TLS_DIR > view_len) return PE_ETLS;
    const uint8_t *t = v + d->rva;
    uint64_t start = rd64(t), end = rd64(t + 8), index = rd64(t + 16), callbacks = rd64(t + 24);
    uint32_t zero_fill = rd32(t + 32), ch = rd32(t + 36);
    /* Characteristics bits 20-23: the block's alignment, coded like the
     * section flags' IMAGE_SCN_ALIGN_* (1 = 1 byte ... 14 = 8 KiB); 15 is
     * not a value. */
    unsigned an = (ch >> 20) & 0xf;
    if (an == 0xf) return PE_ETLS;
    out->align = an ? 1u << (an - 1) : 0;
    /* The template [start, end) lies in the image (start = end = 0: no
     * template, only callbacks); the whole per-thread block (template plus
     * zero fill) stays under our image cap. */
    if (start || end) {
        if (start > end || !va_rva(start, end - start, base, view_len, &out->start_rva)) return PE_ETLS;
        out->end_rva = out->start_rva + (uint32_t)(end - start);
    }
    if ((end - start) + zero_fill > PE_IMAGE_MAX) return PE_ETLS;
    out->zero_fill = zero_fill;
    if (!va_rva(index, 4, base, view_len, &out->index_rva)) return PE_ETLS;
    if (callbacks && !va_rva(callbacks, 8, base, view_len, &out->callbacks_rva)) return PE_ETLS;
    return PE_OK;
}

int pe_tls(const void *view, size_t view_len, const struct pe_image *img, uint64_t base,
           struct pe_tls *out) {
    zero(out, sizeof *out);
    int r = tls(view, view_len, img, base, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_tls_callback(const void *view, size_t view_len, const struct pe_image *img, uint64_t base,
                    const struct pe_tls *t, unsigned idx, uint32_t *rva) {
    const uint8_t *v = view;
    *rva = 0;
    if (view_len != img->size_of_image) return PE_EVIEW;
    if (!t->callbacks_rva) return PE_END;
    /* Constant time: callers walk idx = 0, 1, ... to PE_END. */
    uint64_t at = t->callbacks_rva + 8ull * idx;
    if (at + 8 > view_len) return PE_ETLS;      /* no NULL before the image ends */
    uint64_t va = rd64(v + at);
    if (!va) return PE_END;
    /* Each callback is code in this image. */
    if (!va_rva(va, 4, base, view_len, rva) || !in_exec_section(img, *rva)) { *rva = 0; return PE_ETLS; }
    return PE_OK;
}

/* ARM64 .pdata: 8-byte entries {function start RVA, word}; the word's low
 * two bits say what it is: 0 the RVA of .xdata (whose first word holds the
 * function length in words, bits 0-17), 1 or 2 packed unwind data
 * (length in words, bits 2-12), 3 a link to a parent entry. */
#define PDATA_ENTRY 8

int pe_pdata_count(const struct pe_image *img, unsigned *count) {
    const struct pe_dir *d = &img->dir[PE_DIR_EXCEPTION];
    *count = 0;
    if (d->size % PDATA_ENTRY) return PE_EPDATA;
    *count = d->size / PDATA_ENTRY;
    return PE_OK;
}

static int pdata_decode(const uint8_t *v, size_t vlen, const struct pe_image *img, unsigned idx,
                        struct pe_function *out) {
    const struct pe_dir *d = &img->dir[PE_DIR_EXCEPTION];
    zero(out, sizeof *out);
    uint64_t at = d->rva + (uint64_t)PDATA_ENTRY * idx;
    if (d->size % PDATA_ENTRY || at + PDATA_ENTRY > vlen) return PE_EPDATA;
    out->begin_rva = rd32(v + at);
    out->unwind = rd32(v + at + 4);
    out->flag = out->unwind & 3;
    if (out->flag == 0) {
        if ((uint64_t)out->unwind + 4 > vlen) return PE_EPDATA;
        out->length = (rd32(v + out->unwind) & 0x3ffff) * 4;
    } else if (out->flag != 3) {
        out->length = ((out->unwind >> 2) & 0x7ff) * 4;
    }
    return PE_OK;
}

int pe_pdata_entry(const void *view, size_t view_len, const struct pe_image *img, unsigned idx,
                   struct pe_function *out) {
    unsigned n;
    zero(out, sizeof *out);
    if (view_len != img->size_of_image) return PE_EVIEW;
    int r = pe_pdata_count(img, &n);
    if (r) return r;
    if (idx >= n) { zero(out, sizeof *out); return PE_END; }
    r = pdata_decode(view, view_len, img, idx, out);
    if (r) zero(out, sizeof *out);
    return r;
}

int pe_pdata_find(const void *view, size_t view_len, const struct pe_image *img, uint32_t rva,
                  struct pe_function *out) {
    const struct pe_dir *d = &img->dir[PE_DIR_EXCEPTION];
    unsigned n;
    zero(out, sizeof *out);
    if (view_len != img->size_of_image) return PE_EVIEW;
    int r = pe_pdata_count(img, &n);
    if (r) return r;
    /* The last entry starting at or before rva (entries are sorted). */
    unsigned lo = 0, hi = n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        uint64_t at = d->rva + (uint64_t)PDATA_ENTRY * mid;
        if (at + 4 > view_len) return PE_EPDATA;
        if (rd32((const uint8_t *)view + at) <= rva) lo = mid + 1; else hi = mid;
    }
    if (!lo) return PE_ENOTFOUND;
    r = pdata_decode(view, view_len, img, lo - 1, out);
    if (r) { zero(out, sizeof *out); return r; }
    if (out->flag == 3) {
        /* A link record (a jump island): its parent entry, inside .pdata. */
        uint32_t parent = out->unwind & ~3u;
        if (parent < d->rva || parent - d->rva >= d->size || (parent - d->rva) % PDATA_ENTRY) {
            zero(out, sizeof *out);
            return PE_EPDATA;
        }
        r = pdata_decode(view, view_len, img, (parent - d->rva) / PDATA_ENTRY, out);
        if (r) { zero(out, sizeof *out); return r; }
        if (out->flag == 3) { zero(out, sizeof *out); return PE_EPDATA; }
        return PE_OK;
    }
    if (rva - out->begin_rva >= out->length) { zero(out, sizeof *out); return PE_ENOTFOUND; }
    return PE_OK;
}
