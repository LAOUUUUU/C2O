/* Host tests for the GPT reader and the CRCs (kernel/blk/gpt.c,
 * kernel/lib/crc32.c; disk lane D2). A small GPT writer here makes good
 * tables and every kind of broken one; images made by tools/mkdisk.py and
 * (on a Mac) by macOS's diskutil are read too when given as arguments:
 *   test_gpt [mkdisk.img [mac.img]]
 * Then 300,000 mutated tables must never crash, read outside the disk or
 * yield a partition outside the usable area. Our own code. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "check.h"
#include "gpt.h"

/* ---- a disk in memory ---- */
struct mdisk {
    uint8_t *d;
    uint32_t bs;
    uint64_t nblocks;
    int reads_out_of_range;
    uint64_t bad_lba;                  /* a block that can't be read (0: none) */
};

static int mread(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    struct mdisk *m = ctx;
    if (m->bad_lba && m->bad_lba >= lba && m->bad_lba < lba + count) return C2O_EIO;
    if (lba >= m->nblocks || count > m->nblocks - lba) {
        m->reads_out_of_range++;
        return C2O_EIO;
    }
    memcpy(buf, m->d + lba * m->bs, (size_t)count * m->bs);
    return 0;
}

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* A reference CRC-32, bit by bit (not the code under test). */
static uint32_t ref_crc(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xedb88320u : c >> 1;
    }
    return ~c;
}

struct spec {
    uint64_t first, last;
    const char *type;
    const char *name;
};

/* Write a whole GPT (protective MBR, primary, backup) for parts. */
static void write_gpt(struct mdisk *m, const struct spec *p, int np, uint32_t nent, uint32_t esize) {
    uint32_t bs = m->bs;
    uint64_t last = m->nblocks - 1;
    uint64_t arr_blocks = ((uint64_t)nent * esize + bs - 1) / bs;
    memset(m->d, 0, (size_t)(m->nblocks * bs));
    uint8_t *mbr = m->d;
    mbr[446 + 4] = 0xee;
    put32(mbr + 446 + 8, 1);
    put32(mbr + 446 + 12, last > 0xffffffffu ? 0xffffffffu : (uint32_t)last);
    mbr[510] = 0x55, mbr[511] = 0xaa;
    uint8_t *arr = calloc(1, arr_blocks * bs);
    for (int i = 0; i < np; i++) {
        uint8_t *e = arr + (size_t)i * esize;
        if (p[i].type) gpt_guid_parse(p[i].type, e);
        e[16] = (uint8_t)(i + 1);
        put64(e + 32, p[i].first);
        put64(e + 40, p[i].last);
        for (int k = 0; p[i].name && p[i].name[k]; k++) e[56 + 2 * k] = (uint8_t)p[i].name[k];
    }
    uint32_t acrc = ref_crc(arr, (size_t)nent * esize);
    for (int copy = 0; copy < 2; copy++) {
        uint64_t my = copy ? last : 1, alt = copy ? 1 : last;
        uint64_t ent = copy ? last - arr_blocks : 2;
        uint8_t *h = m->d + my * bs;
        memcpy(h, "EFI PART", 8);
        put32(h + 8, 0x00010000);
        put32(h + 12, 92);
        put64(h + 24, my);
        put64(h + 32, alt);
        put64(h + 40, 2 + arr_blocks);
        put64(h + 48, last - arr_blocks - 1);
        for (int k = 0; k < 16; k++) h[56 + k] = (uint8_t)(0xd0 + k);
        put64(h + 72, ent);
        put32(h + 80, nent);
        put32(h + 84, esize);
        put32(h + 88, acrc);
        put32(h + 16, 0);
        put32(h + 16, ref_crc(h, 92));
        memcpy(m->d + ent * bs, arr, (size_t)arr_blocks * bs);
    }
    free(arr);
}

/* After changing a header's array fields: the array CRC over what they
 * now say (when it lies on the disk), so only the rule under test can
 * refuse the header. */
static void rehash_array(struct mdisk *m, uint64_t lba) {
    uint8_t *h = m->d + lba * m->bs;
    uint64_t ent = (uint64_t)h[72] | (uint64_t)h[73] << 8 | (uint64_t)h[74] << 16 | (uint64_t)h[75] << 24;
    uint64_t bytes = (uint64_t)get32(h + 80) * get32(h + 84);
    if (ent < m->nblocks && bytes <= (m->nblocks - ent) * m->bs) put32(h + 88, ref_crc(m->d + ent * m->bs, bytes));
}

