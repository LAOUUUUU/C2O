/* The initial file system archive (initfs.h). Our own format and code.
 * Every field is read with explicit little-endian loads after a bounds
 * check that can't overflow, so no input makes the parser read outside
 * the archive. */
#include "c2o_abi.h"
#include "initfs.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

#define HDR 16
#define ENT 16

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

/* Room for n bytes at pos? */
static int fits(const struct initfs_iter *it, size_t pos, uint64_t n) {
    return pos <= it->len && n <= it->len - pos;
}

static uint64_t pad8(uint64_t n) { return (8 - (n & 7)) & 7; }

int initfs_open(struct initfs_iter *it, const void *base, size_t len) {
    it->base = base;
    it->len = len;
    it->pos = 0;
    it->left = 0;
    if (!base || len < HDR || memcmp(base, "C2OINIT1", 8) || le32(it->base + 8) != 2) return -1;
    it->left = le32(it->base + 12);
    it->pos = HDR;
    return 0;
}

static int good_name(const char *s, size_t n) {
    if (n == 0 || n >= C2O_PATH_MAX) return 0;
    size_t i = 0;
    while (i <= n) {
        size_t start = i;
        while (i < n && s[i] != '/') {
            if (!s[i]) return 0;
            i++;
        }
        size_t l = i - start;
        if (l == 0 || l > C2O_NAME_MAX) return 0;
        if ((l == 1 && s[start] == '.') || (l == 2 && s[start] == '.' && s[start + 1] == '.')) return 0;
        i++;                                    /* past the '/' (or the end) */
    }
    return 1;
}

static int good_target(const uint8_t *p, uint64_t n) {
    if (!n || n >= C2O_PATH_MAX) return 0;
    for (uint64_t i = 0; i < n; i++)
        if (!p[i]) return 0;
    return 1;
}

static int zeros(const uint8_t *p, uint64_t n) {
    for (uint64_t i = 0; i < n; i++)
        if (p[i]) return 0;
    return 1;
}

int initfs_next(struct initfs_iter *it, struct initfs_entry *e) {
    if (!it->base) return -1;
    if (!it->left) return it->pos == it->len ? 0 : -1;
    size_t pos = it->pos;
    if (!fits(it, pos, ENT)) return -1;
    const uint8_t *h = it->base + pos;
    uint32_t type = le32(h), nlen = le32(h + 4);
    uint64_t size = le64(h + 8);
    pos += ENT;
    if (type != INITFS_FILE && type != INITFS_DIR && type != INITFS_LINK) return -1;
    if (type == INITFS_DIR && size) return -1;
    if (!fits(it, pos, (uint64_t)nlen + pad8(nlen))) return -1;
    const char *name = (const char *)(it->base + pos);
    if (!good_name(name, nlen) || !zeros(it->base + pos + nlen, pad8(nlen))) return -1;
    pos += nlen + pad8(nlen);
    if (size > it->len || !fits(it, pos, size + pad8(size))) return -1;
    const uint8_t *data = it->base + pos;
    if (!zeros(data + size, pad8(size))) return -1;
    if (type == INITFS_LINK && !good_target(data, size)) return -1;
    pos += size + pad8(size);
    e->type = (int)type;
    e->name = name;
    e->name_len = nlen;
    e->data = data;
    e->size = size;
    it->pos = pos;
    it->left--;
    return 1;
}
