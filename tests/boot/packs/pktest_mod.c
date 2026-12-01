/* The boot tests' kernel module (K7): registers the "pktest" personality,
 * whose gate is svc #0x7D with the native numbering (x8), by handing each
 * call to the kernel's native table. Built three ways: as is, with
 * PK_INIT_FAIL (init refuses), and with PK_NAME="other" (a descriptor
 * that doesn't match its pack). Our own code. */
#include "module.h"
#include "personality.h"

#ifndef PK_NAME
#define PK_NAME "pktest"
#endif

int kprintf(const char *fmt, ...);
void syscall_native_dispatch(struct trap_frame *f);

static int calls;

static void dispatch(struct trap_frame *f) {
    calls++;
    syscall_native_dispatch(f);
}

static const struct personality pktest = { "pktest", 0x7D, 8, dispatch, 0 };

static int pk_init(void) {
#ifdef PK_INIT_FAIL
    /* Register, then fail: the kernel must drop what it registered. */
    personality_register(&pktest);
    kprintf("c2o: pktest module: init refuses to load\n");
    return -1;
#else
    kprintf("c2o: pktest module: init, registering personality pktest (svc #0x7d)\n");
    return personality_register(&pktest);
#endif
}

static void pk_exit(void) {
    int r = personality_unregister(&pktest);
    kprintf("c2o: pktest module: exit after %d calls (unregister %d)\n", calls, r);
}

const struct c2o_module c2o_module = { MODULE_MAGIC, MODULE_API_VERSION, PK_NAME, pk_init, pk_exit };
