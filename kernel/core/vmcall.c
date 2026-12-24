/* The process's memory (K8 part b): mmap, munmap, mprotect and query on
 * the calling process's address space (uvm.h), the fault and uaccess
 * hooks that bring pages in, and files for UVM_FILE regions. Our own code.
 * Native calls 25-27 (c2o_abi.h) and the service table's vm_* entries come
 * here. K9: every thread of the process uses the space, so each of these,
 * every EL0 fault and every user copy runs under p->vm_lock. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "kernel.h"
#include "kmalloc.h"
#include "kmutex.h"
#include "process.h"
#include "shm.h"
#include "sysreg.h"
#include "trap.h"
#include "uaccess.h"
#include "uvm.h"
#include "vfs.h"

#define PAGE 0x1000ull
#define VM_ALIGN 0x10000ull      /* kernel-picked addresses: 64 KiB (Windows' allocation granularity) */
#define PROT_ALL (C2O_PROT_READ | C2O_PROT_WRITE | C2O_PROT_EXEC)
#define MAP_ALL (C2O_MAP_ANON | C2O_MAP_FIXED | C2O_MAP_NOREPLACE | C2O_MAP_RESERVE | C2O_MAP_GUARD | C2O_MAP_SHARED)

_Static_assert(C2O_PROT_READ == SEG_R && C2O_PROT_WRITE == SEG_W && C2O_PROT_EXEC == SEG_X, "prot = SEG_*");
_Static_assert(C2O_VM_ANON == UVM_ANON && C2O_VM_RESERVED == UVM_RESERVED && C2O_VM_GUARD == UVM_GUARD &&
                   C2O_VM_FILE == UVM_FILE && C2O_VM_SHM == UVM_SHM,
               "query kinds = region kinds");

/* ---- files for UVM_FILE regions: the VFS ---- */
static long file_read(void *f, uint64_t off, void *buf, uint64_t n) {
    struct iobuf io = IOBUF_KERNEL(buf);
    return vfs_pread(f, off, &io, n);
}
static void file_get(void *f) { vfs_dup(f); }
static void file_put(void *f) { vfs_close(f); }
static const struct uvm_file_ops vfs_files = { file_read, file_get, file_put };

/* K9: every check and copy on the calling process's own tables runs under
 * its vm_lock (uaccess.h), so no other thread can unmap a page in the
 * middle of it. The order is vm_lock, then vfs_lock (a file page's fault
 * reads the file); never the other way round, so taking it while holding
 * the VFS lock is a bug (user I/O goes through a kernel buffer). */
static int ua_enter(const struct pgtable *pt) {
    struct process *p = process_current();
    if (!p || pt != &p->vm.pt || kmutex_held(&p->vm_lock)) return 0;
    if (vfs_lock_held()) panic("uaccess: user memory touched under the VFS lock (pid %d)", p->pid);
    kmutex_lock(&p->vm_lock);
    return 1;
}

static void ua_leave(const struct pgtable *pt, int token) {
    (void)pt;
    if (token) kmutex_unlock(&process_current()->vm_lock);
}

/* A user pointer whose page isn't there yet: vm_lock is held (ua_enter).
 * Only the calling process's own tables are served. */
static int ua_fault(const struct pgtable *pt, uint64_t va, int write) {
    struct process *p = process_current();
    if (!p || pt != &p->vm.pt || !kmutex_held(&p->vm_lock)) return -1;
    return uvm_fault(&p->vm, va, write ? UVM_WRITE : UVM_READ);
}

/* How many bytes from buf on are writable (pages come in as needed), up
 * to len. */
static uint64_t writable_prefix(struct process *p, uint64_t buf, uint64_t len) {
    uint64_t ok = 0;
    while (ok < len) {
        uint64_t n = PAGE - ((buf + ok) & (PAGE - 1));
        if (n > len - ok) n = len - ok;
        if (uaccess_check(&p->vm.pt, buf + ok, n, 1)) break;
        ok += n;
    }
    return ok;
}

#define POSITIONED_PIECE (28u * 1024)

