/* Loaded kernel modules (kmodule.h). Our own code. One module loads or
 * unloads at a time (a sleeping lock: init and exit may take time). The
 * object is linked straight into its window pages, mapped read-write;
 * the code is cleaned to the point of unification and every I-cache
 * invalidated (the MacxOS HVF lesson); then text becomes R-X and rodata R
 * (W^X), and only then does init run. The pages also have a read-write
 * alias in the linear map (as user pages do): W^X holds per address, not
 * per physical page. */
#include "c2o_abi.h"
#include "kernel.h"
#include "kmodule.h"
#include "kmutex.h"
#include "pgtable.h"
#include "pmm.h"
#include "registry.h"
#include "vfs.h"
#include "sysreg.h"
#include "vm.h"

static struct kmutex lock = KMUTEX_INIT("modules");
static struct kmodule mods[KMODULE_MAX];

static uint64_t page_up(uint64_t a) { return (a + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1); }

static void sync_code(uint64_t va, uint64_t size) {
    uint64_t ctr = read_sysreg(ctr_el0);
    uint64_t line = 4ull << ((ctr >> 16) & 0xf);   /* DminLine, in words */
    for (uint64_t a = va & ~(line - 1); a < va + size; a += line)
        __asm__ volatile("dc cvau, %0" : : "r"(a) : "memory");
    __asm__ volatile("dsb ish\n ic ialluis\n dsb ish\n isb" : : : "memory");
}

static int same(const char *a, const char *b) { return strcmp(a, b) == 0; }

struct kmodule *kmodule_find(const char *name) {
    for (int i = 0; i < KMODULE_MAX; i++)
        if (mods[i].used && same(mods[i].name, name)) return &mods[i];
    return 0;
}

int kmodule_count(void) {
    int n = 0;
    for (int i = 0; i < KMODULE_MAX; i++) n += mods[i].used;
    return n;
}

int kmodule_load(const void *obj, size_t len, const char *want_name, uint32_t want_api, struct kmodule **out) {
    struct mod_layout lay;
    int e = mod_layout(obj, len, &lay);
    if (e) {
        kprintf("c2o: module: refused by the loader (%d)\n", e);
        return C2O_ENOEXEC;
    }
    /* Each region on its own pages, so each can get its own permissions. */
    uint64_t off[MOD_NREGIONS], size = 0;
    for (int r = 0; r < MOD_NREGIONS; r++) {
        if (lay.align[r] > PAGE_SIZE) return C2O_ENOEXEC;
        off[r] = size;
        size += page_up(lay.size[r]);
    }
    if (!size) return C2O_ENOEXEC;

    kmutex_lock(&lock);
    struct kmodule *m = 0;
    for (int i = 0; i < KMODULE_MAX && !m; i++)
        if (!mods[i].used) m = &mods[i];
    uint64_t base = m ? vm_module_alloc(size) : 0;
    if (!base) {
        kmutex_unlock(&lock);
        return C2O_ENOMEM;
    }
    struct mod_mem mem;
    for (int r = 0; r < MOD_NREGIONS; r++) {
        mem.run[r] = base + off[r];
        mem.write[r] = (uint8_t *)(uintptr_t)(base + off[r]);   /* mapped read-write for now */
    }
    struct mod_linked lk;
    e = mod_link(obj, len, &lay, &mem, kernel_exports, kernel_nexports, &lk);
    int r = 0;
    if (e) {
        kprintf("c2o: module: link failed (%d)\n", e);
        r = C2O_ENOEXEC;
    } else if ((want_name && !same(lk.name, want_name)) || (want_api && want_api != MODULE_API_VERSION)) {
        kprintf("c2o: module: '%s' isn't the module its pack names\n", lk.name);
        r = C2O_ENOEXEC;
    } else if (kmodule_find(lk.name)) {
        kprintf("c2o: module: '%s' is already loaded\n", lk.name);
        r = C2O_EBUSY;
    }
    if (!r) {
        /* The code reaches instruction fetch before it becomes executable:
         * cleaned to the PoU through the RW mapping, every I-cache
         * invalidated; then the remaps (each ends with dsb; isb). */
        sync_code(mem.run[MOD_TEXT], lay.size[MOD_TEXT]);
        if ((lay.size[MOD_TEXT] && vm_module_protect(mem.run[MOD_TEXT], page_up(lay.size[MOD_TEXT]), PT_R | PT_X)) ||
            (lay.size[MOD_RODATA] && vm_module_protect(mem.run[MOD_RODATA], page_up(lay.size[MOD_RODATA]), PT_R)))
            r = C2O_ENOMEM;
    }
    if (r) {
        vm_module_free(base, size);
        kmutex_unlock(&lock);
        return r;
    }

    memset(m, 0, sizeof *m);
    memcpy(m->name, lk.name, sizeof m->name);
    m->base = base;
    m->size = size;
    for (int k = 0; k < MOD_NREGIONS; k++) m->run[k] = mem.run[k];
    m->text_size = lay.size[MOD_TEXT];
    m->init = (int (*)(void))(uintptr_t)lk.init;
    m->exit = (void (*)(void))(uintptr_t)lk.exit;
    m->used = 1;

    /* What init registers belongs to this module, and stays hidden from
     * every lookup until init has succeeded: nothing may start using a
     * module that can still fail and be freed. */
    registry_set_owner(m);
    registry_hide(m);
    int ir = m->init();
    registry_set_owner(0);
    if (ir) {
        kprintf("c2o: module: %s: init failed (%d)\n", m->name, ir);
        registry_drop(m);               /* hidden all along: nothing uses them */
        registry_reopen();
        vfs_overlay_drop_owner(m);      /* K10: its path overlays too */
        m->used = 0;
        vm_module_free(base, size);
        kmutex_unlock(&lock);
        return C2O_EINVAL;
    }
    registry_reopen();
    kprintf("c2o: module: %s loaded at 0x%lx (%lu KiB, %d formats/personalities)\n", m->name,
            (unsigned long)base, (unsigned long)(size / 1024), registry_count(m));
    kmutex_unlock(&lock);
    if (out) *out = m;
    return 0;
}

int kmodule_unload(struct kmodule *m) {
    kmutex_lock(&lock);
    if (!m || !m->used) {
        kmutex_unlock(&lock);
        return C2O_EINVAL;
    }
    /* In one step under the registry lock: refuse if anything uses its
     * entries, else hide them from new lookups, so nothing can start
     * using them while exit runs. */
    if (registry_close(m)) {
        kmutex_unlock(&lock);
        return C2O_EBUSY;
    }
    registry_set_owner(m);
    m->exit();
    registry_set_owner(0);
    if (registry_count(m)) {
        kprintf("c2o: module: %s: exit left %d registrations; dropped\n", m->name, registry_count(m));
        registry_drop(m);
    }
    registry_reopen();
    vfs_overlay_drop_owner(m);          /* K10: its path overlays go with it */
    kprintf("c2o: module: %s unloaded\n", m->name);
    vm_module_free(m->base, m->size);
    m->used = 0;
    kmutex_unlock(&lock);
    return 0;
}