static void rehash_header(struct mdisk *m, uint64_t lba) {
    uint8_t *h = m->d + lba * m->bs;
    put32(h + 16, 0);
    put32(h + 16, ref_crc(h, get32(h + 12) <= m->bs ? get32(h + 12) : 92));
}

static uint8_t *scratch;
static struct gpt_info info;

static int rd(struct mdisk *m) { return gpt_read(mread, m, m->bs, m->nblocks, scratch, &info); }

static struct mdisk disk(uint32_t bs, uint64_t nblocks) {
    struct mdisk m = { calloc(1, (size_t)(bs * nblocks)), bs, nblocks, 0, 0 };
    return m;
}

static void test_crc(void) {
    CHECK(crc32_ieee(0, "123456789", 9) == 0xcbf43926u);
    CHECK(crc32c(0, "123456789", 9) == 0xe3069283u);
    CHECK(crc32_ieee(crc32_ieee(0, "1234", 4), "56789", 5) == 0xcbf43926u);
    CHECK(crc32c(crc32c(0, "12345", 5), "6789", 4) == 0xe3069283u);
    CHECK(crc32_ieee(0, "", 0) == 0);
    uint8_t buf[1000];
    for (int i = 0; i < 1000; i++) buf[i] = (uint8_t)(i * 31 + 7);
    CHECK(crc32_ieee(0, buf, sizeof buf) == ref_crc(buf, sizeof buf));
}

static void test_guid(void) {
    uint8_t g[16];
    char s[37];
    CHECK(gpt_guid_parse(GPT_TYPE_BASIC_DATA, g) == 0);
    static const uint8_t want[16] = { 0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44,
                                      0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7 };   /* as macOS wrote it */
    CHECK(!memcmp(g, want, 16));
    gpt_guid_format(g, s);
    CHECK_STR(s, GPT_TYPE_BASIC_DATA);
    CHECK(gpt_guid_parse("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7", g) == 0 && !memcmp(g, want, 16));
    CHECK(gpt_guid_parse("EBD0A0A2-B9E5-4433-87C0-68B6B72699C", g) == -1);
    CHECK(gpt_guid_parse("EBD0A0A2B9E5-4433-87C0-68B6B72699C7", g) == -1);
    CHECK(gpt_guid_parse("EBD0A0A2-B9E5-4433-87C0-68B6B72699CG", g) == -1);
    CHECK(gpt_guid_parse("EBD0A0A2-B9E5-4433-87C0-68B6B72699C77", g) == -1);
    CHECK(gpt_guid_parse(GPT_TYPE_C2O_DATA, g) == 0);
    CHECK_STR(gpt_type_name(g), "c2o-data");
    gpt_guid_parse(GPT_TYPE_C2O_SYS, g);
    CHECK_STR(gpt_type_name(g), "c2o-sys");
    gpt_guid_parse(GPT_TYPE_C2O_BOOTCTL, g);
    CHECK_STR(gpt_type_name(g), "c2o-bootctl");
    gpt_guid_parse(GPT_TYPE_ESP, g);
    CHECK_STR(gpt_type_name(g), "efi-system");
    memset(g, 0x11, 16);
    CHECK_STR(gpt_type_name(g), "other");
}

static const struct spec three[3] = {
    { 2048, 2175, GPT_TYPE_C2O_BOOTCTL, "c2o-bootctl" },
    { 4096, 8191, GPT_TYPE_C2O_SYS, "c2o-sys-a" },
    { 8192, 16000, GPT_TYPE_C2O_DATA, "c2o-data" },
};

