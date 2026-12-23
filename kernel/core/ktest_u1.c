/* Boot-time test for permissions (U1, decision 033): c2o.test=permissions.
 * Runs /bin/permtest as the system user, which starts itself as two people
 * who try to get at each other's things and the system's; then every page
 * must be back (credentials too). Our own code. */
#include "c2o_abi.h"
#include "cred.h"
#include "kernel.h"
#include "ktest.h"
#include "pmm.h"
#include "process.h"
#include "services.h"

/* The services support packs call ask the same rules (no pack uses these
 * four from a program yet): asked here as a person without privileges. */
static void services(void) {
    static const struct c2o_cred nobody = { .uid = 1001, .gid = 100 };
    const struct c2o_services *s = c2o_services(C2O_SERVICES_VERSION);
    static const char args[] = "permtest\0wait";
    int st, pid = process_spawn("/bin/permtest", args, sizeof args, 0);
    struct cred *c = cred_make(&nobody);
    if (pid <= 0 || !c) panic("permissions test: can't start (%d)", pid);
    const struct cred *was = cred_act_as(c);
    int a = s->proc_terminate(pid, 1), b = s->vfs_mount_ram("/tmp", 0), d = s->thread_set_class(C2O_CLASS_URGENT), e = -1;
    for (int tid = 1; tid < 100000 && (e = s->thread_terminate(tid, 1)) == C2O_ESRCH; tid++) {}
    cred_act_as(was);
    if (a != C2O_EPRIV || b != C2O_EPRIV || d != C2O_EPRIV || e != C2O_EPRIV)
        panic("permissions test: a service said %d %d %d %d", a, b, d, e);
    if (s->proc_terminate(pid, 1) || process_wait(pid, &st, 0) != pid) panic("permissions test: the kernel can't end it");
    cred_put(c);
    kprintf("c2o: test: permissions: services refuse a person without privileges\n");
}

void ktest_u1(void) {
    static const char args[] = "permtest";
    /* The first run lets caches fill; the second must give all back. */
    uint64_t free0 = 0;
    for (int i = 0; i < 2; i++) {
        free0 = pmm_free_pages();
        int st = 999, pid = process_spawn("/bin/permtest", args, sizeof args, 0);
        if (pid <= 0) panic("permissions test: can't start permtest (%d)", pid);
        if (process_wait(pid, &st, 0) != pid || st) panic("permissions test: permtest ended with %d", st);
        services();
        process_reap_kernel_children();
        if (process_count()) panic("permissions test: %d processes left", process_count());
    }
    if (pmm_free_pages() != free0) panic("permissions test: %ld pages lost", (long)(free0 - pmm_free_pages()));
    kprintf("c2o: test: permissions: all pages back\n");
}
