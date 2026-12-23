/* Installed support packs (pack.h). Our own code; the checks are
 * c2pack.c's (decision 006), this file is the bookkeeping around them.
 *
 * One sleeping lock covers the pack table. Order: pack lock, then the
 * module lock (kmodule.c), then the VFS lock (taken inside each vfs_*
 * call). The highest serial seen per name lives in this table; it
 * outlives a remove. A pack is read whole (v1: up to kmalloc_max(), 4 MiB).
 *
 * D6: with /data mounted (pack_boot), /packs links to /data/packs and every
 * installed pack is kept as /data/packs/.store/<name>.c2pack, with the
 * serials in /data/packs/.serials ("name serial" lines), so a reboot
 * installs them again, checked again, files rewritten from the pack. */
#include "c2pack.h"
#include "cred.h"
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
static char store_dir[64];               /* D6: ".../.store", or "" (no disk) */
static char serials_path[64];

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
    r = vfs_open_mode("/", path, strlen(path), C2O_O_WRITE | C2O_O_CREATE | C2O_O_EXCL,
                      vfs_archive_mode(data, (size_t)size), &f);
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

/* ---- D6: what survives a reboot ---- */
static int store_path(char *out, const char *name, const char *ext) {
    size_t a = strlen(store_dir), b = strlen(name), c = strlen(ext);
    if (a + 1 + b + c >= PACK_FS_PATH) return C2O_ENAMETOOLONG;
    memcpy(out, store_dir, a);
    out[a] = '/';
    memcpy(out + a + 1, name, b);
    memcpy(out + a + 1 + b, ext, c + 1);
    return 0;
}

/* Write data to path by way of path + ".new" and a rename: the old one or
 * the new one, whole, whatever happens. */
static int save_file(const char *path, const void *data, size_t size) {
    char tmp[PACK_FS_PATH];
    size_t n = strlen(path);
    if (n + 5 > PACK_FS_PATH) return C2O_ENAMETOOLONG;
    memcpy(tmp, path, n);
    memcpy(tmp + n, ".new", 5);
    vfs_unlink("/", tmp, strlen(tmp));
    int r = write_file(tmp, data, size);
    if (!r) r = vfs_rename("/", tmp, strlen(tmp), path, n, 0);
    if (r) vfs_unlink("/", tmp, strlen(tmp));
    return r;
}

static int save_serials(void) {
    char *t = kmalloc(PACK_MAX * (C2PACK_NAME_MAX + 24));
    if (!t) return C2O_ENOMEM;
    size_t at = 0;
    for (int i = 0; i < PACK_MAX; i++) {
        if (!packs[i].known) continue;
        size_t l = strlen(packs[i].name);
        memcpy(t + at, packs[i].name, l);
        at += l;
        t[at++] = ' ';
        char d[24];
        int k = 0;
        uint64_t v = packs[i].serial;
        do d[k++] = (char)('0' + v % 10); while ((v /= 10));
        while (k) t[at++] = d[--k];
        t[at++] = '\n';
    }
    int r = save_file(serials_path, t, at);
    kfree(t);
    return r;
}

/* Under the lock, after an install or a remove: the store and serials
 * updated and on the disk. */
static int persist(const char *name, const void *pack, size_t len) {
    if (!store_dir[0]) return 0;
    char path[PACK_FS_PATH];
    int r = store_path(path, name, ".c2pack");
    if (!r) r = pack ? save_file(path, pack, len) : vfs_unlink("/", path, strlen(path));
    if (r == C2O_ENOENT && !pack) r = 0;
    int r2 = save_serials();
    if (!r) r = r2;
    r2 = vfs_sync();
    return r ? r : r2;
}

/* Check and install the pack in buf (freed here). want: the name it must
 * have (a reload from the store), or 0. */
