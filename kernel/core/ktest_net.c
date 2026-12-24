/* Boot-time test for the network (N1, decision 034): c2o.test=net with
 * c2o.nettest=WORD,WORD... runs /bin/nettest with those arguments, twice
 * (the first run fills the caches, the ARP table's entries included), and
 * wants every buffer, socket and page back after the second. c2o.test=net-once:
 * one run (its other end is there only once).
 * c2o.nettest=dead does it with the device dying in the middle. Our own
 * code. */
#include "c2o_abi.h"
#include "kernel.h"
#include "ktest.h"
#include "netk.h"
#include "pmm.h"
#include "process.h"
#include "thread.h"

static char args[128] = "nettest";

/* args: "nettest\0WORD\0WORD\0"; its length. */
static size_t arguments(const struct fdt *f) {
    static const char key[] = "c2o.nettest=";
    size_t n = 8, k = sizeof key - 1;
    int chosen = fdt_find_path(f, "/chosen");
    uint32_t len = 0;
    const char *a = chosen >= 0 ? fdt_prop(f, chosen, "bootargs", &len) : 0;
    for (uint32_t i = 0; a && i + k < len; i++) {
        if (memcmp(a + i, key, k)) continue;
        for (i += (uint32_t)k; i < len && a[i] && a[i] != ' ' && n + 1 < sizeof args;
            i++) args[n++] = a[i] == ',' ? 0 : a[i];
        args[n++] = 0;
        break;
    }
    return n;
}

static void settled(struct net_usage *u) {
    /* What waits for an address or for its fragments goes by itself, and the
     * device gives back what it sent. */
    for (int i = 0; i < 400; i++) {
        net_usage_get(netk_stack(), u);
        if (!u->pool_used && !u->socks) return;
        thread_sleep_ms(100);
    }
}

void ktest_net(const struct fdt *f, int once) {
    size_t n = arguments(f);
    int dead = n > 8 && !strcmp(args + 8, "dead");
    uint64_t free0 = 0;
    struct net_usage u;
    for (int i = once; i < 2; i++) {
        /* Another machine may be talking to this one already (net-two). */
        settled(&u);
        free0 = pmm_free_pages();
        int st = 999, pid = process_spawn("/bin/nettest", args, n, 0);
        if (pid <= 0) panic("net test: can't start nettest (%d)", pid);
        if (dead && !i) {
            thread_sleep_ms(1500);
            if (virtio_net_test_kill(0)) panic("net test: no device to kill");
        }
        if (process_wait(pid, &st, 0) != pid || st) panic("net test: nettest ended with %d", st);
        process_reap_kernel_children();
        if (process_count()) panic("net test: %d processes left", process_count());
        settled(&u);
        if (u.pool_used || u.socks || sock_count())
            panic("net test: %lu bytes of buffers, %u sockets, %u descriptors left", (unsigned long)u.pool_used,
                u.socks,
                  sock_count());
        if (dead && !i) {
            /* The device's memory came back: 128 slots of 2 KiB and two rings
             * (the first run's caches cost a few pages). */
            long got = (long)(pmm_free_pages() - free0);
            kprintf("c2o: test: net: the dead device gave back %ld pages\n", got);
            if (got < 60) panic("net test: the dead device kept its memory");
        }
    }
    if (pmm_free_pages() != free0) panic("net test: %ld pages lost", (long)(free0 - pmm_free_pages()));
    kprintf("c2o: test: net: all pages back\n");
}