static void test_good(void) {
    for (int b = 0; b < 2; b++) {
        uint32_t bs = b ? 4096 : 512;
        uint64_t n = b ? 4096 : 20480;
        struct mdisk m = disk(bs, n);
        struct spec p[3];
        memcpy(p, three, sizeof p);
        if (b) p[0].first = 6, p[0].last = 21, p[1].first = 40, p[1].last = 1000, p[2].first = 1001, p[2].last = 4000;
        write_gpt(&m, p, 3, 128, 128);
        CHECK(rd(&m) == 0);
        CHECK(info.from == GPT_FROM_PRIMARY && info.primary_ok && info.backup_ok);
        CHECK(info.nparts == 3 && info.part[0].slot == 1 && info.part[2].slot == 3);
        CHECK(info.part[1].first == p[1].first && info.part[1].last == p[1].last);
        CHECK_STR(info.part[2].name, "c2o-data");
        CHECK_STR(gpt_type_name(info.part[0].type), "c2o-bootctl");
        CHECK(info.disk_guid[0] == 0xd0 && info.first_usable == (b ? 6 : 34));
        CHECK(m.reads_out_of_range == 0);
        free(m.d);
    }
    /* An unused slot between used ones keeps the slot numbers. */
    struct mdisk m = disk(512, 20480);
    struct spec p[3];
    memcpy(p, three, sizeof p);
    p[1].type = 0;
    write_gpt(&m, p, 3, 128, 128);
    CHECK(rd(&m) == 0 && info.nparts == 2 && info.part[1].slot == 3);
    /* Bigger entries (256 bytes), fewer of them. */
    write_gpt(&m, three, 3, 64, 256);
    CHECK(rd(&m) == 0 && info.nparts == 3);
    /* No GPT at all. */
    memset(m.d, 0, 512 * 20480);
    CHECK(rd(&m) == C2O_ENOENT);
    free(m.d);
}

