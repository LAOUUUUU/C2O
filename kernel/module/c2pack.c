/* .c2pack support packs (c2pack.h). Our own code; the format is C2O's own
 * (docs/decisions/005-modules-and-packs.md). Like elf.c, every field is
 * read with explicit little-endian loads at offsets checked against the
 * buffer, so no input can make the parser read outside it; all size sums
 * are checked for overflow. Structure is checked first (cheap), then the
 * signature over header + manifest; payload bytes only on request, by
 * their SHA-512 in the (signed) manifest. */
#include "c2pack.h"
#include "sha512.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

static const uint8_t MAGIC[8] = { 'C', '2', 'O', 'P', 'A', 'C', 'K', 0 };

/* Header offsets. */
#define H_FORMAT 8
#define H_HSIZE 10
#define H_MSIZE 12
#define H_POFF 16
#define H_PSIZE 24
#define H_TOTAL 32
#define H_FLAGS 40
#define H_RESERVED 44      /* 20 bytes, zero */

/* Manifest offsets. */
#define M_NAME 0
#define M_VERSION 32
#define M_SERIAL 48
#define M_ARCH 56
#define M_NFILES 58
#define M_NDEPS 60
#define M_RES1 62
#define M_API 64
#define M_RES2 68

/* Entry offsets. */
#define E_KIND 0
#define E_MODE 2
#define E_RES 4
#define E_OFF 8
#define E_SIZE 16
#define E_HASH 24
#define E_PATH 88

#define MAX_MANIFEST (C2PACK_MANIFEST_FIXED + C2PACK_MAX_DEPS * C2PACK_DEP + C2PACK_MAX_FILES * C2PACK_ENTRY)

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static int all_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (p[i]) return 0;
    return 1;
}

/* n rounded up to C2PACK_ALIGN; 0 if that overflows. */
static uint64_t align_up(uint64_t n, int *ovf) {
    if (n > UINT64_MAX - (C2PACK_ALIGN - 1)) { *ovf = 1; return 0; }
    return (n + C2PACK_ALIGN - 1) & ~(uint64_t)(C2PACK_ALIGN - 1);
}

/* A NUL-padded text field: its length (1..max-1), with every byte after the
 * first NUL zero and every byte before it accepted by ok(); else -1. */
static int text_field(const uint8_t *f, int size, int (*ok)(uint8_t c, int at)) {
    int n = 0;
    while (n < size && f[n]) {
        if (!ok(f[n], n)) return -1;
        n++;
    }
    if (n == 0 || n == size || !all_zero(f + n, (size_t)(size - n))) return -1;
    return n;
}

/* Pack names: lower-case letters, digits and hyphens, not starting with one. */
static int name_char(uint8_t c, int at) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c == '-' && at > 0);
}

static int version_char(uint8_t c, int at) {
    (void)at;
    return c > 0x20 && c < 0x7f;
}

static int path_char(uint8_t c, int at) {
    (void)at;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-' || c == '+' || c == '/';
}

/* Paths are relative: no leading or trailing '/', no empty, "." or ".."
 * component (so no "//"). */
static int path_ok(const uint8_t *f) {
    int n = text_field(f, C2PACK_PATH_MAX, path_char);
    if (n < 0) return 0;
    int start = 0;
    for (int i = 0; i <= n; i++) {
        if (i < n && f[i] != '/') continue;
        int len = i - start;
        if (len == 0) return 0;
        if (f[start] == '.' && (len == 1 || (len == 2 && f[start + 1] == '.'))) return 0;
        start = i + 1;
    }
    return 1;
}

static const uint8_t *entry_at(const struct c2pack *p, int i) {
    return p->manifest + C2PACK_MANIFEST_FIXED + (size_t)p->ndeps * C2PACK_DEP + (size_t)i * C2PACK_ENTRY;
}

static const uint8_t *dep_at(const struct c2pack *p, int i) {
    return p->manifest + C2PACK_MANIFEST_FIXED + (size_t)i * C2PACK_DEP;
}

