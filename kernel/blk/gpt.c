/* GPT partition tables, the read side (disk lane D2, decision 027): find a
 * valid copy (the primary at LBA 1, else the backup at the last LBA),
 * check everything a damaged or hostile table could get wrong, and list
 * the used entries. Layout as in gpt.h; checked against macOS's own
 * images and tools/mkdisk.py's (tests/host/test_gpt.c). Pure. Our own code. */
#include "gpt.h"
#include "c2o_abi.h"

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

struct hdr {
    uint64_t first_usable, last_usable, entries;
    uint32_t n, esize, array_crc, array_blocks;
    uint8_t guid[16];
};

/* The header block h, found at LBA at: 0 and *o, or -1. */
static int check_header(const uint8_t *h, uint32_t bs, uint64_t nblocks, uint64_t at, struct hdr *o) {
    static const uint8_t sig[8] = { 'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T' };
    for (int i = 0; i < 8; i++)
        if (h[i] != sig[i]) return -1;
    if (le32(h + 8) >> 16 != 1) return -1;                 /* revision 1.x */
    uint32_t hs = le32(h + 12);
    if (hs < 92 || hs > bs) return -1;
    static const uint8_t zero4[4] = { 0, 0, 0, 0 };
    uint32_t c = crc32_ieee(0, h, 16);                      /* the CRC field counts as zero */
    c = crc32_ieee(c, zero4, 4);
    c = crc32_ieee(c, h + 20, hs - 20);
    if (c != le32(h + 16)) return -1;
    if (le64(h + 24) != at || le64(h + 32) >= nblocks) return -1;
    o->first_usable = le64(h + 40);
    o->last_usable = le64(h + 48);
    o->entries = le64(h + 72);
    o->n = le32(h + 80);
    o->esize = le32(h + 84);
    o->array_crc = le32(h + 88);
    for (int i = 0; i < 16; i++) o->guid[i] = h[56 + i];
    /* Usable blocks between the two headers; 128 x 2^n bytes per entry. */
    if (o->first_usable < 2 || o->last_usable >= nblocks - 1 || o->first_usable > o->last_usable) return -1;
    if (o->esize < 128 || o->esize > 4096 || (o->esize & (o->esize - 1)) || !o->n) return -1;
    uint64_t bytes = (uint64_t)o->n * o->esize;
    if (bytes > GPT_ARRAY_MAX) return -1;
    o->array_blocks = (uint32_t)((bytes + bs - 1) / bs);
    /* The entry array: inside the disk, past LBA 1, clear of the usable
     * area and of this header. */
    uint64_t e0 = o->entries, e1 = o->entries + o->array_blocks - 1;
    if (e0 < 2 || e1 >= nblocks - 1 || e1 < e0) return -1;
    if (!(e1 < o->first_usable || e0 > o->last_usable)) return -1;
    if (at >= e0 && at <= e1) return -1;
    return 0;
}

/* UTF-16LE (36 units at most, up to a NUL) → UTF-8; unpaired surrogates
 * become '?'. */
static void name_utf8(const uint8_t *u16, char *out) {
    size_t o = 0;
    for (int i = 0; i < 36; i++) {
        uint32_t c = u16[2 * i] | (uint32_t)u16[2 * i + 1] << 8;
        if (!c) break;
        if (c >= 0xd800 && c <= 0xdbff && i + 1 < 36) {
            uint32_t d = u16[2 * i + 2] | (uint32_t)u16[2 * i + 3] << 8;
            if (d >= 0xdc00 && d <= 0xdfff) {
                c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
                i++;
            } else {
                c = '?';
            }
        } else if (c >= 0xd800 && c <= 0xdfff) {
            c = '?';
        }
        if (c < 0x20 || c == 0x7f || (c >= 0x80 && c < 0xa0)) c = '?';   /* no control characters on the console */
        if (c < 0x80) {
            out[o++] = (char)c;
        } else if (c < 0x800) {
            out[o++] = (char)(0xc0 | c >> 6);
            out[o++] = (char)(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            out[o++] = (char)(0xe0 | c >> 12);
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3f));
            out[o++] = (char)(0x80 | (c & 0x3f));
        } else {
            out[o++] = (char)(0xf0 | c >> 18);
            out[o++] = (char)(0x80 | ((c >> 12) & 0x3f));
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3f));
            out[o++] = (char)(0x80 | (c & 0x3f));
        }
    }
    out[o] = 0;                            /* at most 36 x 3 bytes (a pair is 2 units for 4 bytes) */
}

#define COPY_BAD 1                         /* try_copy: this copy isn't valid */

/* One copy: header at LBA at, then its entries. 0, COPY_BAD, or a read
 * error (negative). */
