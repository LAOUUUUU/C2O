/* Checked access to user memory (uaccess.h). Our own code. */
#include "c2o_abi.h"
#include "uaccess.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

#define PAGE 0x1000ull

int (*uaccess_fault)(const struct pgtable *pt, uint64_t va, int write);
int (*uaccess_enter)(const struct pgtable *pt);
void (*uaccess_leave)(const struct pgtable *pt, int token);

static int enter(const struct pgtable *pt) { return uaccess_enter ? uaccess_enter(pt) : 0; }
static void leave(const struct pgtable *pt, int token) {
    if (uaccess_leave) uaccess_leave(pt, token);
}

static int usable(const struct pgtable *pt, uint64_t page, int write) {
    uint64_t pa, fl;
    return !pt_translate(pt, page, &pa, &fl) && (fl & PT_U) && (!write || (fl & PT_W));
}

static int check(const struct pgtable *pt, uint64_t addr, uint64_t len, int write) {
    if (!len) return 0;
    if (addr >= USER_TOP || len > USER_TOP - addr) return -1;   /* low half only, no wrap */
    for (uint64_t page = addr & ~(PAGE - 1); page < addr + len; page += PAGE)
        if (!usable(pt, page, write) &&
            (!uaccess_fault || uaccess_fault(pt, page, write) || !usable(pt, page, write)))
            return -1;
    return 0;
}

int uaccess_check(const struct pgtable *pt, uint64_t addr, uint64_t len, int write) {
    int token = enter(pt);
    int r = check(pt, addr, len, write);
    leave(pt, token);
    return r;
}

/* Copy len bytes between kernel memory and user memory at uaddr, a page at
 * a time through the kernel's view of each physical page. */
static int copy_locked(const struct pgtable *pt, uint64_t uaddr, void *kbuf, uint64_t len, int to_user) {
    if (check(pt, uaddr, len, to_user)) return -1;
    uint8_t *k = kbuf;
    while (len) {
        uint64_t pa, fl, n = PAGE - (uaddr & (PAGE - 1));
        if (n > len) n = len;
        if (pt_translate(pt, uaddr, &pa, &fl)) return -1;
        uint8_t *u = (uint8_t *)(uintptr_t)(pa + pt->va_offset);
        if (to_user) memcpy(u, k, n);
        else memcpy(k, u, n);
        uaddr += n;
        k += n;
        len -= n;
    }
    return 0;
}

static int copy(const struct pgtable *pt, uint64_t uaddr, void *kbuf, uint64_t len, int to_user) {
    int token = enter(pt);
    int r = copy_locked(pt, uaddr, kbuf, len, to_user);
    leave(pt, token);
    return r;
}

int copy_from_user(const struct pgtable *pt, void *dst, uint64_t src, uint64_t len) {
    return copy(pt, src, dst, len, 0);
}

int copy_to_user(const struct pgtable *pt, uint64_t dst, const void *src, uint64_t len) {
    return copy(pt, dst, (void *)(uintptr_t)src, len, 1);
}