static int check_header(struct c2pack *p) {
    const uint8_t *h = p->buf;
    if (p->len < 8 || memcmp(h, MAGIC, sizeof MAGIC) != 0) return p->len < 8 ? C2PACK_ESHORT : C2PACK_EMAGIC;
    if (p->len < C2PACK_HEADER + C2SIG_BLOCK) return C2PACK_ESHORT;
    if (rd16(h + H_FORMAT) != 1) return C2PACK_EVERSION;
    uint64_t total = rd64(h + H_TOTAL);
    if (total > p->len) return C2PACK_ESHORT;
    if (total < p->len) return C2PACK_EHEADER;   /* bytes after the signature */
    if (rd16(h + H_HSIZE) != C2PACK_HEADER || rd32(h + H_FLAGS) || !all_zero(h + H_RESERVED, 20))
        return C2PACK_EHEADER;
    uint32_t msize = rd32(h + H_MSIZE);
    uint64_t poff = rd64(h + H_POFF), psize = rd64(h + H_PSIZE);
    int ovf = 0;
    if (msize < C2PACK_MANIFEST_FIXED || msize > MAX_MANIFEST) return C2PACK_EHEADER;
    if (poff != align_up(C2PACK_HEADER + (uint64_t)msize, &ovf) || ovf) return C2PACK_EHEADER;
    if (psize % C2PACK_ALIGN || psize > total || total - psize < C2SIG_BLOCK ||
        poff != total - psize - C2SIG_BLOCK)
        return C2PACK_EHEADER;
    /* The gap between the manifest and the payload isn't signed: zero. */
    if (!all_zero(h + C2PACK_HEADER + msize, (size_t)(poff - C2PACK_HEADER - msize))) return C2PACK_EHEADER;
    p->manifest = h + C2PACK_HEADER;
    p->manifest_size = msize;
    p->payload_off = poff;
    p->payload_size = psize;
    return C2PACK_OK;
}

static int check_manifest(struct c2pack *p) {
    const uint8_t *m = p->manifest;
    int n = text_field(m + M_NAME, C2PACK_NAME_MAX, name_char);
    if (n < 0) return C2PACK_EMANIFEST;
    memcpy(p->name, m + M_NAME, C2PACK_NAME_MAX);   /* NUL-terminated: checked above */
    if (text_field(m + M_VERSION, C2PACK_VERSION_MAX, version_char) < 0) return C2PACK_EMANIFEST;
    memcpy(p->version, m + M_VERSION, C2PACK_VERSION_MAX);
    p->serial = rd64(m + M_SERIAL);
    p->module_api = rd32(m + M_API);
    p->nfiles = rd16(m + M_NFILES);
    p->ndeps = rd16(m + M_NDEPS);
    if (rd16(m + M_ARCH) != C2PACK_ARCH_ARM64 || rd16(m + M_RES1) || rd32(m + M_RES2)) return C2PACK_EMANIFEST;
    if (p->nfiles < 1 || p->nfiles > C2PACK_MAX_FILES || p->ndeps > C2PACK_MAX_DEPS) return C2PACK_EMANIFEST;
    if (p->manifest_size != C2PACK_MANIFEST_FIXED + (uint32_t)p->ndeps * C2PACK_DEP +
                            (uint32_t)p->nfiles * C2PACK_ENTRY)
        return C2PACK_EMANIFEST;

    for (int i = 0; i < p->ndeps; i++) {
        const uint8_t *d = dep_at(p, i);
        if (text_field(d, C2PACK_NAME_MAX, name_char) < 0 || rd64(d + 40)) return C2PACK_EMANIFEST;
        if (memcmp(d, m + M_NAME, C2PACK_NAME_MAX) == 0) return C2PACK_EMANIFEST;   /* itself */
        for (int j = 0; j < i; j++)
            if (memcmp(d, dep_at(p, j), C2PACK_NAME_MAX) == 0) return C2PACK_EMANIFEST;
    }

    p->module = -1;
    int path_err = 0;
    for (int i = 0; i < p->nfiles; i++) {
        const uint8_t *e = entry_at(p, i);
        uint16_t kind = rd16(e + E_KIND);
        if (kind < C2PACK_MODULE || kind > C2PACK_FILE || rd16(e + E_MODE) & ~0777u || rd32(e + E_RES))
            return C2PACK_EMANIFEST;
        if (kind == C2PACK_MODULE) {
            if (p->module >= 0) return C2PACK_EMANIFEST;
            p->module = i;
        }
        if (!path_ok(e + E_PATH)) path_err = 1;
        for (int j = 0; j < i && !path_err; j++)
            if (memcmp(e + E_PATH, entry_at(p, j) + E_PATH, C2PACK_PATH_MAX) == 0) path_err = 1;
    }
    if ((p->module >= 0) != (p->module_api != 0)) return C2PACK_EMANIFEST;
    if (path_err) return C2PACK_EPATH;

    /* Files lie back to back in order, each at the 16-byte-aligned end of
     * the one before, and the last one ends the payload. */
    uint64_t at = 0;
    for (int i = 0; i < p->nfiles; i++) {
        const uint8_t *e = entry_at(p, i);
        uint64_t off = rd64(e + E_OFF), size = rd64(e + E_SIZE);
        int ovf = 0;
        if (off != at || size > p->payload_size - off) return C2PACK_ELAYOUT;
        at = align_up(off + size, &ovf);
        if (ovf || at > p->payload_size) return C2PACK_ELAYOUT;
    }
    if (at != p->payload_size) return C2PACK_ELAYOUT;
    return C2PACK_OK;
}

