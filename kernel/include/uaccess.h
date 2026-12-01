/* Checked access to a process's memory. A user address is good only if
 * every page it covers is mapped in that process's own tables as a user
 * page (and writable, for writes). The kernel then copies through its
 * linear map, never through the user address, so a bad pointer can't fault
 * in the kernel. */
#ifndef C2O_UACCESS_H
#define C2O_UACCESS_H
#include <stdint.h>
#include "pgtable.h"

/* 0 if [addr, addr+len) is user memory this access may touch, else -1.
 * len 0 is always fine. */
int uaccess_check(const struct pgtable *pt, uint64_t addr, uint64_t len, int write);
/* 0 or -1 (nothing copied if the range is bad). */
int copy_from_user(const struct pgtable *pt, void *dst, uint64_t src, uint64_t len);
int copy_to_user(const struct pgtable *pt, uint64_t dst, const void *src, uint64_t len);
#endif