long vm_vfs_io(struct process *p, struct file *fl, uint64_t buf, uint64_t len, int to_user) {
    if (len > C2O_IO_MAX) len = C2O_IO_MAX;
    if (!len) {
        struct iobuf io = IOBUF_KERNEL(0);
        return to_user ? vfs_read(fl, &io, 0) : vfs_write(fl, &io, 0);
    }
    /* A read asks for no more than the writable bytes at buf hold, so
     * nothing is taken from the file (or the console, or a pipe) that
     * can't be handed over; a write needs every byte. */
    if (to_user && !(len = writable_prefix(p, buf, len))) return C2O_EFAULT;
    if (fl->v->ops->flags & VOPS_WHOLE_IO) {
        struct iobuf io = { &p->vm.pt, buf };
        return to_user ? vfs_read(fl, &io, len) : vfs_write(fl, &io, len);
    }
    /* Devices and pipes may block for as long as they like: their buffer
     * is one 4 KiB piece (a read returns at most that, a write goes out
     * piece by piece; 4 KiB keeps pipe writes of that size whole), so a
     * blocked thread pins little memory. Block devices (VOPS_POSITIONED)
     * only wait for the disk: 28 KiB pieces (whole 4 KiB blocks, and with
     * kmalloc's header still one 32 KiB block, never 128 KiB). */
    unsigned fl_flags = fl->v->ops->flags;
    uint64_t piece = !(fl_flags & VOPS_UNLOCKED_IO) ? len
                     : (fl_flags & VOPS_POSITIONED) ? POSITIONED_PIECE : C2O_PIPE_ATOMIC;
    if (to_user && len > piece) len = piece;
    void *k = kmalloc(len < piece ? len : piece);
    if (!k) return C2O_ENOMEM;
    struct iobuf io = IOBUF_KERNEL(k);
    long r;
    if (to_user) {
        r = vfs_read(fl, &io, len);
        /* Another thread unmapped the buffer meanwhile: the bytes are lost
         * (a race in the program, as on other systems). */
        if (r > 0 && copy_to_user(&p->vm.pt, buf, k, (uint64_t)r)) r = C2O_EFAULT;
    } else {
        uint64_t done = 0;
        r = 0;
        while (done < len) {
            uint64_t n = len - done < piece ? len - done : piece;
            if (copy_from_user(&p->vm.pt, k, buf + done, n)) {
                r = C2O_EFAULT;
                break;
            }
            r = vfs_write(fl, &io, n);
            if (r <= 0) break;
            done += (uint64_t)r;
            if ((uint64_t)r < n) break;
        }
        if (done) r = (long)done;
    }
    kfree(k);
    return r;
}

void vm_calls_init(void) {
    shm_calls_init();
    uvm_set_file_ops(&vfs_files);
    uaccess_fault = ua_fault;
    uaccess_enter = ua_enter;
    uaccess_leave = ua_leave;
}

/* A translation or permission fault from EL0 (f's ESR) that the address
 * space can serve: 1 if served (return to EL0 and retry), else 0. Runs with
 * interrupts on (a file page may be read). */
int vm_user_fault(struct process *p, struct trap_frame *f, int *guard) {
    uint32_t ec = (uint32_t)(f->esr >> 26), fsc = (uint32_t)(f->esr & 0x3f);
    if (ec != EC_DABT_LOWER && ec != EC_IABT_LOWER) return 0;
    if (ec == EC_DABT_LOWER && (f->esr >> 10 & 1)) return 0;   /* FnV: no fault address */
    int translation = fsc >= 0x04 && fsc <= 0x07, permission = fsc >= 0x0c && fsc <= 0x0f;
    if (!translation && !permission) return 0;
    unsigned access = ec == EC_IABT_LOWER ? UVM_EXEC : (f->esr >> 6 & 1) ? UVM_WRITE : UVM_READ;
    irq_enable_local();
    kmutex_lock(&p->vm_lock);
    uint64_t hits = p->vm.guard_hits;
    int r = uvm_fault(&p->vm, f->far, access);
    if (!r && p->vm.guard_hits != hits) {
        /* A guard page was used up; did a new one appear right under it? */
        uint64_t below = (f->far & ~(PAGE - 1)) - PAGE;
        const struct uvm_region *g = f->far >= PAGE ? uvm_find(&p->vm, below) : 0;
        *guard = g && (g->flags & UVM_F_GUARDPG) ? 2 : 1;
    }
    kmutex_unlock(&p->vm_lock);
    irq_disable_local();
    return r == 0;
}