static void test_damage(void) {
    struct mdisk m = disk(512, 20480);
    uint64_t last = m.nblocks - 1;
    /* Primary's CRC broken: the backup is used. */
    write_gpt(&m, three, 3, 128, 128);
    m.d[512 + 16] ^= 1;
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_BACKUP && !info.primary_ok && info.backup_ok && info.nparts == 3);
    /* Primary's entries broken (array CRC): the backup. */
    write_gpt(&m, three, 3, 128, 128);
    m.d[2 * 512 + 40] ^= 0x80;
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_BACKUP && info.part[0].first == 2048);
    /* Backup broken only: the primary, and it says so. */
    write_gpt(&m, three, 3, 128, 128);
    m.d[last * 512 + 3] ^= 1;
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_PRIMARY && !info.backup_ok);
    /* Both broken: refused. */
    write_gpt(&m, three, 3, 128, 128);
    m.d[512 + 16] ^= 1;
    m.d[last * 512 + 16] ^= 1;
    CHECK(rd(&m) == C2O_EINVAL);
    /* Header fields out of range, CRC recomputed so only the rule catches it. */
    struct { int off, bytes; uint64_t v; const char *what; } bad[] = {
        { 8, 4, 0x00020000, "revision 2.0" },
        { 12, 4, 91, "header too small" },
        { 12, 4, 513, "header bigger than a block" },
        { 24, 8, 7, "MyLBA" },
        { 40, 8, 1, "first usable over the header" },
        { 48, 8, 20479, "last usable over the backup" },
        { 40, 8, 20000, "first usable after last usable" },
        { 72, 8, 20470, "entries over the backup" },
        { 72, 8, 100, "entries inside the usable area" },
        { 0, 4, 0x20494658, "signature XFI " },
        { 72, 8, 0, "entries at LBA 0" },
        { 80, 4, 0, "no entries" },
        { 80, 4, 1000000, "an array too big" },
        { 84, 4, 100, "entry size not 128 x 2^n" },
        { 84, 4, 192, "entry size 192" },          /* 128 x 192 = 24 KiB: still clear of the usable area */
        { 84, 4, 64, "entry size 64" },
        { 32, 8, 20479 + 5, "AlternateLBA past the disk" },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        write_gpt(&m, three, 3, 128, 128);
        uint8_t *h = m.d + 512;
        if (bad[i].bytes == 4) put32(h + bad[i].off, (uint32_t)bad[i].v);
        else put64(h + bad[i].off, bad[i].v);
        if (bad[i].off >= 72) rehash_array(&m, 1);
        rehash_header(&m, 1);
        int r = rd(&m);
        if (!(r == 0 && info.from == GPT_FROM_BACKUP)) fprintf(stderr, "  bad header field not refused: %s\n", bad[i].what);
        CHECK(r == 0 && info.from == GPT_FROM_BACKUP);
        CHECK(m.reads_out_of_range == 0);
    }
    /* Partitions: reversed, outside the usable area, overlapping: the
     * table is refused (both copies say the same). */
    struct spec p[3];
    const char *why[] = { "reversed", "before first usable", "after last usable", "overlap", "overlap at one block" };
    for (int k = 0; k < 5; k++) {
        memcpy(p, three, sizeof p);
        if (k == 0) p[1].first = 9000, p[1].last = 8999;
        if (k == 1) p[0].first = 10;
        if (k == 2) p[2].last = 20470;
        if (k == 3) p[1].last = 8500;
        if (k == 4) p[1].last = 8192;
        write_gpt(&m, p, 3, 128, 128);
        int r = rd(&m);
        if (r != C2O_EINVAL) fprintf(stderr, "  partitions not refused: %s\n", why[k]);
        CHECK(r == C2O_EINVAL);
    }
    /* Entries of 192 bytes (not 128 x 2^n), in a table that would read
     * fine at that stride: refused for the size alone. */
    write_gpt(&m, three, 1, 64, 256);
    put32(m.d + 512 + 80, 85);
    put32(m.d + 512 + 84, 192);
    rehash_array(&m, 1);
    rehash_header(&m, 1);
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_BACKUP);
    /* Entries of 64 bytes filling the 64 KiB the reader takes: a 128-byte
     * entry read at that stride would run past the buffer (ASan). */
    write_gpt(&m, three, 0, 512, 128);                    /* every entry unused... */
    {
        uint8_t *lastent = m.d + 2 * 512 + 1023 * 64;       /* ...but the last 64-byte one */
        memset(lastent, 0x5a, 16);
        put64(lastent + 32, 2048);
        put64(lastent + 40, 2100);
    }
    put32(m.d + 512 + 80, 1024);
    put32(m.d + 512 + 84, 64);
    rehash_array(&m, 1);
    rehash_header(&m, 1);
    {
        uint8_t *exact = malloc(GPT_ARRAY_MAX + 512);     /* no slack: an overrun is seen */
        int r = gpt_read(mread, &m, 512, m.nblocks, exact, &info);
        CHECK(r == 0 && info.from == GPT_FROM_BACKUP);
        free(exact);
    }
    /* An entry array bigger than the reader's buffer (1024 x 128 = 128 KiB),
     * on a disk with room for it: refused, never read. */
    write_gpt(&m, three, 3, 1024, 128);
    CHECK(rd(&m) == C2O_EINVAL);
    /* The primary's partitions overlap (its CRCs are fine): the backup's
     * table, all of it, not half of the primary's. */
    write_gpt(&m, three, 3, 128, 128);
    put64(m.d + 2 * 512 + 128 + 40, 8500);           /* the primary's p2 runs into p3 */
    put32(m.d + 512 + 88, ref_crc(m.d + 2 * 512, 128 * 128));
    rehash_header(&m, 1);
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_BACKUP && info.nparts == 3 && info.part[1].last == 8191);
    /* A used entry past the ones we keep: refused, not silently dropped. */
    struct spec many[GPT_MAX_PARTS + 1];
    for (int i = 0; i <= GPT_MAX_PARTS; i++) many[i] = (struct spec){ 2048 + (uint64_t)i * 8, 2048 + (uint64_t)i * 8 + 7, GPT_TYPE_BASIC_DATA, "p" };
    write_gpt(&m, many, GPT_MAX_PARTS, 128, 128);
    CHECK(rd(&m) == 0 && info.nparts == GPT_MAX_PARTS);
    write_gpt(&m, many, GPT_MAX_PARTS + 1, 256, 128);
    CHECK(rd(&m) == C2O_EINVAL);
    /* Both copies valid but different: the primary's table wins, all of it. */
    write_gpt(&m, three, 3, 128, 128);
    {
        uint8_t *be = m.d + (last - 32) * 512;
        put64(be + 2 * 128 + 32, 9000);                    /* the backup's p3 starts elsewhere */
        put32(m.d + last * 512 + 88, ref_crc(be, 128 * 128));
        rehash_header(&m, last);
        CHECK(rd(&m) == 0 && info.from == GPT_FROM_PRIMARY && info.backup_ok && info.part[2].first == 8192);
    }
    /* A copy that can't be read is a bad copy, not the end. */
    write_gpt(&m, three, 3, 128, 128);
    m.bad_lba = 1;
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_BACKUP && info.nparts == 3);
    m.bad_lba = 3;                                         /* in the primary's entry array */
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_BACKUP);
    m.bad_lba = last;
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_PRIMARY && !info.backup_ok);
    memset(m.d, 0, 512 * 20480);                           /* no table, and LBA 1 unreadable: the error */
    m.bad_lba = 1;
    CHECK(rd(&m) == C2O_EIO);
    m.bad_lba = 0;
    /* A disk too small to hold a GPT. */
    struct mdisk tiny = disk(512, 20);
    CHECK(rd(&tiny) == C2O_ENOENT && tiny.reads_out_of_range == 0);
    free(tiny.d);
    free(m.d);
}

