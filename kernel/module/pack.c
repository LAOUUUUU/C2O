/* Installed support packs (pack.h). Our own code; the checks are
 * c2pack.c's (decision 006), this file is the bookkeeping around them.
 *
 * One sleeping lock covers the pack table. Order: pack lock, then the
 * module lock (kmodule.c), then the VFS lock (taken inside each vfs_*
 * call). The highest serial seen per name lives in this table in RAM
 * until C2O has a disk; it outlives a remove. A pack is read whole (v1: up
 * to kmalloc_max(), 4 MiB). */
#include "c2pack.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmodule.h"
#include "kmutex.h"
#include "pack.h"
#include "vfs.h"

struct packrec {
    char name[C2PACK_NAME_MAX];
    char version[C2PACK_VERSION_MAX];
    uint64_t serial;                 /* the highest seen */
    int known, installed, nfiles, ndeps;
    struct kmodule *mod;
    char deps[C2PACK_MAX_DEPS][C2PACK_NAME_MAX];
};

static struct kmutex lock = KMUTEX_INIT("packs");
static struct packrec packs[PACK_MAX];

static struct packrec *find(const char *name) {
    for (int i = 0; i < PACK_MAX; i++)
        if (packs[i].known && strcmp(packs[i].name, name) == 0) return &packs[i];
    return 0;
}

/* K10: paths here are "/packs/<name>/<file>" (pack names up to 31 bytes,
 * file paths up to 127), so they keep a short buffer of their own; 4 KiB
 * paths (C2O_PATH_MAX) would not fit on a kernel stack several times. */
#define PACK_FS_PATH 256
_Static_assert(PACK_FS_PATH > 8 + C2PACK_NAME_MAX + C2PACK_PATH_MAX, "room for /packs/<name>/<path>");

/* Join a, "/", b into out[PACK_FS_PATH]; 0, or C2O_ENAMETOOLONG. */
static int join(char *out, const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la + 1 + lb >= PACK_FS_PATH) return C2O_ENAMETOOLONG;
    memcpy(out, a, la);
    out[la] = '/';
    memcpy(out + la + 1, b, lb + 1);
    return 0;
}

/* Every directory on the way to path's last component. */
static int make_parents(const char *path) {
    char p[PACK_FS_PATH];
    size_t n = strlen(path);
    memcpy(p, path, n + 1);
    for (size_t i = 1; i < n; i++) {
        if (p[i] != '/') continue;
        p[i] = 0;
        int r = vfs_mkdir("/", p, i);
        p[i] = '/';
        if (r && r != C2O_EEXIST) return r;
    }
    return 0;
}

static int write_file(const char *path, const uint8_t *data, uint64_t size) {
    int r = make_parents(path);
    if (r) return r;
    struct file *f;
    r = vfs_open("/", path, strlen(path), C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL, &f);
    if (r) return r;
    for (uint64_t at = 0; at < size && !r;) {
        uint64_t n = size - at > C2O_IO_MAX ? C2O_IO_MAX : size - at;
        struct iobuf io = IOBUF_KERNEL(data + at);
        long w = vfs_write(f, &io, (size_t)n);
        if (w <= 0) r = w < 0 ? (int)w : C2O_ENOSPC;
        else at += (uint64_t)w;
    }
    vfs_close(f);
    return r;
}

/* Delete the tree at dir (canonical) and dir itself, without recursion:
 * walk down to a directory with no subdirectories, empty it, remove it,
 * start again from the top. One path buffer, so kernel stack stays small. */
static int remove_tree(const char *dir) {
    char path[PACK_FS_PATH];
    size_t base = strlen(dir);
    memcpy(path, dir, base + 1);
    for (;;) {
        struct file *f;
        int r = vfs_open("/", path, strlen(path), C2O_O_READ, &f);
        if (r == C2O_ENOENT && strlen(path) == base) return 0;   /* already gone */
        if (r) return r;
        struct c2o_dirent e;
        int found = 0, isdir = 0;
        while (!found && vfs_readdir(f, &e) == 1) {
            found = 1;
            isdir = e.type == C2O_T_DIR;
        }
        vfs_close(f);
        if (found) {
            char next[PACK_FS_PATH];
            r = join(next, path, e.name);
            if (r) return r;
            if (isdir) {
                memcpy(path, next, strlen(next) + 1);   /* go down */
                continue;
            }
            r = vfs_unlink("/", next, strlen(next));
            if (r) return r;
            continue;
        }
        r = vfs_unlink("/", path, strlen(path));          /* now empty */
        if (r) return r;
        if (strlen(path) == base) return 0;
        memcpy(path, dir, base + 1);                       /* back to the top */
    }
}

static int pack_dir(char *out, const char *name) { return join(out, PACK_ROOT, name); }