static int install_buf(void *buf, size_t len, const char *what, const char *want) {
    int r;
    struct c2pack p;
    r = c2pack_open(&p, buf, len, pack_keys, pack_nkeys);
    if (r == C2PACK_ESIG || r == C2PACK_EKEY) {
        kprintf("c2o: pack: %s: not signed by a trusted key\n", what);
        kfree(buf);
        return C2O_ESIG;
    }
    if (r || (r = c2pack_check_payload(&p))) {
        kprintf("c2o: pack: %s: refused (%d)\n", what, r);
        kfree(buf);
        return C2O_EBADPACK;
    }

    kmutex_lock(&lock);
    struct packrec *rec = find(p.name);
    if (want && strcmp(want, p.name)) r = C2O_EBADPACK;      /* a store file under another pack's name */
    else if (rec && rec->installed) r = C2O_EEXIST;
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
    kprintf("c2o: pack: %s %s %s (serial %lu, %d file%s%s)\n", want ? "reloaded" : "installed", rec->name,
            rec->version, (unsigned long)rec->serial, rec->nfiles, rec->nfiles == 1 ? "" : "s",
            mod ? ", module loaded" : "");
    if (!want && (r = persist(rec->name, buf, len)))
        kprintf("c2o: pack: %s is installed, but not kept for the next boot (%d)\n", rec->name, r);
    kmutex_unlock(&lock);
    kfree(buf);
    return 0;
}

int pack_install(const char *cwd, const char *path) {
    void *buf;
    size_t len;
    int r = vfs_read_file(cwd, path, strlen(path), kmalloc_max(), &buf, &len);
    if (r) return r == C2O_EINVAL || r == C2O_EISDIR ? C2O_EBADPACK : r;   /* a directory or device */
    /* U1: the archive is read as the caller; what is in it becomes the
     * system's, written by the kernel. */
    const struct cred *was = cred_act_as(&cred_kernel);
    r = install_buf(buf, len, path, 0);
    cred_act_as(was);
    return r;
}

/* "name serial" lines: the highest serial seen for each name. */
static void load_serials(void) {
    void *buf;
    size_t len;
    int r = vfs_read_file("/", serials_path, strlen(serials_path), 65536, &buf, &len);
    if (r) {
        if (r != C2O_ENOENT)
            kprintf("c2o: pack: %s unreadable (%d): older packs aren't refused until it is written again\n",
                    serials_path, r);
        return;
    }
    const char *t = buf, *end = t + len;
    while (t < end) {
        const char *nl = t;
        while (nl < end && *nl != '\n') nl++;
        const char *sp = t;
        while (sp < nl && *sp != ' ') sp++;
        size_t n = (size_t)(sp - t);
        uint64_t serial = 0;
        int ok = n > 0 && n < C2PACK_NAME_MAX && sp < nl && sp + 1 < nl;
        for (const char *d = sp + 1; ok && d < nl; d++) {
            if (*d < '0' || *d > '9' || serial > (~0ull - 9) / 10) ok = 0;
            else serial = serial * 10 + (uint64_t)(*d - '0');
        }
        if (ok) {
            char name[C2PACK_NAME_MAX];
            memcpy(name, t, n);
            name[n] = 0;
            struct packrec *rec = find(name);
            for (int i = 0; i < PACK_MAX && !rec; i++)
                if (!packs[i].known) {
                    rec = &packs[i];
                    memset(rec, 0, sizeof *rec);
                    memcpy(rec->name, name, n + 1);
                    rec->known = 1;
                }
            if (rec && serial > rec->serial) rec->serial = serial;
        }
        t = nl + 1;
    }
    kfree(buf);
}

void pack_detach(void) {
    kmutex_lock(&lock);
    store_dir[0] = 0;
    kmutex_unlock(&lock);
}

