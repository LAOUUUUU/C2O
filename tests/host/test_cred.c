/* Host tests for the permission rules (kernel/core/cred.c, U1): each rule
 * by hand, then 2,000,000 random questions against a model that decides
 * them another way (a table of who falls in which class). */
#include "check.h"
#include <stdlib.h>
#include "cred.h"

void *kmalloc(size_t n) { return calloc(1, n); }
static int frees;
void kfree(void *p) { frees++; free(p); }

static struct cred who(uint32_t uid, uint32_t gid, uint64_t privs) {
    struct cred c = { .refs = 1, .uid = uid, .gid = gid, .privs = privs };
    return c;
}
static struct cred_file file(uint32_t uid, uint32_t gid, uint32_t mode) { return (struct cred_file){ uid, gid, mode, 0, 0 }; }
static struct cred_file dir(uint32_t uid, uint32_t gid, uint32_t mode) { return (struct cred_file){ uid, gid, mode, 0, 1 }; }

static void test_access(void) {
    struct cred ann = who(1000, 100, 0), bob = who(1001, 100, 0), eve = who(1002, 102, 0), root = who(0, 0, 0);
    struct cred any = who(5, 5, C2O_PRIV_FILES_ANY);
    struct cred_file f = file(1000, 100, 0640);
    CHECK(!cred_access(&ann, &f, CRED_R | CRED_W) && cred_access(&ann, &f, CRED_X) == C2O_EACCES);
    CHECK(!cred_access(&bob, &f, CRED_R) && cred_access(&bob, &f, CRED_W) == C2O_EACCES);
    CHECK(cred_access(&eve, &f, CRED_R) == C2O_EACCES);
    CHECK(cred_access(&root, &f, CRED_R) == C2O_EACCES);          /* user 0 alone is nobody special */
    CHECK(!cred_access(0, &f, CRED_R | CRED_W | CRED_X));         /* the kernel */
    CHECK(!cred_access(&eve, &f, 0));
    /* the first class that fits decides, also when it says no */
    f = file(1000, 100, 0047);
    CHECK(cred_access(&ann, &f, CRED_R) == C2O_EACCES && !cred_access(&bob, &f, CRED_R));
    CHECK(cred_access(&bob, &f, CRED_X) == C2O_EACCES && !cred_access(&eve, &f, CRED_X));
    /* more groups */
    eve.ngroups = 2; eve.groups[0] = 7; eve.groups[1] = 100;
    f = file(1000, 100, 0060);
    CHECK(!cred_access(&eve, &f, CRED_R | CRED_W) && cred_in_group(&eve, 7) && !cred_in_group(&eve, 8));
    eve.ngroups = 1;
    CHECK(cred_access(&eve, &f, CRED_R) == C2O_EACCES);           /* past ngroups doesn't count */
    /* FILES_ANY: reads and writes all; runs only what someone may; searches all */
    f = file(1000, 100, 0);
    CHECK(!cred_access(&any, &f, CRED_R | CRED_W) && cred_access(&any, &f, CRED_X) == C2O_EACCES);
    for (uint32_t x = 0100; x; x >>= 3) {
        f = file(1000, 100, x);
        CHECK(!cred_access(&any, &f, CRED_X | CRED_R));
    }
    f = dir(1000, 100, 0);
    CHECK(!cred_access(&any, &f, CRED_R | CRED_W | CRED_X));
}

static void test_append(void) {
    struct cred ann = who(1000, 100, C2O_PRIV_ALL & ~C2O_PRIV_AUDIT), audit = who(3, 3, C2O_PRIV_AUDIT);
    struct cred_file f = file(1000, 100, 0644);
    CHECK(!cred_write_open(&ann, &f, C2O_O_WRITE | C2O_O_TRUNC));
    f.flags = C2O_ATTR_APPEND;
    CHECK(cred_write_open(&ann, &f, C2O_O_WRITE) == C2O_EPRIV);
    CHECK(cred_write_open(&ann, &f, C2O_O_WRITE | C2O_O_APPEND | C2O_O_TRUNC) == C2O_EPRIV);
    CHECK(!cred_write_open(&ann, &f, C2O_O_WRITE | C2O_O_APPEND) && !cred_write_open(&ann, &f, C2O_O_READ));
    CHECK(!cred_write_open(&audit, &f, C2O_O_WRITE | C2O_O_TRUNC) && !cred_write_open(0, &f, C2O_O_WRITE));
    struct cred_file d = dir(1000, 100, 0777);
    CHECK(cred_remove(&ann, &d, &f) == C2O_EPRIV && !cred_remove(&audit, &d, &f));
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 0600 };
    CHECK(cred_setattr(&ann, &f, &a) == C2O_EPRIV);
    a = (struct c2o_setattr){ .mask = C2O_SET_FLAGS, .flags = 0 };
    CHECK(cred_setattr(&ann, &f, &a) == C2O_EPRIV);
    audit.privs |= C2O_PRIV_FILES_ANY;
    CHECK(!cred_setattr(&audit, &f, &a));
    f.flags = 0;
    a.flags = C2O_ATTR_APPEND;
    /* turning it on is a one-way door: AUDIT's too, or a file in /tmp could never be cleared away */
    CHECK(cred_setattr(&ann, &f, &a) == C2O_EPRIV && !cred_setattr(&audit, &f, &a));
    a.flags = C2O_ATTR_HIDDEN;
    CHECK(!cred_setattr(&ann, &f, &a));
    a = (struct c2o_setattr){ .mask = C2O_SET_MODE, .mode = 0600, .flags = C2O_ATTR_APPEND };
    CHECK(!cred_setattr(&ann, &f, &a));                           /* flags not in the mask aren't asked for */
}