int pack_install(const char *cwd, const char *path) {
    void *buf;
    size_t len;
    int r = vfs_read_file(cwd, path, strlen(path), kmalloc_max(), &buf, &len);
    if (r) return r == C2O_EINVAL || r == C2O_EISDIR ? C2O_EBADPACK : r;   /* a directory or device */

    struct c2pack p;
    r = c2pack_open(&p, buf, len, pack_keys, pack_nkeys);
    if (r == C2PACK_ESIG || r == C2PACK_EKEY) {
        kprintf("c2o: pack: %s: not signed by a trusted key\n", path);
        kfree(buf);
        return C2O_ESIG;
    }
    if (r || (r = c2pack_check_payload(&p))) {
        kprintf("c2o: pack: %s: refused (%d)\n", path, r);
        kfree(buf);
        return C2O_EBADPACK;
    }

    kmutex_lock(&lock);
    struct packrec *rec = find(p.name);
    if (rec && rec->installed) r = C2O_EEXIST;
    else if (rec && p.serial < rec->serial) {   /* the same one again is fine */
        kprintf("c2o: pack: %s serial %lu is older than %lu\n", p.name, (unsigned long)p.serial,
                (unsigned long)rec->serial);
        r = C2O_ESTALE;
    }
    for (int i = 0; i < p.ndeps && !r; i++) {
        struct c2pack_dep d;
        c2pack_dep(&p, i, &d);
        struct packrec *dr = find(d.name);
        if (!dr || !dr->installed || dr->serial < d.min_serial) {
            kprintf("c2o: pack: %s needs %s (serial %lu or later)\n", p.name, d.name, (unsigned long)d.min_serial);
            r = C2O_ENOENT;
        }
    }
    if (!rec && !r) {
        for (int i = 0; i < PACK_MAX && !rec; i++)
            if (!packs[i].known) rec = &packs[i];
        if (!rec) r = C2O_ENOSPC;
    }

    char dir[PACK_FS_PATH] = "";
    int created = 0;
    if (!r) r = pack_dir(dir, p.name);
    if (!r) {
        int m = vfs_mkdir("/", PACK_ROOT, sizeof PACK_ROOT - 1);
        if (m && m != C2O_EEXIST) r = m;
    }
    if (!r) r = remove_tree(dir);           /* nothing stale under it */
    if (!r) r = vfs_mkdir("/", dir, strlen(dir));
    if (!r) created = 1;
    for (int i = 0; i < p.nfiles && !r; i++) {
        struct c2pack_file f;
        c2pack_file(&p, i, &f);
        if (f.kind == C2PACK_MODULE) continue;
        char fp[PACK_FS_PATH];
        r = join(fp, dir, f.path);
        if (!r) r = write_file(fp, f.data, f.size);
    }
    struct kmodule *mod = 0;
    if (!r && p.module >= 0) {
        struct c2pack_file f;
        c2pack_file(&p, p.module, &f);
        r = kmodule_load(f.data, (size_t)f.size, p.name, p.module_api, &mod);
        if (r == C2O_ENOEXEC || r == C2O_EINVAL) r = C2O_EBADPACK;
    }
    if (r) {
        if (created) remove_tree(dir);      /* nothing left behind */
        kmutex_unlock(&lock);
        kfree(buf);
        return r;
    }

    memset(rec, 0, sizeof *rec);
    memcpy(rec->name, p.name, sizeof rec->name);
    memcpy(rec->version, p.version, sizeof rec->version);
    rec->serial = p.serial;
    rec->known = rec->installed = 1;
    rec->nfiles = p.nfiles;
    rec->ndeps = p.ndeps;
    rec->mod = mod;
    for (int i = 0; i < p.ndeps; i++) {
        struct c2pack_dep d;
        c2pack_dep(&p, i, &d);
        memcpy(rec->deps[i], d.name, sizeof rec->deps[i]);
    }
    kprintf("c2o: pack: installed %s %s (serial %lu, %d files%s)\n", rec->name, rec->version,
            (unsigned long)rec->serial, rec->nfiles, mod ? ", module loaded" : "");
    kmutex_unlock(&lock);
    kfree(buf);
    return 0;
}

int pack_remove(const char *name) {
    kmutex_lock(&lock);
    struct packrec *rec = find(name);
    int r = rec && rec->installed ? 0 : C2O_ENOENT;
    for (int i = 0; i < PACK_MAX && !r; i++) {
        if (!packs[i].installed || &packs[i] == rec) continue;
        for (int k = 0; k < packs[i].ndeps; k++)
            if (strcmp(packs[i].deps[k], name) == 0) {
                kprintf("c2o: pack: %s is needed by %s\n", name, packs[i].name);
                r = C2O_EBUSY;
            }
    }
    if (!r && rec->mod) {
        r = kmodule_unload(rec->mod);
        if (r) kprintf("c2o: pack: %s: its module is in use\n", name);
        else rec->mod = 0;
    }
    char dir[PACK_FS_PATH];
    if (!r) {
        /* The module is gone: the pack counts as removed even if some of
         * its files can't be (a reinstall clears the tree first). */
        rec->installed = 0;   /* the serial stays: anti-rollback */
        r = pack_dir(dir, name);
        if (!r) r = remove_tree(dir);
        if (r) kprintf("c2o: pack: removed %s, but some of its files stay (%d)\n", name, r);
        else kprintf("c2o: pack: removed %s\n", name);
    }
    kmutex_unlock(&lock);
    return r;
}

int pack_list(struct c2o_packinfo *out, int max) {
    kmutex_lock(&lock);
    int n = 0;
    for (int i = 0; i < PACK_MAX; i++) {
        if (!packs[i].known) continue;
        if (n < max) {
            struct c2o_packinfo *o = &out[n];
            memset(o, 0, sizeof *o);
            memcpy(o->name, packs[i].name, sizeof o->name);
            memcpy(o->version, packs[i].version, sizeof o->version);
            o->serial = packs[i].serial;
            o->installed = (uint32_t)packs[i].installed;
            o->module = packs[i].mod != 0;
            o->nfiles = (uint32_t)packs[i].nfiles;
            o->ndeps = (uint32_t)packs[i].ndeps;
        }
        n++;
    }
    kmutex_unlock(&lock);
    return n;
}