static uint64_t round_len(uint64_t len) { return len > USER_TOP ? 0 : (len + PAGE - 1) & ~(PAGE - 1); }

struct shm_map {                 /* K11a: what a shared mapping shows */
    struct shm *o;
    unsigned maxprot;
};
static long map_locked(struct process *p, uint64_t addr, uint64_t size, unsigned prot, unsigned flags,
                       struct file *file, uint64_t off, uint64_t fsize, const struct shm_map *sm);
static long map_in(struct process *p, uint64_t addr, uint64_t size, unsigned prot, unsigned flags,
                   struct file *file, uint64_t off, uint64_t fsize, const struct shm_map *sm);

/* K11a: a shared mapping of the object behind fd. The object stays
 * referenced by the file we hold until uvm_map_shm takes its own. */
static long mmap_shared(struct process *p, uint64_t addr, uint64_t size, unsigned prot, unsigned flags, long fd,
                        uint64_t off) {
    if ((flags & (C2O_MAP_ANON | C2O_MAP_RESERVE | C2O_MAP_GUARD)) || (prot & C2O_PROT_EXEC)) return C2O_EINVAL;
    if (off % PAGE) return C2O_EINVAL;
    struct file *file = fd_get(&p->fds, fd);
    if (!file) return C2O_EBADF;
    struct shm_map sm = { shm_of_file(file), SEG_R | SEG_W };
    long r = 0;
    if (!sm.o) r = C2O_EINVAL;                                     /* only shared-memory objects map shared */
    else if (!(file->flags & C2O_O_WRITE)) sm.maxprot = SEG_R;     /* a read-only handle: never writable */
    if (!r && (prot & ~sm.maxprot)) r = C2O_EBADF;                 /* not open for writing */
    uint64_t bytes = sm.o ? shm_pages(sm.o) * PAGE : 0;
    if (!r && (off > bytes || size > bytes - off)) r = C2O_EINVAL; /* past the object's end */
    if (!r) r = map_locked(p, addr, size, prot, flags, 0, off, 0, &sm);
    vfs_close(file);
    return r;
}

long vm_mmap(struct process *p, uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off) {
    if ((flags & ~(unsigned)MAP_ALL) || (prot & ~(unsigned)PROT_ALL)) return C2O_EINVAL;
    if ((prot & C2O_PROT_WRITE) && (prot & C2O_PROT_EXEC)) return C2O_EINVAL;   /* never W+X */
    if ((flags & C2O_MAP_FIXED) && (flags & C2O_MAP_NOREPLACE)) return C2O_EINVAL;
    if ((flags & C2O_MAP_RESERVE) && (flags & C2O_MAP_GUARD)) return C2O_EINVAL;
    uint64_t size = round_len(len);
    if (!size) return C2O_EINVAL;
    if (flags & C2O_MAP_SHARED) return mmap_shared(p, addr, size, prot, flags, fd, off);
    struct file *file = 0;
    uint64_t fsize = 0;
    if (!(flags & (C2O_MAP_ANON | C2O_MAP_RESERVE))) {
        if (off % PAGE) return C2O_EINVAL;
        if (!(file = fd_get(&p->fds, fd))) return C2O_EBADF;
        struct c2o_stat st;
        vfs_fstat(file, &st);
        int bad = !(file->flags & C2O_O_READ) ? C2O_EBADF : st.type != C2O_T_FILE ? C2O_EINVAL : 0;
        if (bad) {
            vfs_close(file);
            return bad;
        }
        fsize = st.size > off ? st.size - off : 0;
    }
    long r = map_locked(p, addr, size, prot, flags, file, off, fsize, 0);
    if (file) vfs_close(file);
    return r;
}

/* vm_mmap with the file (if any) checked and referenced. */
static long map_locked(struct process *p, uint64_t addr, uint64_t size, unsigned prot, unsigned flags,
                       struct file *file, uint64_t off, uint64_t fsize, const struct shm_map *sm) {
    kmutex_lock(&p->vm_lock);
    long res = map_in(p, addr, size, prot, flags, file, off, fsize, sm);
    kmutex_unlock(&p->vm_lock);
    return res;
}