static void test_remove(void) {
    struct cred ann = who(1000, 100, 0), bob = who(1001, 100, 0), any = who(9, 9, C2O_PRIV_FILES_ANY);
    struct cred_file d = dir(0, 0, 0777), f = file(1000, 100, 0);
    CHECK(!cred_remove(&bob, &d, &f));                            /* the directory decides, not the file */
    d.mode = 01777;
    CHECK(!cred_remove(&ann, &d, &f) && cred_remove(&bob, &d, &f) == C2O_EPRIV && !cred_remove(&any, &d, &f));
    d.uid = 1001;
    CHECK(!cred_remove(&bob, &d, &f));                            /* the directory's owner */
    d = dir(0, 0, 0755);
    CHECK(cred_remove(&ann, &d, &f) == C2O_EACCES);
    d.mode = 0772;                                                /* write without search */
    CHECK(cred_remove(&ann, &d, &f) == C2O_EACCES);
}

static void test_setattr(void) {
    struct cred ann = who(1000, 100, 0), bob = who(1001, 100, 0), any = who(9, 9, C2O_PRIV_FILES_ANY);
    ann.ngroups = 1; ann.groups[0] = 200;
    struct cred_file f = file(1000, 100, 0664);
    struct c2o_setattr a = { .mask = C2O_SET_MODE, .mode = 01755 };
    CHECK(!cred_setattr(&ann, &f, &a) && cred_setattr(&bob, &f, &a) == C2O_EPRIV && !cred_setattr(&any, &f, &a));
    for (int i = 0; i < 2; i++) {                                 /* never set-user-id or set-group-id */
        a.mode = i ? 04755 : 02755;
        CHECK(cred_setattr(&ann, &f, &a) == C2O_EINVAL && cred_setattr(&any, &f, &a) == C2O_EINVAL);
        CHECK(!cred_setattr(0, &f, &a));
    }
    a = (struct c2o_setattr){ .mask = C2O_SET_UID, .uid = 1001 };
    CHECK(cred_setattr(&ann, &f, &a) == C2O_EPRIV && !cred_setattr(&any, &f, &a));
    a.uid = 1000;
    CHECK(!cred_setattr(&ann, &f, &a) && cred_setattr(&bob, &f, &a) == C2O_EPRIV);
    a = (struct c2o_setattr){ .mask = C2O_SET_GID, .gid = 200 };
    CHECK(!cred_setattr(&ann, &f, &a));
    a.gid = 201;
    CHECK(cred_setattr(&ann, &f, &a) == C2O_EPRIV && !cred_setattr(&any, &f, &a));
    a.gid = 100;
    CHECK(cred_setattr(&bob, &f, &a) == C2O_EPRIV);
    a = (struct c2o_setattr){ .mask = C2O_SET_ATIME_NOW | C2O_SET_MTIME_NOW };
    CHECK(!cred_setattr(&bob, &f, &a));                           /* a writer may touch it */
    f.mode = 0644;
    CHECK(cred_setattr(&bob, &f, &a) == C2O_EACCES && !cred_setattr(&ann, &f, &a));
    f.mode = 0664;
    static const uint32_t owner_only[] = { C2O_SET_ATIME, C2O_SET_MTIME, C2O_SET_BTIME, C2O_SET_FLAGS,
                                           C2O_SET_MTIME_NOW | C2O_SET_ATIME };
    for (unsigned i = 0; i < sizeof owner_only / sizeof owner_only[0]; i++) {
        a = (struct c2o_setattr){ .mask = owner_only[i] };
        CHECK(cred_setattr(&bob, &f, &a) == C2O_EPRIV && !cred_setattr(&ann, &f, &a) && !cred_setattr(&any, &f, &a));
    }
    a = (struct c2o_setattr){ .mask = 0 };
    f.mode = 0600;
    CHECK(!cred_setattr(&bob, &f, &a));                           /* asking for nothing */
    f.gid = 300;                                                  /* a group its owner isn't in: keeping it is no change */
    a = (struct c2o_setattr){ .mask = C2O_SET_GID, .gid = 300 };
    CHECK(!cred_setattr(&ann, &f, &a));
}

