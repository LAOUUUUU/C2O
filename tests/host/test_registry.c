/* Host tests for the registries' K7 additions (kernel/core/registry.c,
 * binfmt.c, personality.c): owners recorded while a module's init runs,
 * use counts from personality_get/_put and binfmt_get/_put, unregister
 * refused while in use, a module's leftovers dropped, registration order
 * kept across removals, and the built-in entries never touched by a
 * module's clean-up. Our own code. */
#include "check.h"
#include <stdint.h>
#include "binfmt.h"
#include "personality.h"
#include "registry.h"

static void d(struct trap_frame *f) { (void)f; }
static int probe_a(const void *h, size_t n) { return n >= 1 && ((const char *)h)[0] == 'A'; }
static int probe_any(const void *h, size_t n) { (void)h; return n > 0; }
static int load_x(const void *f, size_t n, struct exec_image *img) { (void)f; (void)n; (void)img; return 0; }

static const struct personality builtin = { "c2o", 0xC2, 8, d, 0 };
static const struct personality p1 = { "pk1", 0x7D, 8, d, 0 };
static const struct personality p2 = { "pk2", 0x7C, 16, d, 0 };
static const struct binfmt fa = { "fa", probe_a, load_x, 0 };
static const struct binfmt fany = { "fany", probe_any, load_x, 0 };
static const struct binfmt fbuiltin = { "elf", probe_a, load_x, 0 };

/* Two pretend modules (the registry only compares the pointers). */
static struct kmodule *M1 = (struct kmodule *)0x1000, *M2 = (struct kmodule *)0x2000;

int main(void) {
    personality_reset();
    binfmt_reset();

    /* Built-ins belong to the kernel (owner 0). */
    registry_set_owner(0);
    CHECK(personality_register(&builtin) == 0);
    CHECK(binfmt_register(&fbuiltin) == 0);

    /* Module 1 registers a personality and a format while its init runs. */
    registry_set_owner(M1);
    CHECK(personality_register(&p1) == 0);
    CHECK(binfmt_register(&fany) == 0);
    registry_set_owner(M2);
    CHECK(personality_register(&p2) == 0);
    registry_set_owner(0);
    CHECK(registry_count(M1) == 2 && registry_count(M2) == 1 && registry_count(0) == 2);
    CHECK(registry_in_use(M1) == 0);

    /* A process using p1 holds a use: module 1 is busy. */
    CHECK(personality_get("pk1") == &p1);
    CHECK(personality_get("nope") == 0);
    CHECK(registry_in_use(M1) == 1 && registry_in_use(M2) == 0);
    CHECK(personality_unregister(&p1) == REG_EBUSY);
    CHECK(personality_get("pk1") == &p1);   /* a second process */
    CHECK(registry_in_use(M1) == 2);
    personality_put(&p1);
    personality_put(&p1);
    CHECK(registry_in_use(M1) == 0);
    CHECK(personality_unregister(&p1) == 0);
    CHECK(personality_find("pk1") == 0 && personality_get("pk1") == 0);
    CHECK(personality_unregister(&p1) == REG_ENOENT);
    CHECK(personality_unregister(0) == REG_ENOENT);
    /* Its gate and name are free again. */
    registry_set_owner(M1);
    CHECK(personality_register(&p1) == 0);
    registry_set_owner(0);
    CHECK(personality_find("pk1") == &p1);

    /* Formats: a use from binfmt_get until binfmt_put. First registered
     * wins, and order is kept after a removal. */
    const struct binfmt *f = binfmt_get("A...", 4);
    CHECK(f == &fbuiltin);                  /* registered first */
    binfmt_put(f);
    f = binfmt_get("Z", 1);
    CHECK(f == &fany);
    CHECK(registry_in_use(M1) == 1);
    CHECK(binfmt_unregister(&fany) == REG_EBUSY);
    binfmt_put(f);
    CHECK(registry_in_use(M1) == 0);
    CHECK(binfmt_get("Z", 1) == &fany);     /* a use again, given back */
    binfmt_put(&fany);
    registry_set_owner(M2);
    CHECK(binfmt_register(&fa) == 0);       /* after fany */
    registry_set_owner(0);
    CHECK(binfmt_unregister(&fany) == 0);
    CHECK(binfmt_find("A", 1) == &fbuiltin && binfmt_find("Z", 1) == 0);
    CHECK(binfmt_unregister(&fbuiltin) == 0);
    CHECK(binfmt_find("A", 1) == &fa);      /* the one behind moved up */
    CHECK(binfmt_unregister(&fany) == REG_ENOENT);
    registry_set_owner(0);
    CHECK(binfmt_register(&fbuiltin) == 0);

    /* Dropping a module removes everything it owns, and only that. */
    CHECK(registry_count(M2) == 2);
    registry_drop(M2);
    CHECK(registry_count(M2) == 0 && personality_find("pk2") == 0 && binfmt_find("A", 1) == &fbuiltin);
    CHECK(personality_find("pk1") == &p1 && personality_find("c2o") == &builtin);
    registry_drop(0);                       /* never drops the kernel's own */
    CHECK(personality_find("c2o") == &builtin && registry_count(0) == 2);

    /* A put without a get, or of something not registered, is ignored
     * (the kernel build reports it). */
    personality_put(&p2);
    binfmt_put(&fa);
    CHECK(registry_in_use(M1) == 0);

    /* Closing a module for unload: refused while used; once closed its
     * entries can't be found or taken, others still can, and it can still
     * unregister them (its exit runs while closed). */
    CHECK(personality_get("pk1") == &p1);
    CHECK(registry_close(M1) == 1);
    CHECK(personality_find("pk1") == &p1);   /* not closed: still there */
    personality_put(&p1);
    CHECK(registry_close(M1) == 0);
    CHECK(personality_find("pk1") == 0 && personality_get("pk1") == 0);
    CHECK(personality_find("c2o") == &builtin);
    CHECK(registry_in_use(M1) == 0 && registry_count(M1) == 1);
    CHECK(personality_unregister(&p1) == 0);
    registry_reopen();
    CHECK(registry_count(M1) == 0);
    registry_set_owner(M1);
    CHECK(personality_register(&p1) == 0);
    registry_set_owner(0);
    CHECK(registry_close(0) == 0 && personality_find("c2o") == &builtin);   /* the kernel never closes */
    registry_reopen();

    /* Use counts survive many processes. */
    for (int i = 0; i < 1000; i++) CHECK(personality_get("pk1") == &p1);
    CHECK(registry_in_use(M1) == 1000);
    for (int i = 0; i < 1000; i++) personality_put(&p1);
    CHECK(registry_in_use(M1) == 0);
    CHECK_DONE("test_registry");
}
