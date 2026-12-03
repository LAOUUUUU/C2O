/* Host tests for the c2fs reader (kernel/fs/c2fs_read.c, disk lane D4),
 * on volumes tools/c2fs.py made (tests/host/c2fs_fixture.py: the big one
 * and its manifest, and a small one to damage):
 *   test_c2fs [big.img big.manifest small.img layouts.txt]
 * Every file's bytes, every directory's entries, links and lookups (both
 * cases in a case-sensitive directory, other spellings in a folding one)
 * as the manifest says; then damage: a bad superblock (the backup is
 * used), a bad inode, directory node, extent node or group descriptor
 * (C2O_EIO, never a crash), a journal with records (C2O_EBUSY); then
 * 5,000 mutated copies of the small volume, walked whole, never reading
 * outside it; and the layout of ~450 sizes, as tools/c2fs.py computes
 * them, matched by c2fs_layout. Our own code. */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "c2fs.h"
#include "c2o_abi.h"
#include "check.h"
#include "gpt.h"

/* ---- volumes: a file read with pread, or bytes in memory ---- */
struct vol {
    int fd;
    uint8_t *mem;
    uint64_t nblocks;
    int out_of_range;
    long holds;
    uint32_t *marks;            /* in memory: one per block, cleared when the bytes change */
    uint64_t mem_blocks;        /* how many blocks mem holds (a test may say the partition is bigger) */
    uint64_t patch_blk;         /* from a file: this block read from patch instead (0: none) */
    const uint8_t *patch;
};

static uint32_t scratch_mark;

static int v_get(void *ctx, uint64_t blk, const uint8_t **data, void **hold, uint32_t **mark) {
    struct vol *v = ctx;
    if (blk >= v->nblocks) {
        v->out_of_range++;
        return C2O_EIO;
    }
    v->holds++;
    if (v->mem) {                                       /* a copy of its own, so ASan sees a read past it */
        uint8_t *b = calloc(1, C2FS_BS);
        if (blk < v->mem_blocks) memcpy(b, v->mem + blk * C2FS_BS, C2FS_BS);   /* past the bytes: zeros */
        *data = b;
        *hold = b;
        *mark = blk < v->mem_blocks ? &v->marks[blk] : &scratch_mark;
        return 0;
    }
    scratch_mark = 0;                                   /* read from the file every time: nothing kept */
    *mark = &scratch_mark;
    uint8_t *b = malloc(C2FS_BS);
    if (pread(v->fd, b, C2FS_BS, (off_t)(blk * C2FS_BS)) != C2FS_BS) memset(b, 0, C2FS_BS);
    if (v->patch && blk == v->patch_blk) memcpy(b, v->patch, C2FS_BS);
    *data = b;
    *hold = b;
    return 0;
}

static void v_put(void *ctx, void *hold) {
    struct vol *v = ctx;
    v->holds--;
    free(hold);
}

static struct c2fs fs;
static struct vol V;

static int open_fs(void) {
    struct c2fs_io io = { &V, v_get, v_put };
    return c2fs_open(&fs, io, V.nblocks);
}

/* ---- walking paths ---- */
static int walk(const char *path, struct c2fs_inode *out) {
    int r = c2fs_iget(&fs, C2FS_ROOT, out);
    if (r) return r;
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != '/') e++;
        uint64_t ino;
        uint16_t type;
        if ((r = c2fs_lookup(&fs, out, p, (size_t)(e - p), &ino, &type))) return r;
        if ((r = c2fs_iget(&fs, ino, out))) return r;
        if (out->type != type) return C2O_EIO;
        p = e;
    }
    return 0;
}

struct crcbuf {
    uint32_t crc;
    uint64_t next;
    int ordered;
};
static int crc_copy(void *cctx, uint64_t at, const void *src, size_t n) {
    struct crcbuf *c = cctx;
    if (at != c->next) c->ordered = 0;
    c->crc = crc32c(c->crc, src, n);
    c->next = at + n;
    return 0;
}

static uint32_t read_crc(const struct c2fs_inode *n, uint64_t off, size_t len, long *got) {
    struct crcbuf c = { 0, 0, 1 };
    *got = c2fs_read(&fs, n, off, len, crc_copy, &c);
    CHECK(c.ordered);
    return c.crc;
}