static long map_in(struct process *p, uint64_t addr, uint64_t size, unsigned prot, unsigned flags,
                   struct file *file, uint64_t off, uint64_t fsize, const struct shm_map *sm) {
    uint64_t at = addr;
    if (flags & (C2O_MAP_FIXED | C2O_MAP_NOREPLACE)) {
        if (at % PAGE || at < USER_MIN || at > USER_TOP - size) return C2O_EINVAL;
        if (!uvm_is_free(&p->vm, at, at + size, USER_MIN, USER_TOP)) {
            if (flags & C2O_MAP_NOREPLACE) return C2O_EEXIST;
            if (uvm_unmap(&p->vm, at, size)) return C2O_EINVAL;   /* a guard range: never */
        }
    } else if (!at || at % PAGE || !uvm_is_free(&p->vm, at, at + size, USER_MIN, USER_IMAGE_TOP)) {
        /* K10: below the space's random top first, then anywhere */
        if (uvm_find_free(&p->vm, size, VM_ALIGN, USER_MIN, uvm_top(&p->vm), &at) &&
            uvm_find_free(&p->vm, size, VM_ALIGN, USER_MIN, USER_IMAGE_TOP, &at))
            return C2O_ENOMEM;
    }
    int r;
    if (flags & C2O_MAP_RESERVE) r = uvm_reserve(&p->vm, at, size, UVM_RESERVED);
    else if (sm) r = uvm_map_shm(&p->vm, at, size, prot, sm->maxprot, sm->o, off);
    else if (file) r = uvm_map_file(&p->vm, at, size, prot, 0, file, off, fsize);
    else r = uvm_map_anon(&p->vm, at, size, prot, 0);
    if (!r && (flags & C2O_MAP_GUARD) && uvm_guard(&p->vm, at, size)) {
        uvm_unmap(&p->vm, at, size);
        r = -1;
    }
    return r ? C2O_ENOMEM : (long)at;
}

int vm_munmap(struct process *p, uint64_t addr, uint64_t len) {
    uint64_t size = round_len(len);
    if (!size || addr % PAGE) return C2O_EINVAL;
    kmutex_lock(&p->vm_lock);
    int r = uvm_unmap(&p->vm, addr, size) ? C2O_EINVAL : 0;
    kmutex_unlock(&p->vm_lock);
    return r;
}

int vm_mprotect(struct process *p, uint64_t addr, uint64_t len, unsigned prot) {
    uint64_t size = round_len(len);
    if (!size || addr % PAGE || (prot & ~(unsigned)PROT_ALL)) return C2O_EINVAL;
    kmutex_lock(&p->vm_lock);
    int r = uvm_protect(&p->vm, addr, size, prot) ? C2O_EINVAL : 0;
    kmutex_unlock(&p->vm_lock);
    return r;
}

static int query_in(struct process *p, uint64_t va, struct c2o_vminfo *out);

int vm_query(struct process *p, uint64_t va, struct c2o_vminfo *out) {
    memset(out, 0, sizeof *out);
    if (va >= USER_TOP) return C2O_EINVAL;
    kmutex_lock(&p->vm_lock);
    int r = query_in(p, va, out);
    kmutex_unlock(&p->vm_lock);
    return r;
}

static int query_in(struct process *p, uint64_t va, struct c2o_vminfo *out) {
    const struct uvm_region *r = uvm_find(&p->vm, va);
    if (r) {
        out->start = r->start;
        out->end = r->end;
        out->kind = r->kind;
        out->prot = r->prot;
        out->maxprot = r->maxprot;
        out->guard = (r->flags & UVM_F_GUARDPG) != 0;
        return 0;
    }
    /* A gap: from the end of the region before it to the start of the next. */
    uint64_t lo = 0, hi = USER_TOP;
    for (int i = 0; i < p->vm.n; i++) {
        if (p->vm.r[i].end <= va && p->vm.r[i].end > lo) lo = p->vm.r[i].end;
        if (p->vm.r[i].start > va && p->vm.r[i].start < hi) hi = p->vm.r[i].start;
    }
    out->start = lo & ~(PAGE - 1);
    out->end = hi;
    out->kind = C2O_VM_FREE;
    return 0;
}
