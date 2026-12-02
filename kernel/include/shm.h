/* Shared-memory objects (K11a, decision 023). An object is a fixed number
 * of pages, all allocated and zeroed when it is made; processes map them
 * shared (UVM_SHM regions, uvm.h) through file descriptors (shmcall.c).
 *
 * References: every handle (a shm vnode), every region piece mapping the
 * object and every kernel holder owns one. The last shm_put takes the
 * object out of the table and frees its pages (or, for a driver's pages,
 * calls the driver's release). Region pieces hold references, and every
 * live page-table entry is invalidated on all CPUs before its piece's
 * reference goes, so no CPU can reach a page once it is freed.
 *
 * The page array never changes after create, so readers (faults) need no
 * lock: only the object's reference keeps it alive.
 *
 * Locking: one spinlock (LOCK_RANK_SHM) over the table and the per-owner
 * limits; it nests nothing (pages are allocated and freed outside it).
 * Kernel code touches object pages only through the linear map
 * (phys_to_virt), never through a user address. */
#ifndef C2O_SHM_H
#define C2O_SHM_H
#include <stdint.h>

#define SHM_MAX_OBJECTS 1024      /* live objects in the machine */
#define SHM_KERNEL_SLOTS 64       /* of them, kept for the kernel's own (owner 0: drivers) */

struct shm;

/* A new object of size bytes (rounded up to pages, 1..C2O_SHM_SIZE_MAX),
 * zeroed, charged to owner (a pid; 0 = the kernel, no per-owner limit),
 * with one reference for the caller. 0, C2O_EINVAL (size), C2O_EAGAIN
 * (a limit: the owner's, half the RAM for all process-owned objects, the
 * table less SHM_KERNEL_SLOTS for process-owned ones, the table) or
 * C2O_ENOMEM; nothing is left behind on an error. */
int shm_create(uint64_t size, int owner, struct shm **out);
/* An object over npages physically contiguous pages from pa that a driver
 * owns (Normal memory): never freed here; release(arg) runs once when the
 * last reference goes, in whatever thread put it last (the shm-free thread
 * for a closed file, a process's munmap or exit for a mapping: never under
 * the VFS lock, but maybe under that process's vm_lock), so it must not
 * sleep on user memory or the address space. Charged to the kernel. 0,
 * C2O_EINVAL, C2O_EAGAIN. */
int shm_create_phys(uint64_t pa, uint64_t npages, void (*release)(void *arg), void *arg, struct shm **out);

void shm_get(struct shm *o);
void shm_put(struct shm *o);

uint64_t shm_pages(const struct shm *o);           /* its size in pages */
uint64_t shm_id(const struct shm *o);              /* unique, never reused */
int shm_owner(const struct shm *o);
/* The physical address of page index (< shm_pages), or 0. */
uint64_t shm_page(const struct shm *o, uint64_t index);

/* What owner has live (objects and bytes charged to it). Both count an
 * object from the moment its create took the slot, so a create in progress
 * shows up while its pages are still being allocated. */
void shm_usage(int owner, uint64_t *objects, uint64_t *bytes);
/* The machine: live objects and the pages they hold (driver pages too). */
void shm_totals(uint64_t *objects, uint64_t *pages);

#ifdef C2O_KERNEL
/* shmcall.c: objects as files. */
struct file;
struct process;
struct c2o_vmstats;
/* A new open file on o (flags C2O_O_READ, optionally C2O_O_WRITE: writable
 * mappings need it), holding its own reference: 0 or C2O_E*. A driver's
 * devctl hands an object to a process with this and fd_install (G5). */
int shm_file(struct shm *o, unsigned flags, struct file **out);
/* The object behind f, or 0 if f isn't a shared-memory file. Valid while
 * the caller holds f. */
struct shm *shm_of_file(const struct file *f);
/* Objects whose last file closed are put by the shm-free thread (a vnode's
 * release runs under the VFS lock); shm_flush does every queued put now and
 * returns when they are done. Never call it holding the VFS lock or a
 * process's vm_lock. shm_calls_init starts the thread (boot). */
void shm_flush(void);
void shm_calls_init(void);
/* The native calls (c2o_abi.h): an fd, or a negative C2O_E* error. */
long shm_call_create(struct process *p, uint64_t size, uint64_t flags);
long shm_call_restrict(struct process *p, long fd);
long vm_stats_call(struct process *p, long pid, uint64_t user_out);
/* vm_stats into kernel memory (pid 0: self): 0 or C2O_ESRCH. */
int vm_stats_get(struct process *self, long pid, struct c2o_vmstats *out);
#else
/* Host tests: set the per-owner byte limit (0: leave it); the old one. */
uint64_t shm_test_limit_bytes(uint64_t bytes);
#endif
#endif