static void check_manifest(const char *path) {
    FILE *m = fopen(path, "r");
    CHECK(m != 0);
    if (!m) return;
    char line[2048];
    int lines = 0;
    while (fgets(line, sizeof line, m)) {
        lines++;
        line[strcspn(line, "\n")] = 0;
        char kind = line[0];
        char a[600], b[600], c[600], d[600];
        struct c2fs_inode n;
        int k = sscanf(line + 2, "%599s %599s %599s %599s", a, b, c, d);
        if (kind == 'f' && k == 3) {
            CHECK(walk(a, &n) == 0 && n.type == C2O_T_FILE);
            CHECK(n.size == strtoull(b, 0, 10));
            long got;
            uint32_t crc = read_crc(&n, 0, n.size + 100, &got);
            if (got != (long)n.size || crc != (uint32_t)strtoul(c, 0, 16)) fprintf(stderr, "  wrong file %s\n", a);
            CHECK(got == (long)n.size && crc == (uint32_t)strtoul(c, 0, 16));
        } else if (kind == 'z' && k == 2) {
            CHECK(walk(a, &n) == 0 && n.type == C2O_T_FILE && n.size == strtoull(b, 0, 10));
        } else if (kind == 'b' && k == 4) {
            CHECK(walk(a, &n) == 0);
            long got;
            uint64_t off = strtoull(b, 0, 10), len = strtoull(c, 0, 10);
            uint32_t crc = read_crc(&n, off, len, &got);
            if (crc != (uint32_t)strtoul(d, 0, 16)) fprintf(stderr, "  wrong bytes %s at %llu\n", a, (unsigned long long)off);
            CHECK(got == (long)len && crc == (uint32_t)strtoul(d, 0, 16));
        } else if (kind == 'd' && k == 2) {
            CHECK(walk(a, &n) == 0 && n.type == C2O_T_DIR);
            struct c2fs_cursor cur = { 0 };
            char name[256];
            uint16_t nl, t;
            uint64_t ino;
            uint64_t count = 0;
            int r;
            while ((r = c2fs_next(&fs, &n, &cur, name, &nl, &ino, &t)) == 1) {
                count++;
                /* Every listed name looks up to the same inode. */
                if (count % 97 == 1) {
                    uint64_t ino2;
                    uint16_t t2;
                    CHECK(c2fs_lookup(&fs, &n, name, nl, &ino2, &t2) == 0 && ino2 == ino && t2 == t);
                }
            }
            CHECK(r == 0 && count == strtoull(b, 0, 10) && n.size == count);
        } else if (kind == 'l' && k == 2) {
            CHECK(walk(a, &n) == 0 && n.type == C2O_T_LINK);
            char t[4096];
            long r = c2fs_readlink(&fs, &n, t, sizeof t);
            CHECK(r == (long)strlen(b) && !memcmp(t, b, (size_t)r));
            char small[4];
            CHECK(c2fs_readlink(&fs, &n, small, sizeof small) == r && !memcmp(small, b, 4));
        } else if (kind == 'L' && k == 3) {
            CHECK(walk(a, &n) == 0);
            uint64_t ino;
            uint16_t t;
            CHECK(c2fs_lookup(&fs, &n, b, strlen(b), &ino, &t) == 0);
            /* ...and it is the entry stored as c. */
            uint64_t ino2;
            uint16_t t2;
            CHECK(c2fs_lookup(&fs, &n, c, strlen(c), &ino2, &t2) == 0 && ino2 == ino);
        } else if (kind == 'N' && k == 2) {
            CHECK(walk(a, &n) == 0);
            uint64_t ino;
            uint16_t t;
            int r = c2fs_lookup(&fs, &n, b, strlen(b), &ino, &t);
            if (r != C2O_ENOENT) fprintf(stderr, "  found %s in %s\n", b, a);
            CHECK(r == C2O_ENOENT);
        } else {
            CHECK(!"a manifest line");
        }
    }
    fclose(m);
    CHECK(lines > 20);
    printf("  manifest: %d lines checked\n", lines);
}

