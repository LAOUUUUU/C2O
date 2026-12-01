/* C2O kernel entry from start.S. */
#include "driver.h"
#include "fdt.h"
#include "kernel.h"
#include "psci.h"

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

static struct fdt boot_fdt;

void kmain(void *dtb, uint64_t entry_el) {
    /* C++ global constructors: drivers register themselves here. */
    for (void (**ctor)(void) = __init_array_start; ctor < __init_array_end; ctor++)
        (*ctor)();

    uint32_t total = fdt_total_size(dtb);
    if (!total || fdt_open(&boot_fdt, dtb, total) != 0)
        early_panic("no usable device tree in x0");

    drivers_probe(&boot_fdt);
    if (!console_ready()) early_panic("no console found in the device tree");

    kprintf("Hello from C2O\n");
    kprintf("c2o: entered at EL%lu, running at EL%lu\n", (unsigned long)entry_el,
            (unsigned long)current_el());
    if (current_el() != 1) panic("kernel must run at EL1");
    kprintf("c2o: device tree at %p, %u bytes\n", dtb, total);

    int mem = fdt_find_path(&boot_fdt, "/memory");
    uint64_t base, size;
    if (mem < 0 || fdt_reg(&boot_fdt, mem, 0, &base, &size) != 0)
        panic("no /memory node in the device tree");
    kprintf("c2o: memory %p + %lu MiB\n", (void *)base, (unsigned long)(size >> 20));
    kprintf("c2o: c++ constructors ran, %d driver%s registered\n", driver_count(),
            driver_count() == 1 ? "" : "s");

    if (psci_init(&boot_fdt) != 0) panic("no PSCI in the device tree");
    kprintf("c2o: powering off (psci %s)\n", psci_method());
    psci_system_off();
}