int c2pack_open(struct c2pack *p, const void *buf, size_t len, const struct c2sig_key *keys, int nkeys) {
    if (!p || !buf || nkeys < 0 || (nkeys && !keys)) return C2PACK_EARG;
    memset(p, 0, sizeof *p);
    p->buf = buf;
    p->len = len;
    int r = check_header(p);
    if (r == C2PACK_OK) r = check_manifest(p);
    if (r == C2PACK_OK) {
        struct ed25519_piece signed_part = { p->buf, C2PACK_HEADER + (size_t)p->manifest_size };
        switch (c2sig_check(C2SIG_PACK, &signed_part, 1, p->buf + len - C2SIG_BLOCK, keys, nkeys)) {
        case C2SIG_OK: return C2PACK_OK;
        case C2SIG_EKEY: r = C2PACK_EKEY; break;
        case C2SIG_EARG: r = C2PACK_EARG; break;
        default: r = C2PACK_ESIG; break;
        }
    }
    memset(p, 0, sizeof *p);   /* nothing half-checked is left to use */
    return r;
}

int c2pack_file(const struct c2pack *p, int i, struct c2pack_file *f) {
    if (!p || !p->manifest || !f || i < 0 || i >= p->nfiles) return C2PACK_EARG;
    const uint8_t *e = entry_at(p, i);
    f->kind = rd16(e + E_KIND);
    f->mode = rd16(e + E_MODE);
    f->data = p->buf + p->payload_off + rd64(e + E_OFF);
    f->size = rd64(e + E_SIZE);
    f->sha512 = e + E_HASH;
    memcpy(f->path, e + E_PATH, C2PACK_PATH_MAX);   /* NUL-terminated: checked at open */
    return C2PACK_OK;
}

int c2pack_dep(const struct c2pack *p, int i, struct c2pack_dep *d) {
    if (!p || !p->manifest || !d || i < 0 || i >= p->ndeps) return C2PACK_EARG;
    const uint8_t *e = dep_at(p, i);
    memcpy(d->name, e, C2PACK_NAME_MAX);
    d->min_serial = rd64(e + 32);
    return C2PACK_OK;
}

int c2pack_check_file(const struct c2pack *p, int i) {
    struct c2pack_file f;
    int r = c2pack_file(p, i, &f);
    if (r) return r;
    uint8_t d[SHA512_DIGEST];
    sha512(f.data, (size_t)f.size, d);
    return memcmp(d, f.sha512, SHA512_DIGEST) == 0 ? C2PACK_OK : C2PACK_EHASH;
}

int c2pack_check_payload(const struct c2pack *p) {
    if (!p || !p->manifest) return C2PACK_EARG;
    int r = C2PACK_OK;
    for (int i = 0; i < p->nfiles; i++) {
        struct c2pack_file f;
        c2pack_file(p, i, &f);
        int q = c2pack_check_file(p, i);
        if (q && !r) r = q;
        /* Padding after the file, up to the next 16-byte boundary. */
        uint64_t end = (uint64_t)(f.data - p->buf) + f.size;
        uint64_t pad = (C2PACK_ALIGN - end % C2PACK_ALIGN) % C2PACK_ALIGN;
        if (!all_zero(p->buf + end, (size_t)pad) && !r) r = C2PACK_ELAYOUT;
    }
    return r;
}