static void test_big(const char *img, const char *manifest) {
    V = (struct vol){ open(img, O_RDONLY), 0, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(V.fd >= 0);
    V.nblocks = (uint64_t)lseek(V.fd, 0, SEEK_END) / C2FS_BS;
    CHECK(open_fs() == 0 && !fs.used_backup);
    CHECK(!strcmp(fs.sb.label, "fixture") && fs.sb.root == C2FS_ROOT && fs.sb.groups == 16);
    uint64_t fb, fi;
    CHECK(c2fs_counts(&fs, &fb, &fi) == 0 && fb == fs.sb.free_blocks && fi == fs.sb.free_inodes);
    check_manifest(manifest);
    /* Names: other lengths, an empty or too long one. */
    struct c2fs_inode root;
    uint64_t ino;
    uint16_t t;
    CHECK(c2fs_iget(&fs, C2FS_ROOT, &root) == 0);
    CHECK(c2fs_lookup(&fs, &root, "", 0, &ino, &t) == C2O_ENOENT);
    char longname[300];
    memset(longname, 'L', sizeof longname);
    CHECK(c2fs_lookup(&fs, &root, longname, 256, &ino, &t) == C2O_ENOENT);
    /* Inodes out of range, free, reserved. */
    struct c2fs_inode n;
    CHECK(c2fs_iget(&fs, 0, &n) == C2O_ENOENT && c2fs_iget(&fs, 1, &n) == C2O_ENOENT);
    CHECK(c2fs_iget(&fs, fs.sb.inodes + 1, &n) == C2O_ENOENT && c2fs_iget(&fs, fs.sb.inodes, &n) == C2O_ENOENT);
    /* A file read past its end, and one starting past it. */
    CHECK(walk("/hello.txt", &n) == 0);
    long got;
    read_crc(&n, n.size, 10, &got);
    CHECK(got == 0);
    read_crc(&n, 1ull << 62, 10, &got);
    CHECK(got == 0);
    /* An extent from the end of group 0's data into group 1's (both ends
     * data blocks, the run across group 1's bitmaps and inode table): only
     * the same-group rule refuses it. The big volume has 16 groups. */
    {
        uint64_t i = n.ino - 1, g = i / fs.sb.ipg, k = i % fs.sb.ipg;
        uint64_t blk = fs.sb.group0 + g * fs.sb.bpg + 2 + k / 16;
        static uint8_t patch[C2FS_BS];
        CHECK(pread(V.fd, patch, C2FS_BS, (off_t)(blk * C2FS_BS)) == C2FS_BS);
        uint8_t *p = patch + (k % 16) * 256;
        uint64_t phys = fs.sb.group0 + fs.sb.bpg - 1, len = 2 + fs.sb.itable + 2;
        memcpy(p + 104 + 8 + 8, &phys, 8);
        uint32_t l32 = (uint32_t)len, crc;
        memcpy(p + 104 + 8 + 16, &l32, 4);
        crc = c2fs_crc(fs.seed, n.ino, p, 256, 4);
        memcpy(p + 4, &crc, 4);
        V.patch_blk = blk, V.patch = patch;
        struct c2fs_inode h2;
        CHECK(c2fs_iget(&fs, n.ino, &h2) == 0);
        read_crc(&h2, 0, h2.size, &got);
        CHECK(got == C2O_EIO);
        V.patch = 0;
    }
    CHECK(V.out_of_range == 0 && V.holds == 0);
    close(V.fd);
}

/* ---- damage, on the small volume in memory ---- */
static uint8_t *small;
static uint64_t small_blocks;

static void load_small(const char *img) {
    int fd = open(img, O_RDONLY);
    CHECK(fd >= 0);
    small_blocks = (uint64_t)lseek(fd, 0, SEEK_END) / C2FS_BS;
    small = malloc(small_blocks * C2FS_BS);
    CHECK(pread(fd, small, small_blocks * C2FS_BS, 0) == (ssize_t)(small_blocks * C2FS_BS));
    close(fd);
}

static uint8_t *mem;
static uint32_t *marks;
static void fresh(void) {
    memcpy(mem, small, small_blocks * C2FS_BS);
    memset(marks, 0, small_blocks * sizeof *marks);    /* the bytes changed: nothing checked yet */
    V = (struct vol){ -1, mem, small_blocks, 0, 0, marks, small_blocks, 0, 0 };
}

/* Read everything reachable: 0 if all of it read fine, else the first error. */
static long visit(uint64_t ino, int depth) {
    struct c2fs_inode n;
    int r = c2fs_iget(&fs, ino, &n);
    if (r) return r;
    if (n.type == C2O_T_FILE) {
        long got;
        read_crc(&n, 0, n.size > (1 << 20) ? (1 << 20) : n.size, &got);
        return got < 0 ? got : 0;
    }
    if (n.type == C2O_T_LINK) {
        char t[64];
        long l = c2fs_readlink(&fs, &n, t, sizeof t);
        return l < 0 ? l : 0;
    }
    if (depth > 20) return 0;
    struct c2fs_cursor cur = { 0 };
    char name[256];
    uint16_t nl, t;
    uint64_t cino;
    long first = 0;
    int k = 0;
    while ((r = c2fs_next(&fs, &n, &cur, name, &nl, &cino, &t)) == 1 && k++ < 5000) {
        long e = visit(cino, depth + 1);
        if (e && !first) first = e;
        if (k % 37 == 1) {                                /* a sample of lookups by name */
            uint64_t again;
            uint16_t t2;
            int l = c2fs_lookup(&fs, &n, name, nl, &again, &t2);
            if (l && !first) first = l;
        }
    }
    if (r < 0 && !first) first = r;
    return first;
}

static void test_damage(void) {
    mem = malloc(small_blocks * C2FS_BS);
    marks = malloc(small_blocks * sizeof *marks);
    fresh();
    CHECK(open_fs() == 0 && visit(C2FS_ROOT, 0) == 0 && V.holds == 0);
    /* The superblock: the backup takes over. */
    fresh();
    mem[1 * C2FS_BS + 50] ^= 1;
    CHECK(open_fs() == 0 && fs.used_backup && visit(C2FS_ROOT, 0) == 0);
    fresh();
    mem[1 * C2FS_BS + 50] ^= 1;
    mem[(small_blocks - 1) * C2FS_BS + 50] ^= 1;
    CHECK(open_fs() == C2O_EIO);
    /* A journal with records: not mounted until D5 can replay it. */
    fresh();
    uint8_t *sb = mem + C2FS_BS;
    sb[128] = 1;                                     /* head != tail */
    uint32_t crc = c2fs_crc(crc32c(0, sb + 136, 16), 1, sb, 512, 508);
    memcpy(sb + 508, &crc, 4);
    CHECK(open_fs() == C2O_EBUSY);
    /* An unknown incompat feature: refused. */
    fresh();
    sb[24] |= 2;
    crc = c2fs_crc(crc32c(0, sb + 136, 16), 1, sb, 512, 508);
    memcpy(sb + 508, &crc, 4);
    mem[(small_blocks - 1) * C2FS_BS + 50] ^= 1;     /* and no backup to fall back on */
    CHECK(open_fs() == C2O_ENOSYS);
    /* One byte in each metadata structure: the read that needs it fails
     * with EIO, the rest of the volume still reads. */
    fresh();
    CHECK(open_fs() == 0);
    struct c2fs_inode root, n;
    CHECK(c2fs_iget(&fs, C2FS_ROOT, &root) == 0);
    uint64_t droot;
    memcpy(&droot, root.area, 8);                    /* the root directory's tree root */
    mem[droot * C2FS_BS + 100] ^= 0x40;
    uint64_t ino;
    uint16_t t;
    CHECK(c2fs_lookup(&fs, &root, "hello.txt", 9, &ino, &t) == C2O_EIO);
    fresh();
    CHECK(open_fs() == 0);
    mem[2 * C2FS_BS + 3] ^= 1;                       /* group 0's descriptor */
    CHECK(c2fs_iget(&fs, C2FS_ROOT, &n) == C2O_EIO);
    fresh();
    CHECK(open_fs() == 0);
    /* The root inode itself (group 0's table, slot 1). */
    uint64_t table = fs.sb.group0 + 2;
    mem[table * C2FS_BS + 256 + 40] ^= 1;
    CHECK(c2fs_iget(&fs, C2FS_ROOT, &n) == C2O_EIO);
    CHECK(V.out_of_range == 0);
}


/* ---- sealing changed structures again (so the checks past the checksum are reached) ---- */
static uint32_t seed_of(void) { return crc32c(0, mem + C2FS_BS + 136, 16); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint64_t get64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint16_t get16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }

static void seal_sb(uint64_t blk) {
    uint8_t *d = mem + blk * C2FS_BS;
    put32(d + 508, c2fs_crc(crc32c(0, d + 136, 16), blk, d, 512, 508));
}
static void seal_node(uint64_t blk) {
    uint8_t *d = mem + blk * C2FS_BS;
    put32(d + 4, c2fs_crc(seed_of(), blk, d, C2FS_BS, 4));
}
static uint8_t *inode_at(uint64_t ino) {
    uint64_t g = (ino - 1) / fs.sb.ipg, i = (ino - 1) % fs.sb.ipg;
    return mem + (fs.sb.group0 + g * fs.sb.bpg + 2 + i / 16) * C2FS_BS + (i % 16) * 256;
}
static void seal_inode(uint64_t ino) {
    uint8_t *p = inode_at(ino);
    put32(p + 4, c2fs_crc(seed_of(), ino, p, 256, 4));
}
static void seal_gd(uint64_t g) {
    uint8_t *d = mem + (2 + g / 64) * C2FS_BS + (g % 64) * 64;
    put32(d + 60, c2fs_crc(seed_of(), g, d, 64, 60));
}

/* Whatever kind of block blk is, seal it again (the fuzz's "reached the deeper checks" half). */
static void seal_any(uint64_t blk) {
    uint8_t *d = mem + blk * C2FS_BS;
    uint32_t magic;
    memcpy(&magic, d, 4);
    if (blk == 1 || blk == small_blocks - 1) {
        seal_sb(blk);
    } else if (blk >= 2 && blk < 2 + fs.sb.gdt_blocks) {
        for (uint64_t g = (blk - 2) * 64; g < fs.sb.groups && g < (blk - 1) * 64; g++) seal_gd(g);
    } else if (magic == 0x4E545845u || magic == 0x4E524944u) {
        seal_node(blk);
    } else if (blk >= fs.sb.group0) {
        uint64_t g = (blk - fs.sb.group0) / fs.sb.bpg, off = (blk - fs.sb.group0) % fs.sb.bpg;
        if (g < fs.sb.groups && off >= 2 && off < 2 + fs.sb.itable)
            for (uint64_t k = 0; k < 16; k++) {
                uint64_t ino = g * fs.sb.ipg + (off - 2) * 16 + k + 1;
                if (ino >= 2 && get64(inode_at(ino) + 8) == ino) seal_inode(ino);
            }
    }
}

/* ---- one structure at a time, changed and sealed again ---- */
static struct c2fs_inode inode_of(const char *path) {
    struct c2fs_inode n;
    memset(&n, 0, sizeof n);
    CHECK(walk(path, &n) == 0);
    return n;
}
static long list_all(const char *path) {
    struct c2fs_inode d;
    int r = walk(path, &d);
    if (r) return r;
    struct c2fs_cursor cur = { 0 };
    char name[256];
    uint16_t nl, t;
    uint64_t ino;
    long n = 0;
    while ((r = c2fs_next(&fs, &d, &cur, name, &nl, &ino, &t)) == 1)
        if (++n > 100000) return -9999;                  /* looping */
    return r < 0 ? r : n;
}
static long read_whole(const char *path) {
    struct c2fs_inode n;
    int r = walk(path, &n);
    if (r) return r;
    long got;
    read_crc(&n, 0, n.size, &got);
    return got;
}
static int clean(void) { return V.out_of_range == 0 && V.holds == 0; }

/* The leaves of /dir, left to right. */
static int leaves(uint64_t *out, int max) {
    struct c2fs_inode d = inode_of("/dir");
    uint64_t blk = get64(d.area);
    unsigned depth = get16(d.area + 8);
    while (depth--) blk = get64(mem + blk * C2FS_BS + 40 + 16);
    int n = 0;
    while (blk && n < max) {
        out[n++] = blk;
        blk = get64(mem + blk * C2FS_BS + 32);
    }
    return n;
}

static void test_targeted(void) {
    struct c2fs_inode n;
    uint64_t ino;
    uint16_t t;
    /* A valid primary asking for a feature we lack: refused, the backup never tried. */
    fresh();
    mem[C2FS_BS + 24] |= 2;
    seal_sb(1);
    CHECK(open_fs() == C2O_ENOSYS);
    /* A primary whose checksum is right but whose layout isn't: the backup. */
    fresh();
    put64(mem + C2FS_BS + 240, get64(mem + C2FS_BS + 240) + 1);    /* group0 */
    seal_sb(1);
    CHECK(open_fs() == 0 && fs.used_backup);
    fresh();
    put64(mem + C2FS_BS + 72, get64(mem + C2FS_BS + 72) + 1);      /* the journal's start */
    seal_sb(1);
    CHECK(open_fs() == 0 && fs.used_backup);
    /* Only the checksum says a label byte changed. */
    fresh();
    mem[C2FS_BS + 170] ^= 1;
    CHECK(open_fs() == 0 && fs.used_backup);
    /* A volume smaller than its partition, or bigger: neither superblock fits. */
    fresh();
    V.nblocks = small_blocks + 1;
    CHECK(open_fs() == C2O_EIO);
    fresh();
    V.nblocks = small_blocks - 1;
    CHECK(open_fs() == C2O_EIO);

    /* The group descriptor: a free count changed, checksum not. */
    fresh();
    CHECK(open_fs() == 0);
    mem[2 * C2FS_BS + 29] ^= 1;
    uint64_t fb, fi;
    CHECK(c2fs_counts(&fs, &fb, &fi) == C2O_EIO);
    /* ...and a descriptor sealed again but in the wrong place. */
    fresh();
    CHECK(open_fs() == 0);
    put64(mem + 2 * C2FS_BS + 16, get64(mem + 2 * C2FS_BS + 16) + 1);
    seal_gd(0);
    CHECK(c2fs_iget(&fs, C2FS_ROOT, &n) == C2O_EIO);

    /* An inode: a time changed, checksum not (only the checksum knows). */
    fresh();
    CHECK(open_fs() == 0);
    inode_at(C2FS_ROOT)[64] ^= 1;
    CHECK(c2fs_iget(&fs, C2FS_ROOT, &n) == C2O_EIO && clean());

    /* hello.txt's one extent, pointed elsewhere (sealed): bitmaps, the
     * inode table, the journal, the backup superblock, past the end, a wrap. */
    fresh();
    CHECK(open_fs() == 0);
    struct c2fs_inode h = inode_of("/hello.txt");
    uint64_t gs = fs.sb.group0;
    uint64_t bad_phys[] = { gs, gs + 1, gs + 2, gs + 1 + fs.sb.itable, fs.sb.jstart, 2, small_blocks - 1,
                            small_blocks, ~0ull - 1 };
    for (unsigned k = 0; k < sizeof bad_phys / sizeof *bad_phys; k++) {
        fresh();
        put64(inode_at(h.ino) + 104 + 8 + 8, bad_phys[k]);
        seal_inode(h.ino);
        CHECK(open_fs() == 0 && read_whole("/hello.txt") == C2O_EIO && clean());
    }
    fresh();                                          /* first + len wraps */
    put64(inode_at(h.ino) + 104 + 8, ~0ull);
    put32(inode_at(h.ino) + 104 + 8 + 16, 2);
    seal_inode(h.ino);
    uint64_t pb;
    CHECK(open_fs() == 0 && c2fs_iget(&fs, h.ino, &n) == 0 && c2fs_bmap(&fs, &n, 0, &pb) == C2O_EIO);
    fresh();                                          /* a run past the end of its group */
    put32(inode_at(h.ino) + 104 + 8 + 16, (uint32_t)fs.sb.bpg);
    seal_inode(h.ino);
    CHECK(open_fs() == 0 && read_whole("/hello.txt") == C2O_EIO && clean());

    /* pieces.bin's extent tree: the index out of order, the node's count,
     * owner and depth wrong, its extents overlapping. */
    fresh();
    CHECK(open_fs() == 0);
    struct c2fs_inode pc = inode_of("/pieces.bin");
    CHECK(get16(pc.area + 2) == 1);                  /* one level: an index in the inode */
    uint64_t xn = get64(pc.area + 8 + 8);
    fresh();
    {
        uint8_t *a = inode_at(pc.ino) + 104;
        put16(a + 4, 2);                              /* two entries, the second not after the first */
        put64(a + 8 + 16, get64(a + 8));
        put64(a + 8 + 24, xn);
        seal_inode(pc.ino);
        CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());
    }
    fresh();
    put16(mem + xn * C2FS_BS + 26, 170);              /* more than a leaf holds */
    seal_node(xn);
    CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());
    fresh();                                          /* ...with all 169 entries good, so only the count is wrong */
    {
        uint8_t *x = mem + xn * C2FS_BS;
        uint64_t phys = get64(x + 32 + 8);
        for (unsigned k = 0; k < 169; k++) {
            put64(x + 32 + 24 * k, 2 * k);
            put64(x + 32 + 24 * k + 8, phys);
            put32(x + 32 + 24 * k + 16, 1);
        }
        put16(x + 26, 170);
        seal_node(xn);
        CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());
    }
    fresh();
    put64(mem + xn * C2FS_BS + 16, C2FS_ROOT);        /* someone else's */
    seal_node(xn);
    CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());
    fresh();
    put16(mem + xn * C2FS_BS + 24, 1);                /* an index, says its depth */
    seal_node(xn);
    CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());
    fresh();
    put64(mem + xn * C2FS_BS + 32 + 24, 0);           /* the second extent starts inside the first */
    seal_node(xn);
    CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());
    fresh();
    mem[xn * C2FS_BS + 4000] ^= 1;                    /* past the entries: only the checksum knows */
    CHECK(open_fs() == 0 && read_whole("/pieces.bin") == C2O_EIO && clean());

    /* /dir's leaves: records outside the block or in the offset array, a
     * name too long, a count that doesn't fit, keys out of order, a wrong
     * type; the chain looping back, or longer than the directory. */
    fresh();
    CHECK(open_fs() == 0);
    uint64_t lf[64];
    int nl = leaves(lf, 64);
    CHECK(nl >= 3);
    struct c2fs_inode dir = inode_of("/dir");
    uint64_t L0 = lf[0], L1 = lf[1];
    struct { unsigned off, size; uint64_t v; } leafbad[] = {
        { 40, 2, 4090 },                              /* record 0 past the block */
        { 40, 2, 40 },                                /* inside the offset array */
        { 26, 2, 2000 },                              /* count: the offsets would pass the records */
        { 24, 2, 1 },                                 /* depth */
        { 16, 8, C2FS_ROOT },                         /* owner */
    };
    for (unsigned k = 0; k < sizeof leafbad / sizeof *leafbad; k++) {
        fresh();
        uint8_t *d = mem + L0 * C2FS_BS + leafbad[k].off;
        if (leafbad[k].size == 2) put16(d, (uint16_t)leafbad[k].v); else put64(d, leafbad[k].v);
        seal_node(L0);
        CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    }
    uint8_t *l0 = mem + L0 * C2FS_BS;
    unsigned r0 = get16(l0 + 40), r1 = get16(l0 + 42);
    unsigned c0 = get16(l0 + 26), lowest = 0;
    for (unsigned k = 0; k < c0; k++)
        if (get16(l0 + 40 + 2 * k) < get16(l0 + 40 + 2 * lowest)) lowest = k;
    unsigned ro = get16(l0 + 40 + 2 * lowest);
    fresh();
    put16(l0 + 28, (uint16_t)(ro + 1));               /* the records start after one of them */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    put16(l0 + 28, (uint16_t)(40 + 2 * c0 - 1));      /* the records start inside the offsets */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    CHECK(ro + 24 + 300 <= C2FS_BS);
    put16(l0 + ro + 14, 300);                         /* a name longer than names are, inside the block */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    put16(l0 + r0 + 14, (uint16_t)(C2FS_BS - r0 - 23));   /* a name running off the block */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    put16(l0 + 40, (uint16_t)r1), put16(l0 + 42, (uint16_t)r0);   /* two records swapped */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    put16(l0 + r0 + 12, 9);                           /* no such type */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    put64(l0 + r0 + 16, small_blocks * 1000);         /* an inode past the last */
    seal_node(L0);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    /* The chain: the second leaf back to the first, and the directory
     * claiming more blocks than the volume has (the guard alone won't end it). */
    fresh();
    put64(mem + L1 * C2FS_BS + 32, L0);
    seal_node(L1);
    put64(inode_at(dir.ino) + 48, ~0ull >> 1);
    seal_inode(dir.ino);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    fresh();
    put64(mem + L1 * C2FS_BS + 32, L1);               /* a leaf that is its own next */
    seal_node(L1);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    /* ...and a lookup that has to walk on from the second leaf. */
    {
        fresh();
        CHECK(open_fs() == 0);
        uint8_t *l1 = mem + L1 * C2FS_BS;
        unsigned c1 = get16(l1 + 26);
        uint64_t last = get64(l1 + get16(l1 + 40 + 2 * (c1 - 1)));
        uint64_t nextfirst = get64(mem + lf[2] * C2FS_BS + get16(mem + lf[2] * C2FS_BS + 40));
        char q[32];
        int found = 0;
        struct c2fs_inode d2 = inode_of("/dir");
        for (int k = 0; k < 200000 && !found; k++) {
            snprintf(q, sizeof q, "q%d", k);
            uint64_t hh = c2fs_name_hash(fs.sb.hkey, q, strlen(q));
            if (hh > last && hh < nextfirst) found = 1;   /* lands after L1's last key, before L2 */
        }
        CHECK(found);
        if (found) {
            /* descend picks L1 for it (between L1's first key and L2's), finds
             * nothing there, and walks on: into L0 again, once L1's next says so. */
            CHECK(c2fs_lookup(&fs, &d2, q, strlen(q), &ino, &t) == C2O_ENOENT);
            fresh();
            put64(mem + L1 * C2FS_BS + 32, L0);
            seal_node(L1);
            put64(inode_at(dir.ino) + 48, ~0ull >> 1);
            seal_inode(dir.ino);
            CHECK(open_fs() == 0);
            d2 = inode_of("/dir");
            CHECK(c2fs_lookup(&fs, &d2, q, strlen(q), &ino, &t) == C2O_EIO && clean());
        }
    }
    /* The directory says it is one block: the second leaf is one too many. */
    fresh();
    put64(inode_at(dir.ino) + 48, 1);
    seal_inode(dir.ino);
    CHECK(open_fs() == 0 && list_all("/dir") == C2O_EIO && clean());
    /* The root's index node: entries out of order (only when /dir has one). */
    fresh();
    {
        uint64_t root = get64(dir.area);
        if (get16(dir.area + 8)) {
            uint8_t *rn = mem + root * C2FS_BS;
            put64(rn + 40 + 24, get64(rn + 40) );        /* the second separator equal to the first */
            put32(rn + 40 + 24 + 8, 0);
            put32(rn + 40 + 8, 0);
            seal_node(root);
            CHECK(open_fs() == 0);
            struct c2fs_inode d3 = inode_of("/dir");
            CHECK(c2fs_lookup(&fs, &d3, "name-399", 8, &ino, &t) == C2O_EIO && clean());
            fresh();
            put64(rn + 40 + 16, 0);                       /* an entry pointing nowhere */
            seal_node(root);
            CHECK(open_fs() == 0);
            d3 = inode_of("/dir");
            CHECK(list_all("/dir") == C2O_EIO && clean());
            fresh();                                      /* the second entry: a lookup that lands there */
            put64(rn + 40 + 24 + 16, 0);
            seal_node(root);
            uint8_t *l1 = mem + L1 * C2FS_BS;
            const uint8_t *rec = l1 + get16(l1 + 40);
            char nm[256];
            unsigned nlen = get16(rec + 14);
            memcpy(nm, rec + 24, nlen);
            CHECK(open_fs() == 0);
            d3 = inode_of("/dir");
            CHECK(c2fs_lookup(&fs, &d3, nm, nlen, &ino, &t) == C2O_EIO && clean());
        }
    }

    /* Names in a folding directory: not WTF-8 is EILSEQ; elsewhere just not there. */
    fresh();
    CHECK(open_fs() == 0);
    struct c2fs_inode fd = inode_of("/folding"), rt = inode_of("/");
    CHECK(c2fs_lookup(&fs, &fd, "\xff", 1, &ino, &t) == C2O_EILSEQ);
    CHECK(c2fs_lookup(&fs, &fd, "\xed\xa0\x80\xed\xb0\x80", 6, &ino, &t) == C2O_EILSEQ);   /* a pair as two halves */
    CHECK(c2fs_lookup(&fs, &rt, "\xff", 1, &ino, &t) == C2O_ENOENT);
    CHECK(c2fs_lookup(&fs, &fd, "README.txt", 10, &ino, &t) == 0);
    CHECK(clean());
}

