// Driver registry. Our own code.
#include "driver.h"
#include "kernel.h"

static Driver *drivers;

Driver::Driver(const char *n, const char *c, int o) : name(n), compatible(c), order(o), next(drivers) {
    drivers = this;
}

extern "C" int driver_count(void) {
    int n = 0;
    for (Driver *d = drivers; d; d = d->next) n++;
    return n;
}

// Start drivers in order (lowest first), each on every matching DTB node.
extern "C" int drivers_probe(const struct fdt *f) {
    int started = 0, last = -1;
    for (;;) {
        Driver *next = nullptr;
        for (Driver *d = drivers; d; d = d->next)
            if (d->order > last && (!next || d->order < next->order)) next = d;
        if (!next) return started;
        for (Driver *d = drivers; d; d = d->next) {
            if (d->order != next->order) continue;
            for (int node = fdt_find_compatible(f, d->compatible, -1); node >= 0;
                 node = fdt_find_compatible(f, d->compatible, node))
                if (d->start(f, node) == 0) started++;
        }
        last = next->order;
    }
}

// The little C++ runtime support the kernel needs.
extern "C" void __cxa_pure_virtual(void) { panic("pure virtual function called"); }
extern "C" int atexit(void (*)(void)) { return 0; }   // kernel objects never die