/* Names: UTF-16LE to UTF-8, stopping at a NUL, 36 units at most. */
static void test_names(void) {
    struct mdisk m = disk(512, 20480);
    write_gpt(&m, three, 1, 128, 128);
    uint8_t *e = m.d + 2 * 512;
    memset(e + 56, 0, 72);
    static const uint16_t nm[] = { 'A', 0xe9, 0x20ac, 0xd83d, 0xde00, 0xdc00, 'z' };   /* A é € 😀, a lone low surrogate, z */
    for (int i = 0; i < 7; i++) e[56 + 2 * i] = (uint8_t)nm[i], e[57 + 2 * i] = (uint8_t)(nm[i] >> 8);
    put32(m.d + 512 + 88, ref_crc(e, 128 * 128));
    rehash_header(&m, 1);
    CHECK(rd(&m) == 0);
    CHECK_STR(info.part[0].name, "A\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80?z");
    for (int i = 0; i < 36; i++) e[56 + 2 * i] = 'x', e[57 + 2 * i] = 0;     /* 36 units, no NUL */
    put32(m.d + 512 + 88, ref_crc(e, 128 * 128));
    rehash_header(&m, 1);
    CHECK(rd(&m) == 0 && strlen(info.part[0].name) == 36);
    /* Control characters never reach the console; a high surrogate as the
     * 36th unit has no partner. */
    memset(e + 56, 0, 72);
    static const uint16_t ctl[] = { 'a', '\n', 0x1b, '[', 0x7f, 0x85, 'b' };
    for (int i = 0; i < 7; i++) e[56 + 2 * i] = (uint8_t)ctl[i], e[57 + 2 * i] = (uint8_t)(ctl[i] >> 8);
    put32(m.d + 512 + 88, ref_crc(e, 128 * 128));
    rehash_header(&m, 1);
    CHECK(rd(&m) == 0);
    CHECK_STR(info.part[0].name, "a??[??b");
    for (int i = 0; i < 35; i++) e[56 + 2 * i] = 'y', e[57 + 2 * i] = 0;
    e[56 + 70] = 0x3d, e[57 + 70] = 0xd8;                  /* unit 35: 0xD83D */
    e[128] = 0x00, e[129] = 0xdc;                          /* the next entry starts like a low surrogate */
    put64(e + 128 + 32, 9000), put64(e + 128 + 40, 9100);  /* and is a valid partition */
    put32(m.d + 512 + 88, ref_crc(e, 128 * 128));
    rehash_header(&m, 1);
    CHECK(rd(&m) == 0 && strlen(info.part[0].name) == 36 && info.part[0].name[35] == '?');
    free(m.d);
}