/* Mutated volumes: any bytes of the metadata changed (checksums
 * recomputed for some, so the other checks are reached): nothing reads
 * outside the volume, nothing is left held, nothing crashes. */
static void test_fuzz(void) {
    uint64_t x = 77;
    int clean = 0;
    uint64_t meta_end = fs.sb.group0 + 2 + fs.sb.itable + 64;   /* the metadata and the first tree blocks */
    for (int i = 0; i < 5000; i++) {
        fresh();
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        int k = 1 + (int)(x % 4);
        for (int j = 0; j < k; j++) {
            x ^= x << 13, x ^= x >> 7, x ^= x << 17;
            uint64_t blk = (x >> 8) % (meta_end < small_blocks ? meta_end : small_blocks);
            if ((x >> 50) % 8 == 0) blk = fs.sb.group0 + 2 + fs.sb.itable + (x >> 20) % 64;
            mem[blk * C2FS_BS + (x >> 32) % C2FS_BS] ^= (uint8_t)(x >> 56 | 1);
            if ((x >> 40) % 4 != 0) seal_any(blk);       /* most changes sealed again: the deeper checks see them */
        }
        if (open_fs() == 0 && visit(C2FS_ROOT, 0) == 0) clean++;
        CHECK(V.out_of_range == 0 && V.holds == 0);
    }
    printf("  fuzz: %d of 5000 mutated volumes read whole (the rest gave errors, none crashed)\n", clean);
}

