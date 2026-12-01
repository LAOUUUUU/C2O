/* Host tests for user pointer checks and copies (kernel/mm/uaccess.c).
 * Page "physical" addresses are real pointers (va_offset 0). */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "pgtable.h"
#include "pmm.h"
#include "uaccess.h"

#define MiB (1024ull * 1024)
static uint64_t alloc_table(void) { return pmm_alloc(0); }

static uint64_t map_page(struct pgtable *pt, uint64_t va, unsigned flags) {
    uint64_t pa = pmm_alloc(0);
    CHECK(pa && pt_map(pt, va, pa, 0x1000, flags) == 0);
    memset((void *)(uintptr_t)pa, 0, 0x1000);
    return pa;
}

/* K8 part b: a hook that brings pages in on demand (the kernel's is the
 * user VM's fault handler). */
static struct pgtable *hook_pt;
static int hook_calls, hook_refuse;
static int hook(const struct pgtable *pt, uint64_t va, int write) {
    hook_calls++;
    if (va == 0x608000) return 0;   /* says yes, maps nothing: the check must look again */
    if (pt != hook_pt || hook_refuse || va < 0x600000 || va >= 0x604000) return -1;
    map_page(hook_pt, va, PT_R | PT_U | (write ? PT_W : 0));
    return 0;
}

int main(void) {
    uint8_t *arena = aligned_alloc(4 * MiB, 8 * MiB);
    struct mem_range ram[] = { { (uint64_t)(uintptr_t)arena, 8 * MiB } };
    CHECK(pmm_init(ram, 1, NULL, 0, 0, ~0ull) == 0);
    struct pgtable pt;
    CHECK(pt_init(&pt, alloc_table, 0) == 0);

    /* 0x400000 RX, 0x401000 R, 0x402000-0x403fff RW, hole at 0x404000,
     * RW at 0x405000; a kernel-only page at 0x500000. */
    uint64_t text = map_page(&pt, 0x400000, PT_R | PT_X | PT_U);
    map_page(&pt, 0x401000, PT_R | PT_U);
    uint64_t d0 = map_page(&pt, 0x402000, PT_R | PT_W | PT_U);
    uint64_t d1 = map_page(&pt, 0x403000, PT_R | PT_W | PT_U);
    map_page(&pt, 0x405000, PT_R | PT_W | PT_U);
    map_page(&pt, 0x500000, PT_R | PT_W);

    CHECK(uaccess_check(&pt, 0x400000, 0x2000, 0) == 0);        /* text + rodata readable */
    CHECK(uaccess_check(&pt, 0x400000, 1, 1) == -1);            /* text not writable */
    CHECK(uaccess_check(&pt, 0x401fff, 1, 1) == -1);            /* rodata not writable */
    CHECK(uaccess_check(&pt, 0x402000, 0x2000, 1) == 0);
    CHECK(uaccess_check(&pt, 0x403ff0, 0x10, 1) == 0);          /* ends at the hole */
    CHECK(uaccess_check(&pt, 0x403ff0, 0x11, 0) == -1);         /* one byte into it */
    CHECK(uaccess_check(&pt, 0x402000, 0x4000, 0) == -1);       /* spans the hole */
    CHECK(uaccess_check(&pt, 0x500000, 8, 0) == -1);            /* kernel-only page */
    CHECK(uaccess_check(&pt, 0, 1, 0) == -1);                   /* null */
    CHECK(uaccess_check(&pt, 0, 0, 0) == 0);                    /* empty is fine */
    CHECK(uaccess_check(&pt, 0xffff000040200000ull, 8, 0) == -1);   /* kernel half */
    CHECK(uaccess_check(&pt, 0x402000, ~0ull, 0) == -1);        /* wraps */
    CHECK(uaccess_check(&pt, ~0ull - 4, 8, 0) == -1);
    CHECK(uaccess_check(&pt, 0x0000fffffffff000ull, 0x2000, 0) == -1);   /* past USER_TOP */

    /* Copies cross page boundaries through the physical pages. */
    char msg[] = "across two pages";
    CHECK(copy_to_user(&pt, 0x402ff8, msg, sizeof msg) == 0);
    CHECK(memcmp((char *)(uintptr_t)d0 + 0xff8, msg, 8) == 0);
    CHECK(memcmp((char *)(uintptr_t)d1, msg + 8, sizeof msg - 8) == 0);
    char back[sizeof msg] = { 0 };
    CHECK(copy_from_user(&pt, back, 0x402ff8, sizeof msg) == 0);
    CHECK(memcmp(back, msg, sizeof msg) == 0);

    /* A bad range copies nothing at all. */
    memset((char *)(uintptr_t)d1 + 0xff0, 'a', 16);
    CHECK(copy_to_user(&pt, 0x403ff0, "BBBBBBBBBBBBBBBBBBBB", 20) == -1);
    CHECK(((char *)(uintptr_t)d1)[0xff0] == 'a');
    CHECK(copy_to_user(&pt, 0x400000, "x", 1) == -1);
    CHECK(((char *)(uintptr_t)text)[0] == 0);
    memset(back, 'z', sizeof back);
    CHECK(copy_from_user(&pt, back, 0x403ff8, 16) == -1);
    CHECK(back[0] == 'z');
    CHECK(copy_from_user(&pt, back, 0x400000, 4) == 0);          /* reading text is fine */

    /* Pages that aren't there yet: brought in by the hook, page by page. */
    hook_pt = &pt;
    uaccess_fault = hook;
    CHECK(uaccess_check(&pt, 0x600ff0, 0x20, 1) == 0 && hook_calls == 2);
    CHECK(uaccess_check(&pt, 0x600ff0, 0x20, 1) == 0 && hook_calls == 2);   /* there now */
    CHECK(copy_to_user(&pt, 0x602000, "hi", 3) == 0 && hook_calls == 3);
    CHECK(uaccess_check(&pt, 0x603ff8, 0x10, 0) == -1);                     /* the hook refuses 0x604000 */
    CHECK(uaccess_check(&pt, 0x401000, 1, 1) == -1);                        /* read-only stays read-only */
    CHECK(uaccess_check(&pt, 0x608000, 1, 0) == -1);                        /* a hook's word isn't enough */
    hook_refuse = 1;
    CHECK(uaccess_check(&pt, 0x700000, 1, 0) == -1);
    uaccess_fault = 0;
    CHECK(uaccess_check(&pt, 0x700000, 1, 0) == -1 && uaccess_check(&pt, 0x603000, 1, 0) == 0);   /* no hook: only what is there */
    free(arena);
    CHECK_DONE("uaccess");
}