int pack_boot(const char *root) {
    size_t n = strlen(root);
    if (n + 10 > sizeof store_dir) return C2O_ENAMETOOLONG;
    kmutex_lock(&lock);
    memcpy(store_dir, root, n);
    memcpy(store_dir + n, "/.store", 8);
    memcpy(serials_path, root, n);
    memcpy(serials_path + n, "/.serials", 10);
    int r = vfs_mkdir("/", store_dir, strlen(store_dir));
    if (r && r != C2O_EEXIST) {
        store_dir[0] = 0;
        kmutex_unlock(&lock);
        return r;
    }
    load_serials();
    kmutex_unlock(&lock);
    /* The saved packs, by name; installed in passes until none is left
     * that can go in (a pack after the packs it needs). */
    static char names[PACK_MAX][C2PACK_NAME_MAX];
    int count = 0, done = 0;
    struct file *f;
    if (vfs_open("/", store_dir, strlen(store_dir), C2O_O_READ, &f) == 0) {
        struct c2o_dirent e;
        while (count < PACK_MAX && vfs_readdir(f, &e) == 1) {
            size_t l = strlen(e.name);
            if (l > 7 && l - 7 < C2PACK_NAME_MAX && !strcmp(e.name + l - 7, ".c2pack")) {
                memcpy(names[count], e.name, l - 7);
                names[count++][l - 7] = 0;
            }
        }
        vfs_close(f);
    }
    /* Only what a stored pack puts there may stay under root: any other
     * tree (a crash between writing files and saving the pack, a half
     * remove, files dropped on the disk) was never checked: it goes. */
    static char stray[PACK_MAX][C2PACK_NAME_MAX];
    int nstray = 0;
    if (vfs_open("/", root, n, C2O_O_READ, &f) == 0) {
        struct c2o_dirent e;
        while (nstray < PACK_MAX && vfs_readdir(f, &e) == 1) {
            if (e.name[0] == '.' || strlen(e.name) >= C2PACK_NAME_MAX) continue;
            int kept = 0;
            for (int i = 0; i < count && !kept; i++) kept = !strcmp(names[i], e.name);
            if (!kept) memcpy(stray[nstray++], e.name, strlen(e.name) + 1);
        }
        vfs_close(f);
    }
    for (int i = 0; i < nstray; i++) {
        char dir[PACK_FS_PATH];
        if (join(dir, root, stray[i]) == 0) {
            r = remove_tree(dir);
            kprintf("c2o: pack: %s/%s isn't a kept pack's: %s\n", root, stray[i], r ? "can't remove it" : "removed");
        }
    }
    int left = count, last = -1;
    while (left && left != last) {
        last = left;
        for (int i = 0; i < count; i++) {
            if (!names[i][0]) continue;
            char path[PACK_FS_PATH];
            void *buf;
            size_t len;
            r = store_path(path, names[i], ".c2pack");
            if (!r) r = vfs_read_file("/", path, strlen(path), kmalloc_max(), &buf, &len);
            if (!r) r = install_buf(buf, len, path, names[i]);
            if (r == C2O_ENOENT) continue;                  /* needs a pack not back yet: next pass */
            if (r == C2O_ESIG || r == C2O_EBADPACK || r == C2O_ESTALE) {
                /* It will never load: set aside (no longer *.c2pack), so hub
                 * isn't stuck with it and the next boot doesn't try again. */
                char bad[PACK_FS_PATH];
                int k = store_path(bad, names[i], ".refused");
                if (!k) vfs_unlink("/", bad, strlen(bad));
                if (!k) k = vfs_rename("/", path, strlen(path), bad, strlen(bad), 0);
                kprintf("c2o: pack: %s not reloaded (%d): %s\n", names[i], r,
                        k ? "left in the store" : "set aside as .refused");
            } else if (r) {
                kprintf("c2o: pack: %s not reloaded (%d)\n", names[i], r);
            } else {
                done++;
            }
            names[i][0] = 0;
            left--;
        }
    }
    for (int i = 0; i < count; i++)
        if (names[i][0]) kprintf("c2o: pack: %s not reloaded: a pack it needs isn't there\n", names[i]);
    return done;
}

static int remove_locked(const char *name);
int pack_remove(const char *name) {
    kmutex_lock(&lock);
    const struct cred *was = cred_act_as(&cred_kernel);   /* U1 */
    int r = remove_locked(name);
    cred_act_as(was);
    kmutex_unlock(&lock);
    return r;
}

static int remove_locked(const char *name) {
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
        int k = persist(name, 0, 0);
        if (k) kprintf("c2o: pack: %s may come back at the next boot (%d)\n", name, k);
    }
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