/* Every size tools/c2fs.py laid out (or found too small or too big): the same here. */
static void test_layouts(const char *path) {
    FILE *f = fopen(path, "r");
    CHECK(f != 0);
    if (!f) return;
    char line[256];
    int n = 0, wrong = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long long L, v[7];
        struct c2fs_layout l;
        int k = sscanf(line, "%llu %llu %llu %llu %llu %llu %llu %llu", &L, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
        int r = c2fs_layout(L, &l);
        int ok = k == 8 ? r == 0 && l.jlen == v[0] && l.G == v[1] && l.group0 == v[2] && l.bpg == v[3] &&
                              l.groups == v[4] && l.ipg == v[5] && l.itable == v[6]
                        : k == 1 && r == -1;
        if (!ok && wrong++ < 5) fprintf(stderr, "  layout of %llu differs\n", L);
        CHECK(ok);
        n++;
    }
    fclose(f);
    CHECK(n > 400);
    printf("  layouts: %d sizes, the same as tools/c2fs.py\n", n);
}

int main(int argc, char **argv) {
    const char *big = argc > 1 ? argv[1] : "build/host/c2fs/fixture.img";
    const char *man = argc > 2 ? argv[2] : "build/host/c2fs/fixture.manifest";
    const char *sm = argc > 3 ? argv[3] : "build/host/c2fs/small.img";
    const char *lay = argc > 4 ? argv[4] : "build/host/c2fs/layouts.txt";
    test_layouts(lay);
    test_big(big, man);
    load_small(sm);
    test_damage();
    test_targeted();
    fresh();
    CHECK(open_fs() == 0);
    test_fuzz();
    free(small);
    free(mem);
    free(marks);
    CHECK_DONE("test_c2fs");
}
