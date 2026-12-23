/* Credentials and the permission rules (cred.h). Pure except for the
 * object's memory. Our own code. */
#include "cred.h"
#include <stddef.h>
void *kmalloc(size_t n);   /* zeroed */
void kfree(void *p);

int cred_in_group(const struct cred *c, uint32_t gid) {
    if (c->gid == gid) return 1;
    for (uint32_t i = 0; i < c->ngroups; i++)
        if (c->groups[i] == gid) return 1;
    return 0;
}

/* The file's owner in the eyes of the rules. */
static int owns(const struct cred *c, uint32_t uid) { return c->uid == uid || cred_has(c, C2O_PRIV_FILES_ANY); }

int cred_access(const struct cred *c, const struct cred_file *f, unsigned want) {
    if (!c) return 0;
    unsigned may = c->uid == f->uid ? f->mode >> 6 : cred_in_group(c, f->gid) ? f->mode >> 3 : f->mode;
    if (cred_has(c, C2O_PRIV_FILES_ANY)) {
        may = CRED_R | CRED_W;
        if (f->dir || (f->mode & 0111)) may |= CRED_X;
    }
    return (want & 7 & ~may) ? C2O_EACCES : 0;
}

/* An append-only file c can't change otherwise. */
static int fixed(const struct cred *c, const struct cred_file *f) {
    return (f->flags & C2O_ATTR_APPEND) && !cred_has(c, C2O_PRIV_AUDIT);
}

int cred_write_open(const struct cred *c, const struct cred_file *f, unsigned oflags) {
    if (!fixed(c, f) || !(oflags & C2O_O_WRITE)) return 0;
    return (oflags & C2O_O_APPEND) && !(oflags & C2O_O_TRUNC) ? 0 : C2O_EPRIV;
}

int cred_remove(const struct cred *c, const struct cred_file *dir, const struct cred_file *victim) {
    if (!c) return 0;
    int e = cred_access(c, dir, CRED_W | CRED_X);
    if (e) return e;
    if (fixed(c, victim)) return C2O_EPRIV;
    return (dir->mode & 01000) && !owns(c, victim->uid) && !owns(c, dir->uid) ? C2O_EPRIV : 0;
}

int cred_setattr(const struct cred *c, const struct cred_file *f, const struct c2o_setattr *a) {
    if (!c || !a->mask) return 0;
    if ((a->mask & C2O_SET_MODE) && (a->mode & 06000)) return C2O_EINVAL;
    if (fixed(c, f)) return C2O_EPRIV;
    if (!owns(c, f->uid))
        return a->mask & ~(uint32_t)(C2O_SET_ATIME_NOW | C2O_SET_MTIME_NOW) ? C2O_EPRIV : cred_access(c, f, CRED_W);
    if ((a->mask & C2O_SET_FLAGS) && (a->flags & C2O_ATTR_APPEND) && !cred_has(c, C2O_PRIV_AUDIT)) return C2O_EPRIV;
    if (cred_has(c, C2O_PRIV_FILES_ANY)) return 0;
    if ((a->mask & C2O_SET_UID) && a->uid != f->uid) return C2O_EPRIV;
    if ((a->mask & C2O_SET_GID) && a->gid != f->gid && !cred_in_group(c, a->gid)) return C2O_EPRIV;
    return 0;
}

int cred_control(const struct cred *c, const struct cred *target) {
    if (cred_has(c, C2O_PRIV_PROC_ANY)) return 0;
    return target && c->uid == target->uid && !(target->privs & ~c->privs) ? 0 : C2O_EPRIV;
}

int cred_grant(const struct cred *c, const struct c2o_cred *want) {
    if (want->ngroups > C2O_GROUPS_MAX || want->pad || (want->privs & ~C2O_PRIV_ALL)) return C2O_EINVAL;
    /* User 0 owns the system's files, so it can change them without any
     * privilege: only someone who could anyway may start a program as it. */
    uint64_t need = C2O_PRIV_SETCRED | want->privs | (want->uid ? 0 : C2O_PRIV_FILES_ANY);
    return cred_has(c, need) ? 0 : C2O_EPRIV;
}

/* ---- the object ---- */

struct cred *cred_make(const struct c2o_cred *from) {
    struct cred *c = kmalloc(sizeof *c);
    if (!c) return 0;
    c->refs = 1;
    c->uid = from->uid;
    c->gid = from->gid;
    c->privs = from->privs;
    c->session = from->session;
    c->ngroups = from->ngroups;
    for (uint32_t i = 0; i < from->ngroups; i++) c->groups[i] = from->groups[i];
    return c;
}

struct cred *cred_get(struct cred *c) {
    if (c) __atomic_fetch_add(&c->refs, 1, __ATOMIC_RELAXED);
    return c;
}

void cred_put(struct cred *c) {
    if (c && __atomic_fetch_sub(&c->refs, 1, __ATOMIC_ACQ_REL) == 1) kfree(c);
}

void cred_describe(const struct cred *c, struct c2o_cred *out) {
    __builtin_memset(out, 0, sizeof *out);
    if (!c) {                      /* the kernel */
        out->privs = C2O_PRIV_ALL;
        return;
    }
    out->uid = c->uid;
    out->gid = c->gid;
    out->privs = c->privs;
    out->session = c->session;
    out->ngroups = c->ngroups;
    for (uint32_t i = 0; i < c->ngroups; i++) out->groups[i] = c->groups[i];
}
