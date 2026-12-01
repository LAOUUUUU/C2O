/* The process's memory (K8 part b): mmap, munmap, mprotect and query on
 * the calling process's address space (uvm.h), the fault and uaccess
 * hooks that bring pages in, and files for UVM_FILE regions. Our own code.
 * Native calls 25-27 (c2o_abi.h) and the service table's vm_* entries come
 * here. Only the process's own thread touches its space. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "kernel.h"
#include "process.h"
#include "sysreg.h"
#include "trap.h"
#include "uaccess.h"
#include "uvm.h"
#include "vfs.h"

#define PAGE 0x1000ull
#define VM_ALIGN 0x10000ull      /* kernel-picked addresses: 64 KiB (Windows' allocation granularity) */
#define PROT_ALL (C2O_PROT_READ | C2O_PROT_WRITE | C2O_PROT_EXEC)
#define MAP_ALL (C2O_MAP_ANON | C2O_MAP_FIXED | C2O_MAP_NOREPLACE | C2O_MAP_RESERVE | C2O_MAP_GUARD)

_Static_assert(C2O_PROT_READ == SEG_R && C2O_PROT_WRITE == SEG_W && C2O_PROT_EXEC == SEG_X, "prot = SEG_*");

/* ---- files for UVM_FILE regions: the VFS ---- */
static long file_read(void *f, uint64_t off, void *buf, uint64_t n) {
    struct iobuf io = IOBUF_KERNEL(buf);
    return vfs_pread(f, off, &io, n);
}
static void file_get(void *f) { vfs_dup(f); }
static void file_put(void *f) { vfs_close(f); }
static const struct uvm_file_ops vfs_files = { file_read, file_get, file_put };

/* A user pointer whose page isn't there yet. Only the calling process's
 * own tables (the first member of its struct uvm) are served. Inside VFS
 * I/O a file page can't be read (vfs_lock is held): vm_vfs_io brought
 * them in before, so one still missing is a fault. */
static int ua_fault(const struct pgtable *pt, uint64_t va, int write) {
    struct process *p = process_current();
    if (!p || pt != &p->vm.pt) return -1;
    if (p->in_vfs_io) {
        const struct uvm_region *r = uvm_find(&p->vm, va);
        if (r && r->kind == UVM_FILE) return -1;
    }
    return uvm_fault(&p->vm, va, write ? UVM_WRITE : UVM_READ);
}

long vm_vfs_io(struct process *p, struct file *fl, uint64_t buf, uint64_t len, int to_user) {
    if (len > C2O_IO_MAX) len = C2O_IO_MAX;
    if (len && buf < USER_TOP && len <= USER_TOP - buf)
        for (uint64_t a = buf & ~(PAGE - 1); a < buf + len; a += PAGE)
            if (uvm_fault(&p->vm, a, to_user ? UVM_WRITE : UVM_READ)) break;   /* the copy stops there too */
    struct iobuf io = { &p->vm.pt, buf };
    p->in_vfs_io = 1;
    long r = to_user ? vfs_read(fl, &io, len) : vfs_write(fl, &io, len);
    p->in_vfs_io = 0;
    return r;
}

void vm_calls_init(void) {
    uvm_set_file_ops(&vfs_files);
    uaccess_fault = ua_fault;
}

/* A translation or permission fault from EL0 (f's ESR) that the address
 * space can serve: 1 if served (return to EL0 and retry), else 0. Runs with
 * interrupts on (a file page may be read). */
int vm_user_fault(struct process *p, struct trap_frame *f) {
    uint32_t ec = (uint32_t)(f->esr >> 26), fsc = (uint32_t)(f->esr & 0x3f);
    if (ec != EC_DABT_LOWER && ec != EC_IABT_LOWER) return 0;
    if (ec == EC_DABT_LOWER && (f->esr >> 10 & 1)) return 0;   /* FnV: no fault address */
    int translation = fsc >= 0x04 && fsc <= 0x07, permission = fsc >= 0x0c && fsc <= 0x0f;
    if (!translation && !permission) return 0;
    unsigned access = ec == EC_IABT_LOWER ? UVM_EXEC : (f->esr >> 6 & 1) ? UVM_WRITE : UVM_READ;
    irq_enable_local();
    int r = uvm_fault(&p->vm, f->far, access);
    irq_disable_local();
    return r == 0;
}

static uint64_t round_len(uint64_t len) { return len > USER_TOP ? 0 : (len + PAGE - 1) & ~(PAGE - 1); }

long vm_mmap(struct process *p, uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off) {
    if ((flags & ~(unsigned)MAP_ALL) || (prot & ~(unsigned)PROT_ALL)) return C2O_EINVAL;
    if ((prot & C2O_PROT_WRITE) && (prot & C2O_PROT_EXEC)) return C2O_EINVAL;   /* never W+X */
    if ((flags & C2O_MAP_FIXED) && (flags & C2O_MAP_NOREPLACE)) return C2O_EINVAL;
    if ((flags & C2O_MAP_RESERVE) && (flags & C2O_MAP_GUARD)) return C2O_EINVAL;
    uint64_t size = round_len(len);
    if (!size) return C2O_EINVAL;
    struct file *file = 0;
    uint64_t fsize = 0;
    if (!(flags & (C2O_MAP_ANON | C2O_MAP_RESERVE))) {
        if (off % PAGE) return C2O_EINVAL;
        if (!(file = fd_get(&p->fds, fd))) return C2O_EBADF;
        if (!(file->flags & C2O_O_READ)) return C2O_EBADF;
        struct c2o_stat st;
        vfs_fstat(file, &st);
        if (st.type != C2O_T_FILE) return C2O_EINVAL;
        fsize = st.size > off ? st.size - off : 0;
    }
    uint64_t at = addr;
    if (flags & (C2O_MAP_FIXED | C2O_MAP_NOREPLACE)) {
        if (at % PAGE || at < USER_MIN || at > USER_TOP - size) return C2O_EINVAL;
        if (!uvm_is_free(&p->vm, at, at + size, USER_MIN, USER_TOP)) {
            if (flags & C2O_MAP_NOREPLACE) return C2O_EEXIST;
            if (uvm_unmap(&p->vm, at, size)) return C2O_EINVAL;   /* a guard range: never */
        }
    } else if (!at || at % PAGE || !uvm_is_free(&p->vm, at, at + size, USER_MIN, USER_IMAGE_TOP)) {
        if (uvm_find_free(&p->vm, size, VM_ALIGN, USER_MIN, USER_IMAGE_TOP, &at)) return C2O_ENOMEM;
    }
    int r;
    if (flags & C2O_MAP_RESERVE) r = uvm_reserve(&p->vm, at, size, UVM_RESERVED);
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
    return uvm_unmap(&p->vm, addr, size) ? C2O_EINVAL : 0;
}

int vm_mprotect(struct process *p, uint64_t addr, uint64_t len, unsigned prot) {
    uint64_t size = round_len(len);
    if (!size || addr % PAGE || (prot & ~(unsigned)PROT_ALL)) return C2O_EINVAL;
    return uvm_protect(&p->vm, addr, size, prot) ? C2O_EINVAL : 0;
}

int vm_query(struct process *p, uint64_t va, struct c2o_vminfo *out) {
    memset(out, 0, sizeof *out);
    if (va >= USER_TOP) return C2O_EINVAL;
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