static void test_processes(void) {
    struct cred ann = who(1000, 100, 0), ann2 = who(1000, 7, 0), bob = who(1001, 100, 0);
    struct cred up = who(1000, 100, C2O_PRIV_PACKS), any = who(9, 9, C2O_PRIV_PROC_ANY), root = who(0, 0, C2O_PRIV_ALL);
    CHECK(!cred_control(&ann, &ann2) && cred_control(&bob, &ann) == C2O_EPRIV);
    CHECK(cred_control(&ann, &up) == C2O_EPRIV && !cred_control(&up, &ann));   /* not a more privileged one */
    CHECK(!cred_control(&any, &root) && !cred_control(0, &root) && cred_control(&ann, 0) == C2O_EPRIV);
    struct c2o_cred w = { .uid = 1000, .gid = 100 };
    CHECK(cred_grant(&ann, &w) == C2O_EPRIV && !cred_grant(&root, &w) && !cred_grant(0, &w));
    struct cred authd = who(0, 0, C2O_PRIV_SETCRED | C2O_PRIV_USERS);
    w.privs = C2O_PRIV_USERS;
    CHECK(!cred_grant(&authd, &w));
    w.privs = C2O_PRIV_USERS | C2O_PRIV_PACKS;
    CHECK(cred_grant(&authd, &w) == C2O_EPRIV);                   /* can't give what it lacks */
    /* user 0 owns the system's files: only for who may write them anyway */
    w = (struct c2o_cred){ .uid = 0, .gid = 100 };
    CHECK(cred_grant(&authd, &w) == C2O_EPRIV);
    authd.privs |= C2O_PRIV_FILES_ANY;
    CHECK(!cred_grant(&authd, &w));
    w.uid = 1000;
    w.privs = 1ull << 40;
    CHECK(cred_grant(&root, &w) == C2O_EINVAL && cred_grant(0, &w) == C2O_EINVAL);
    w.privs = 0;
    w.ngroups = C2O_GROUPS_MAX;
    CHECK(!cred_grant(&root, &w));
    w.ngroups++;
    CHECK(cred_grant(&root, &w) == C2O_EINVAL);
    w.ngroups = 0;
    w.pad = 1;
    CHECK(cred_grant(&root, &w) == C2O_EINVAL);
    /* the object */
    struct c2o_cred in = { 5, 6, C2O_PRIV_LOG, 77, 2, 0, { 8, 9, 10 } }, out;
    struct cred *c = cred_make(&in);
    CHECK(c && c->refs == 1 && cred_get(c) == c && c->refs == 2 && !cred_get(0));
    cred_describe(c, &out);
    CHECK(out.uid == 5 && out.gid == 6 && out.privs == C2O_PRIV_LOG && out.session == 77 && out.ngroups == 2 &&
          out.groups[1] == 9 && out.groups[2] == 0 && out.pad == 0);
    cred_put(c);
    CHECK(c->refs == 1 && !frees);
    cred_put(c);
    CHECK(frees == 1);
    cred_put(0);
    cred_describe(0, &out);
    CHECK(out.uid == 0 && out.privs == C2O_PRIV_ALL);
}

static uint32_t rnd(void) {
    static uint64_t s = 88172645463325252ull;
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return (uint32_t)(s >> 16);
}

/* Another way to the same answers: spell out the nine bits, strike the
 * classes that don't apply, and see what is left. */
static int model(const struct cred *c, const struct cred_file *f, unsigned want) {
    int grid[3][3], cls = 2;
    for (int k = 0; k < 3; k++)
        for (int b = 0; b < 3; b++) grid[k][b] = f->mode >> (8 - 3 * k - b) & 1;
    for (uint32_t i = 0; i < c->ngroups; i++) if (c->groups[i] == f->gid) cls = 1;
    if (c->gid == f->gid) cls = 1;
    if (c->uid == f->uid) cls = 0;
    int all = c->privs & 1;
    for (int b = 0; b < 3; b++) {
        if (!(want & (4u >> b))) continue;
        int ok = grid[cls][b];
        if (all) ok = b < 2 || f->dir || grid[0][2] || grid[1][2] || grid[2][2];
        if (!ok) return C2O_EACCES;
    }
    return 0;
}

static void test_model(void) {
    int yes = 0;
    for (int n = 0; n < 2000000; n++) {
        struct cred c = who(rnd() % 4, rnd() % 4, rnd() % 5 ? 0 : C2O_PRIV_FILES_ANY);
        c.ngroups = rnd() % 4;
        for (uint32_t i = 0; i < c.ngroups; i++) c.groups[i] = rnd() % 6;
        struct cred_file f = { rnd() % 4, rnd() % 6, rnd() & 07777, 0, (int)(rnd() & 1) };
        unsigned want = rnd() & 7;
        int m = model(&c, &f, want);
        yes += !m;
        if (cred_access(&c, &f, want) != m) { CHECK(!"the model disagrees"); return; }
    }
    CHECK(yes > 200000 && yes < 1800000);
}

int main(void) {
    test_access();
    test_append();
    test_remove();
    test_setattr();
    test_processes();
    test_model();
    CHECK_DONE("test_cred");
}
