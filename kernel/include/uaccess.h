/* Checked access to a process's memory. A user address is good only if
 * every page it covers is mapped in that process's own tables as a user
 * page (and writable, for writes). The kernel then copies through its
 * linear map, never through the user address, so a bad pointer can't fault
 * in the kernel. */
#ifndef C2O_UACCESS_H
#define C2O_UACCESS_H
#include <stdint.h>
#include "pgtable.h"

/* K8 part b: pages that aren't there yet (demand-zero, file pages) are
 * brought in through this hook when it is set: 0 if va's page may now be
 * accessed (write: for writing). The kernel sets it to the user VM's fault
 * handler; host tests leave it 0. */
extern int (*uaccess_fault)(const struct pgtable *pt, uint64_t va, int write);
/* K9: around every check and copy: enter returns a token (1 if it took a
 * lock the matching leave gives back). The kernel takes the process's
 * address-space lock here, so another thread can't unmap a page in the
 * middle of a copy; uaccess_fault then runs with it held. Host tests
 * leave both 0. */
extern int (*uaccess_enter)(const struct pgtable *pt);
extern void (*uaccess_leave)(const struct pgtable *pt, int token);

/* 0 if [addr, addr+len) is user memory this access may touch, else -1.
 * len 0 is always fine. */
int uaccess_check(const struct pgtable *pt, uint64_t addr, uint64_t len, int write);
/* 0 or -1 (nothing copied if the range is bad). */
int copy_from_user(const struct pgtable *pt, void *dst, uint64_t src, uint64_t len);
int copy_to_user(const struct pgtable *pt, uint64_t dst, const void *src, uint64_t len);
#endif