static int try_copy(gpt_read_fn rd, void *ctx, uint32_t bs, uint64_t nblocks, uint64_t at, uint8_t *scratch,
                    struct gpt_info *out, int *signed_) {
    int r = rd(ctx, at, 1, scratch);
    if (r) return r;
    static const char sig[] = "EFI PART";
    int has_sig = 1;
    for (int i = 0; i < 8; i++)
        if (scratch[i] != (uint8_t)sig[i]) has_sig = 0;
    *signed_ |= has_sig;
    struct hdr h;
    if (check_header(scratch, bs, nblocks, at, &h)) return COPY_BAD;
    uint8_t *arr = scratch + bs;
    if ((r = rd(ctx, h.entries, h.array_blocks, arr))) return r;
    if (crc32_ieee(0, arr, (size_t)h.n * h.esize) != h.array_crc) return COPY_BAD;
    out->first_usable = h.first_usable;
    out->last_usable = h.last_usable;
    for (int i = 0; i < 16; i++) out->disk_guid[i] = h.guid[i];
    out->nparts = 0;
    for (uint32_t i = 0; i < h.n; i++) {
        const uint8_t *e = arr + (size_t)i * h.esize;
        int used = 0;
        for (int k = 0; k < 16; k++) used |= e[k];
        if (!used) continue;
        if (out->nparts == GPT_MAX_PARTS) return COPY_BAD;   /* more partitions than we can show */
        struct gpt_part *p = &out->part[out->nparts];
        p->slot = i + 1;
        for (int k = 0; k < 16; k++) p->type[k] = e[k], p->uniq[k] = e[16 + k];
        p->first = le64(e + 32);
        p->last = le64(e + 40);
        p->attrs = le64(e + 48);
        if (p->first > p->last || p->first < h.first_usable || p->last > h.last_usable) return COPY_BAD;
        name_utf8(e + 56, p->name);
        out->nparts++;
    }
    for (uint32_t a = 0; a < out->nparts; a++)
        for (uint32_t b = a + 1; b < out->nparts; b++)
            if (!(out->part[a].last < out->part[b].first || out->part[b].last < out->part[a].first)) return COPY_BAD;
    return 0;
}

int gpt_read(gpt_read_fn rd, void *ctx, uint32_t bs, uint64_t nblocks, uint8_t *scratch, struct gpt_info *out) {
    out->from = out->primary_ok = out->backup_ok = 0;
    out->nparts = 0;
    /* The smallest table: MBR, header, one array block, one usable block,
     * one array block, header. */
    if ((bs != 512 && bs != 4096) || nblocks < 6) return C2O_ENOENT;
    int signed_ = 0;
    /* A copy that can't be read is a bad copy: the other one may still be
     * fine (a bad sector at LBA 1 must not lose every partition). */
    int rb = try_copy(rd, ctx, bs, nblocks, nblocks - 1, scratch, out, &signed_);
    int b_ok = rb == 0;
    /* The primary second, so its table is the one left in *out when both
     * are good (the backup is only for when it isn't). */
    int rp = try_copy(rd, ctx, bs, nblocks, 1, scratch, out, &signed_);
    out->primary_ok = rp == 0;
    out->backup_ok = b_ok;
    if (out->primary_ok) {
        out->from = GPT_FROM_PRIMARY;
        return 0;
    }
    if (b_ok) {
        /* The primary is bad and may have left half a table in *out: read
         * the backup into it again. */
        int r = try_copy(rd, ctx, bs, nblocks, nblocks - 1, scratch, out, &signed_);
        if (r) return r < 0 ? r : C2O_EINVAL;
        out->primary_ok = 0;
        out->backup_ok = 1;
        out->from = GPT_FROM_BACKUP;
        return 0;
    }
    out->nparts = 0;
    if (signed_) return C2O_EINVAL;
    if (rp < 0) return rp;                 /* nothing readable to say there is or isn't a table */
    if (rb < 0) return rb;
    return C2O_ENOENT;
}

/* ---- GUIDs ---- */
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Text order of the 16 bytes: the first three fields are stored little-endian. */
static const uint8_t order[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };

int gpt_guid_parse(const char *s, uint8_t out[16]) {
    int b = 0;
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return -1;
            continue;
        }
        int hi = hexval(s[i]), lo = s[i] ? hexval(s[i + 1]) : -1;
        if (hi < 0 || lo < 0) return -1;
        out[order[b++]] = (uint8_t)(hi << 4 | lo);
        i++;
    }
    return s[36] ? -1 : 0;
}

void gpt_guid_format(const uint8_t g[16], char out[37]) {
    static const char hex[] = "0123456789ABCDEF";
    int o = 0;
    for (int b = 0; b < 16; b++) {
        if (b == 4 || b == 6 || b == 8 || b == 10) out[o++] = '-';
        out[o++] = hex[g[order[b]] >> 4];
        out[o++] = hex[g[order[b]] & 15];
    }
    out[o] = 0;
}

const char *gpt_type_name(const uint8_t type[16]) {
    static const struct { const char *guid, *name; } known[] = {
        { GPT_TYPE_C2O_BOOTCTL, "c2o-bootctl" }, { GPT_TYPE_C2O_SYS, "c2o-sys" },
        { GPT_TYPE_C2O_DATA, "c2o-data" },       { GPT_TYPE_BASIC_DATA, "basic-data" },
        { GPT_TYPE_ESP, "efi-system" },
    };
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++) {
        uint8_t g[16];
        gpt_guid_parse(known[i].guid, g);
        int same = 1;
        for (int k = 0; k < 16; k++) same &= g[k] == type[k];
        if (same) return known[i].name;
    }
    return "other";
}