/* Images made by other writers. */
static void test_file(const char *path, int from_mac) {
    FILE *f = fopen(path, "rb");
    if (!f) { CHECK(!"open image"); return; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n == 0) {                                         /* mk/disk.mk leaves it empty off a Mac */
        fclose(f);
        printf("  %s is empty (no diskutil here): skipped\n", path);
        return;
    }
    struct mdisk m = { malloc((size_t)n), 512, (uint64_t)n / 512, 0, 0 };
    CHECK(fread(m.d, 1, (size_t)n, f) == (size_t)n);
    fclose(f);
    CHECK(rd(&m) == 0 && info.from == GPT_FROM_PRIMARY && info.primary_ok && info.backup_ok);
    if (from_mac) {
        CHECK(info.nparts == 1);
        CHECK_STR(gpt_type_name(info.part[0].type), "basic-data");
        CHECK(info.part[0].first >= info.first_usable && info.part[0].last <= info.last_usable);
        printf("  macOS's image: 1 partition, LBA %llu-%llu\n", (unsigned long long)info.part[0].first,
               (unsigned long long)info.part[0].last);
    } else {
        /* tools/mkdisk.py --layout test: bootctl, sys-a, sys-b, data, xfer. */
        CHECK(info.nparts == 5);
        static const char *names[] = { "c2o-bootctl", "c2o-sys-a", "c2o-sys-b", "c2o-data", "c2o-xfer" };
        static const char *types[] = { "c2o-bootctl", "c2o-sys", "c2o-sys", "c2o-data", "basic-data" };
        for (int i = 0; i < 5 && i < (int)info.nparts; i++) {
            CHECK_STR(info.part[i].name, names[i]);
            CHECK_STR(gpt_type_name(info.part[i].type), types[i]);
            CHECK(info.part[i].first % 2048 == 0);   /* 1 MiB aligned */
        }
    }
    free(m.d);
}

/* Mutations of a good table: never a crash, a read off the disk, or a
 * partition outside the usable area or overlapping another. */
static void fuzz(uint32_t bs, int rounds) {
    uint64_t nb = bs == 512 ? 4096 : 1024;
    struct mdisk good = disk(bs, nb), m = disk(bs, nb);
    struct spec p[3] = { { 40, 99, GPT_TYPE_C2O_BOOTCTL, "a" }, { 100, 499, GPT_TYPE_C2O_SYS, "b" },
                         { 500, 1000, GPT_TYPE_C2O_DATA, "c" } };
    write_gpt(&good, p, 3, 128, 128);
    uint64_t x = 99 + bs;
    int ok = 0;
    for (int i = 0; i < rounds; i++) {
        memcpy(m.d, good.d, (size_t)bs * nb);
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        int k = 1 + (int)(x % 6);
        for (int j = 0; j < k; j++) {
            x ^= x << 13, x ^= x >> 7, x ^= x << 17;
            uint64_t where = (x >> 8) % 3;   /* header block, entry array, backup header block */
            uint64_t base = where == 0 ? bs : where == 1 ? 2ull * bs : (nb - 1) * bs;
            m.d[base + (x >> 20) % (where == 1 ? 128 * 128 : bs)] ^= (uint8_t)(x >> 40 | 1);
        }
        if ((x >> 60) & 1) rehash_header(&m, 1);   /* let some reach the rules past the CRC */
        m.reads_out_of_range = 0;
        if (rd(&m) == 0) {
            ok++;
            for (uint32_t a = 0; a < info.nparts; a++) {
                CHECK(info.part[a].first <= info.part[a].last);
                CHECK(info.part[a].first >= info.first_usable && info.part[a].last <= info.last_usable);
                CHECK(info.last_usable < m.nblocks);
                for (uint32_t b = a + 1; b < info.nparts; b++)
                    CHECK(info.part[a].last < info.part[b].first || info.part[b].last < info.part[a].first);
            }
        }
        CHECK(m.reads_out_of_range == 0);
    }
    printf("  fuzz at %u-byte blocks: %d of %d mutated tables accepted (all within the rules)\n", bs, ok, rounds);
    free(good.d);
    free(m.d);
}

static void test_fuzz(void) {
    fuzz(512, 300000);
    fuzz(4096, 100000);
}

int main(int argc, char **argv) {
    scratch = malloc(GPT_ARRAY_MAX + 4096);
    test_crc();
    test_guid();
    test_good();
    test_damage();
    test_names();
    /* The images mk/disk.mk makes (mac.img only where diskutil exists). */
    const char *mk = argc > 1 ? argv[1] : "build/host/gpt/test.img";
    const char *mac = argc > 2 ? argv[2] : "build/host/gpt/mac.img";
    FILE *f;
    if ((f = fopen(mk, "rb"))) { fclose(f); test_file(mk, 0); }
    else CHECK(!"no mkdisk.py image (make builds build/host/gpt/test.img)");
    if ((f = fopen(mac, "rb"))) { fclose(f); test_file(mac, 1); }
    else printf("  no macOS-made image here (not a Mac): skipped\n");
    test_fuzz();
    free(scratch);
    CHECK_DONE("test_gpt");
}
