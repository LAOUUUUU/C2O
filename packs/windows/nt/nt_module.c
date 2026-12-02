/* The Windows Support pack's kernel module (W1, W2): the PE binary format
 * and the NT personality (gate svc #0x4E, call number in x8). It stays
 * small: the parsing is pe.c, the image preparation nt_image.c, the memory
 * calls and DLL mapping nt_vm.c, and linking (imports, DllMain, TLS)
 * happens in our ntdll in user space. Kernel services come through the K8
 * service table (services.h). Our own code; see docs/modules/nt.md,
 * docs/decisions/014-nt-personality-w1.md and
 * docs/decisions/020-dlls-and-the-ntdll-loader.md. */
#include "binfmt.h"
#include "c2o_abi.h"
#include "exec.h"
#include "module.h"
#include "personality.h"
#include "services.h"
#include "trap.h"
#include "nt_image.h"
#include "nt_vm.h"
#include "nt_layout.h"
#include "ntcall.h"
#include "pe.h"

#define NTDLL_PATH "/packs/windows-support/lib/ntdll.dll"
#define NTDLL_HINT 0x180000000ull      /* ntdll's own base: used when it's free */
#define STACK_MAX  0x100000ull         /* 1 MiB, all committed (W4 brings growing stacks with exceptions) */

static const struct c2o_services *S;
/* nt_vm.c's view of the kernel: the service table's functions as they are. */
static struct nt_vm_ops kops;

static void bzero8(void *p, uint64_t n) { uint8_t *b = p; while (n--) *b++ = 0; }

/* ---- the PE format ---- */

static int pe_fmt_probe(const void *head, size_t len) { return pe_probe(head, len); }

static unsigned seg_flags(uint8_t prot) {
    return SEG_R | ((prot & PE_PROT_W) ? SEG_W : 0) | ((prot & PE_PROT_X) ? SEG_X : 0);
}

static int pe_fmt_load(const void *file, size_t len, struct exec_image *img) {
    struct pe_image *pe = S->kmalloc(sizeof *pe);
    if (!pe) return C2O_ENOMEM;
    int r = pe_parse(file, len, pe) ? C2O_ENOEXEC : 0;
    if (!r && pe->nsections + 1 > EXEC_MAX_SEGS) r = C2O_ENOEXEC;
    /* exec_setup and ntdll read the headers as one page. */
    if (!r && pe->size_of_headers > PE_PAGE) r = C2O_ENOEXEC;
    if (!r) {
        bzero8(img, sizeof *img);
        const char *name = "nt";
        for (int i = 0; name[i]; i++) img->personality[i] = name[i];
        /* Movable by pe_movable's rule (the same for DLLs): relocations
         * to apply, or DYNAMIC_BASE with none; otherwise it stays at its
         * own base or isn't run. */
        img->flags = pe_movable(pe) ? IMG_RELOC : 0;
        img->align = 0x10000;
        /* A DLL with no entry point (our ntdll) still needs a start inside
         * its code for the kernel's check; the first executable section's. */
        uint64_t entry = pe->entry_rva;
        for (unsigned i = 0; !entry && i < pe->nsections; i++)
            if (pe->sec[i].prot & PE_PROT_X) entry = pe->sec[i].rva;
        img->entry = pe->image_base + entry;
        img->stack_size = pe->stack_reserve < STACK_MAX ? pe->stack_reserve : STACK_MAX;
        img->stack_size = (img->stack_size + 0xfff) & ~0xfffull;
        img->stack_commit = img->stack_size;
        /* The headers, then each section; bytes past raw_size are zero. */
        img->nseg = 1 + pe->nsections;
        img->seg[0].vaddr = pe->image_base;
        img->seg[0].offset = 0;
        img->seg[0].filesz = pe->size_of_headers;
        img->seg[0].memsz = pe->size_of_headers;
        img->seg[0].flags = SEG_R;
        for (unsigned i = 0; i < pe->nsections; i++) {
            struct exec_seg *sg = &img->seg[1 + i];
            sg->vaddr = pe->image_base + pe->sec[i].rva;
            sg->offset = pe->sec[i].raw_off;
            sg->filesz = pe->sec[i].raw_size;
            sg->memsz = pe->sec[i].vsize;
            sg->flags = seg_flags(pe->sec[i].prot);
        }
    }
    S->kfree(pe);
    return r;
}

/* Relocate an image the kernel mapped at a slide, one field at a time
 * from a copy of its relocation table (no whole-image copy in kernel
 * memory, so no size limit beyond the table's), and make the header's
 * ImageBase say where it is. */
static int pe_fmt_fixup(struct exec_ctx *x, const void *file, size_t len, const struct exec_image *img,
                        uint64_t slide) {
    (void)img;
    if (!slide) return 0;
    struct pe_image *pe = S->kmalloc(sizeof *pe);
    if (!pe) return C2O_ENOMEM;
    int r = pe_parse(file, len, pe) ? C2O_ENOEXEC : 0;
    const struct pe_dir *d = &pe->dir[PE_DIR_BASERELOC];
    uint64_t base = pe->image_base + slide;
    uint8_t *t = 0;
    if (!r && d->size > NT_RELOC_TABLE_MAX) r = C2O_ENOMEM;
    if (!r && d->size && !(t = S->kmalloc(d->size))) r = C2O_ENOMEM;
    struct pe_reloc_iter it;
    if (!r && d->size && (S->exec_read(x, base + d->rva, t, d->size) || pe_reloc_begin(t, d->size, pe, &it)))
        r = C2O_ENOEXEC;
    uint32_t rva;
    uint64_t v;
    while (!r && d->size && pe_reloc_next(&it, &rva) == PE_OK) {
        if (S->exec_read(x, base + rva, &v, 8)) r = C2O_ENOEXEC;
        v += slide;
        if (!r && S->exec_write(x, base + rva, &v, 8)) r = C2O_ENOEXEC;
    }
    if (!r) {          /* pe_parse accepted the file: e_lfanew is inside it */
        const uint8_t *f = file;
        uint64_t lfanew = (uint64_t)f[0x3c] | (uint64_t)f[0x3d] << 8 | (uint64_t)f[0x3e] << 16 | (uint64_t)f[0x3f] << 24;
        if (S->exec_write(x, base + lfanew + 4 + 20 + 24, &base, 8)) r = C2O_ENOEXEC;
    }
    if (t) S->kfree(t);
    S->kfree(pe);
    return r;
}

static const struct binfmt pe_format = {
    .name = "pe",
    .probe = pe_fmt_probe,
    .load = pe_fmt_load,
    .fixup = pe_fmt_fixup,
};

/* ---- the NT personality ---- */

/* Per process. */
struct nt_proc {
    uint64_t ntdll_lo, ntdll_hi;   /* ntdll's code: the only place SVCs may come from */
    uint64_t teb;                  /* x18 for the first thread */
    uint64_t peb;
    struct nt_vm vm;               /* allocations and images, as Windows counts them */
};

/* A mapped image read back into a fresh view (sections at their RVAs, the
 * gaps between them zero). */
static uint8_t *read_view(struct exec_ctx *x, uint64_t base, struct pe_image *pe) {
    uint8_t *head = S->kmalloc(PE_PAGE);    /* kernel frames stay under 4 KiB */
    if (!head) return 0;
    int bad = S->exec_read(x, base, head, PE_PAGE) || pe_parse_view(head, PE_PAGE, pe);
    S->kfree(head);
    if (bad) return 0;
    uint8_t *v = S->kmalloc(pe->size_of_image);
    if (!v) return 0;
    bzero8(v, pe->size_of_image);
    int r = S->exec_read(x, base, v, pe->size_of_headers);
    for (unsigned i = 0; !r && i < pe->nsections; i++)
        r = S->exec_read(x, base + pe->sec[i].rva, v + pe->sec[i].rva, pe->sec[i].vsize);
    if (r) { S->kfree(v); return 0; }
    return v;
}

/* The program's span: its lowest to its highest segment, page-rounded. */
static void image_span(const struct exec_ctx *x, uint64_t *lo, uint64_t *hi) {
    *lo = ~0ull;
    *hi = 0;
    for (int i = 0; i < x->img->nseg; i++) {
        const struct exec_seg *g = &x->img->seg[i];
        if (g->vaddr < *lo) *lo = g->vaddr;
        if (g->vaddr + g->memsz > *hi) *hi = g->vaddr + g->memsz;
    }
    *lo += x->slide;
    *hi = (*hi + x->slide + 0xfff) & ~0xfffull;
}

static int nt_exec_setup(struct exec_ctx *x) {
    struct pe_image *nt = S->kmalloc(sizeof *nt);
    struct nt_proc *pd = S->kmalloc(sizeof *pd);
    uint8_t *nv = 0, *block = 0;
    int r = (!nt || !pd) ? C2O_ENOMEM : 0;
    if (pd) { bzero8(pd, sizeof *pd); x->pers_data = pd; }   /* the exit hook frees it on failure */
    /* ntdll: loaded through the PE format, at its own base when free. Our
     * ntdll binds the program's imports itself (W2). */
    struct exec_loaded ld;
    if (!r) r = S->exec_load_image(x, NTDLL_PATH, NTDLL_HINT, &ld);
    if (!r && !(nv = read_view(x, ld.lo, nt))) r = C2O_ENOEXEC;
    uint64_t entry;
    if (!r && nt_entry(nv, nt, ld.lo, &entry)) r = C2O_ENOEXEC;
    for (unsigned i = 0; !r && i < nt->nsections; i++)
        if (nt->sec[i].prot & PE_PROT_X) {
            uint64_t lo = ld.lo + nt->sec[i].rva, hi = lo + nt->sec[i].vsize;
            if (!pd->ntdll_lo || lo < pd->ntdll_lo) pd->ntdll_lo = lo;
            if (hi > pd->ntdll_hi) pd->ntdll_hi = hi;
        }
    /* Both images count as allocations (NtQueryVirtualMemory says
     * MEM_IMAGE) and can't be unmapped by a call. */
    uint64_t elo, ehi;
    image_span(x, &elo, &ehi);
    if (!r && (nt_vm_add(&kops, &pd->vm, elo, ehi - elo, NT_MEM_IMAGE, NT_PAGE_EXECUTE_WRITECOPY, 1) ||
               nt_vm_add(&kops, &pd->vm, ld.lo, ld.hi - ld.lo, NT_MEM_IMAGE, NT_PAGE_EXECUTE_WRITECOPY, 1)))
        r = C2O_ENOMEM;
    /* The PEB, the first TEB and the process parameters. */
    struct nt_block_in in;
    uint64_t size = 0, va = 0;
    if (!r) {
        bzero8(&in, sizeof in);
        in.exe_base = x->img->seg[0].vaddr + x->slide;
        in.path = x->path;
        for (in.path_len = 0; x->path[in.path_len]; in.path_len++) {}
        in.args = x->args;
        in.args_len = x->args_len;
        in.stack_top = x->stack_top;
        in.stack_size = x->stack_size;
        in.pid = (uint32_t)S->proc_pid(x->proc);
        if (nt_block_size(&in, &size)) r = C2O_E2BIG;
    }
    if (!r) r = S->exec_map(x, &va, size, SEG_R | SEG_W, 0);
    if (!r && !(block = S->kmalloc(size))) r = C2O_ENOMEM;
    if (!r) {
        in.va = va;
        if (nt_build_block(&in, block, size)) r = C2O_E2BIG;
    }
    if (!r) r = S->exec_write(x, va, block, size);
    if (!r) {
        pd->peb = va + NT_BLOCK_PEB;
        pd->teb = va + NT_BLOCK_TEB;
        x->entry = entry;
    }
    if (block) S->kfree(block);
    if (nv) S->kfree(nv);
    if (nt) S->kfree(nt);
    return r;
}

/* No argument block on the stack: the program finds its command line in
 * the process parameters. x0 = the PEB for C2oLdrStart. */
static int nt_build_stack(struct exec_ctx *x) {
    const struct nt_proc *pd = x->pers_data;
    x->sp = x->stack_top & ~15ull;
    x->reg[0] = pd->peb;
    return 0;
}

static void nt_thread_start(struct process *p, struct trap_frame *f) {
    const struct nt_proc *pd = S->proc_data(p);
    f->x[18] = pd ? pd->teb : 0;
}

static void nt_exit(struct process *p, void *data, int why) {
    (void)p; (void)why;
    struct nt_proc *pd = data;
    if (pd) nt_vm_clear(&kops, &pd->vm);
    S->kfree(data);
}

/* Console handles stand for the process's descriptors 0-2. */
static int handle_fd(uint64_t h) {
    switch (h) {
    case NT_HANDLE_STDIN: return 0;
    case NT_HANDLE_STDOUT: return 1;
    case NT_HANDLE_STDERR: return 2;
    default: return -1;
    }
}

static uint32_t nt_status(long err) {
    return err == C2O_EFAULT ? NT_STATUS_ACCESS_VIOLATION : err == C2O_EBADF ? NT_STATUS_INVALID_HANDLE
                                                                             : NT_STATUS_UNSUCCESSFUL;
}

/* Windows callers expect the whole buffer written: native writes move at
 * most C2O_IO_MAX at a time, so loop. The I/O status block is checked
 * before anything is written. */
static uint32_t nt_write_file(struct trap_frame *f) {
    int fd = handle_fd(f->x[0]);
    uint64_t iosb = f->x[4], buf = f->x[5], len = (uint32_t)f->x[6];
    if (fd < 0) return NT_STATUS_INVALID_HANDLE;
    uint64_t io[2] = { 0, 0 };
    if (iosb && S->copy_to_user(iosb, io, sizeof io)) return NT_STATUS_ACCESS_VIOLATION;
    /* The native write on our own frame copy: its arguments, nothing else. */
    struct trap_frame t;
    bzero8(&t, sizeof t);
    uint64_t done = 0;
    long n = 0;
    while (done < len) {
        t.x[0] = (uint64_t)fd; t.x[1] = buf + done; t.x[2] = len - done;
        if ((n = S->svc_native(&t, SYS_WRITE)) <= 0) break;
        done += (uint64_t)n;
    }
    uint32_t status = n < 0 ? nt_status(n) : NT_STATUS_SUCCESS;
    io[0] = status;
    io[1] = done;
    if (iosb && S->copy_to_user(iosb, io, sizeof io)) return NT_STATUS_ACCESS_VIOLATION;
    return status;
}

/* ---- W2: memory and images ---- */

/* The mapped file: read through the process's own descriptor with the
 * native seek and read (into the process's memory). */
struct fdfile { long fd; };
static int fd_read(void *ctx, uint64_t off, uint64_t dst, uint64_t len) {
    struct fdfile *ff = ctx;
    struct trap_frame t;
    bzero8(&t, sizeof t);
    t.x[0] = (uint64_t)ff->fd; t.x[1] = off; t.x[2] = C2O_SEEK_SET;
    if (S->svc_native(&t, SYS_SEEK) != (long)off) return -1;
    while (len) {
        bzero8(&t, sizeof t);
        t.x[0] = (uint64_t)ff->fd; t.x[1] = dst; t.x[2] = len < C2O_IO_MAX ? len : C2O_IO_MAX;
        long n = S->svc_native(&t, SYS_READ);
        if (n <= 0) return -1;
        dst += (uint64_t)n;
        len -= (uint64_t)n;
    }
    return 0;
}

static uint32_t open_status(long e) {
    return e == C2O_EFAULT ? NT_ST_ACCESS_VIOLATION
         : (e == C2O_ENOENT || e == C2O_ENOTDIR || e == C2O_EISDIR || e == C2O_ENAMETOOLONG) ? NT_ST_OBJECT_NAME_NOT_FOUND
         : e == C2O_EMFILE ? NT_ST_NO_MEMORY : NT_ST_INVALID_PARAMETER;
}

/* (path, path_len, *base, *size): a C2O path in UTF-8 (ntdll translates
 * Windows paths); the outputs are checked writable before anything is
 * mapped, so a bad pointer never leaves an image behind. */
static uint32_t nt_map(struct nt_proc *pd, struct trap_frame *f) {
    uint64_t path = f->x[0], plen = f->x[1], ob = f->x[2], os = f->x[3], zero = 0;
    if (!plen || plen > 4096) return NT_ST_OBJECT_NAME_NOT_FOUND;
    if (S->copy_to_user(ob, &zero, 8) || S->copy_to_user(os, &zero, 8)) return NT_ST_ACCESS_VIOLATION;
    struct trap_frame t;
    bzero8(&t, sizeof t);
    t.x[0] = path; t.x[1] = plen; t.x[2] = C2O_O_READ;
    long fd = S->svc_native(&t, SYS_OPEN);
    if (fd < 0) return open_status(fd);
    bzero8(&t, sizeof t);
    t.x[0] = (uint64_t)fd; t.x[1] = 0; t.x[2] = C2O_SEEK_END;
    long len = S->svc_native(&t, SYS_SEEK);
    struct fdfile ff = { fd };
    struct nt_file file = { len > 0 ? (uint64_t)len : 0, &ff, fd_read };
    uint64_t base = 0, size = 0;
    uint32_t st = len > 0 ? nt_map_image(&kops, &pd->vm, &file, &base, &size) : NT_ST_INVALID_IMAGE_FORMAT;
    bzero8(&t, sizeof t);
    t.x[0] = (uint64_t)fd;
    S->svc_native(&t, SYS_CLOSE);
    if (!st && (S->copy_to_user(ob, &base, 8) || S->copy_to_user(os, &size, 8))) {
        nt_unmap_image(&kops, &pd->vm, base);
        st = NT_ST_ACCESS_VIOLATION;
    }
    return st;
}

static uint32_t nt_vm_call(struct nt_proc *pd, struct trap_frame *f, uint64_t nr) {
    if (f->x[0] != NT_CURRENT_PROCESS) return NT_ST_INVALID_HANDLE;
    uint64_t base, size;
    uint32_t st, old = 0;
    switch (nr) {
    case NTC_UNMAP_VIEW:
        return nt_unmap_image(&kops, &pd->vm, f->x[1]);
    case NTC_ALLOCATE_VM:      /* (process, *base, zero_bits, *size, type, protect) */
        if (S->copy_from_user(&base, f->x[1], 8) || S->copy_from_user(&size, f->x[3], 8)) return NT_ST_ACCESS_VIOLATION;
        if (S->copy_to_user(f->x[1], &base, 8) || S->copy_to_user(f->x[3], &size, 8)) return NT_ST_ACCESS_VIOLATION;
        st = nt_vm_allocate(&kops, &pd->vm, &base, f->x[2], &size, (uint32_t)f->x[4], (uint32_t)f->x[5]);
        break;
    case NTC_FREE_VM:          /* (process, *base, *size, type) */
        if (S->copy_from_user(&base, f->x[1], 8) || S->copy_from_user(&size, f->x[2], 8)) return NT_ST_ACCESS_VIOLATION;
        if (S->copy_to_user(f->x[1], &base, 8) || S->copy_to_user(f->x[2], &size, 8)) return NT_ST_ACCESS_VIOLATION;
        st = nt_vm_free(&kops, &pd->vm, &base, &size, (uint32_t)f->x[3]);
        break;
    case NTC_PROTECT_VM:       /* (process, *base, *size, new, *old) */
        if (S->copy_from_user(&base, f->x[1], 8) || S->copy_from_user(&size, f->x[2], 8)) return NT_ST_ACCESS_VIOLATION;
        if (S->copy_to_user(f->x[1], &base, 8) || S->copy_to_user(f->x[2], &size, 8) ||
            S->copy_to_user(f->x[4], &old, 4)) return NT_ST_ACCESS_VIOLATION;
        st = nt_vm_protect(&kops, &pd->vm, &base, &size, (uint32_t)f->x[3], &old);
        if (!st && S->copy_to_user(f->x[4], &old, 4)) return NT_ST_ACCESS_VIOLATION;
        break;
    default: {                 /* NTC_QUERY_VM (process, base, class, buffer, length, *returned) */
        if (f->x[2] != 0) return NT_ST_INVALID_INFO_CLASS;          /* MemoryBasicInformation only */
        if (f->x[4] < sizeof(struct nt_mbi)) return NT_ST_INFO_LENGTH_MISMATCH;
        struct nt_mbi m;
        st = nt_vm_query(&kops, &pd->vm, f->x[1], &m);
        if (st) return st;
        uint64_t n = sizeof m;
        if (S->copy_to_user(f->x[3], &m, sizeof m) || (f->x[5] && S->copy_to_user(f->x[5], &n, 8)))
            return NT_ST_ACCESS_VIOLATION;
        return NT_ST_SUCCESS;
    }
    }
    /* The in/out values, written back only when the call worked (they were
     * checked writable before it ran). */
    if (!st && (S->copy_to_user(f->x[1], &base, 8) || S->copy_to_user(nr == NTC_ALLOCATE_VM ? f->x[3] : f->x[2], &size, 8)))
        return NT_ST_ACCESS_VIOLATION;
    return st;
}

static void nt_dispatch(struct trap_frame *f) {
    struct nt_proc *pd = S->proc_data(S->proc_current());
    /* Only our ntdll talks to the kernel: an SVC from anywhere else is a
     * program making its own (real Windows) system calls. elr is the
     * instruction after the svc. */
    uint64_t pc = f->elr - 4;
    if (!pd || pc < pd->ntdll_lo || pc >= pd->ntdll_hi) S->proc_kill(C2O_STATUS_GATE);
    uint32_t status;
    switch (f->x[8]) {
    case NTC_ABI_VERSION:
        status = NT_ABI_VERSION;
        break;
    case NTC_TERMINATE_PROCESS:
        if (f->x[0] != NT_CURRENT_PROCESS) { status = NT_STATUS_INVALID_HANDLE; break; }
        S->proc_exit((uint32_t)f->x[1]);
    case NTC_WRITE_FILE:
        status = nt_write_file(f);
        break;
    case NTC_CLOSE:
        status = handle_fd(f->x[0]) >= 0 ? NT_STATUS_SUCCESS : NT_STATUS_INVALID_HANDLE;
        break;
    case NTC_MAP_IMAGE:
        status = nt_map(pd, f);
        break;
    case NTC_UNMAP_VIEW:
    case NTC_ALLOCATE_VM:
    case NTC_FREE_VM:
    case NTC_PROTECT_VM:
    case NTC_QUERY_VM:
        status = nt_vm_call(pd, f, f->x[8]);
        break;
    default:
        status = NT_STATUS_INVALID_SYSTEM_SERVICE;
        break;
    }
    f->x[0] = status;
}

static const struct pers_ops nt_ops = {
    .version = PERS_OPS_VERSION,
    .flags = PERS_TPIDRRO_CPU,
    .ret = PERS_RET_NATIVE,
    .exec_setup = nt_exec_setup,
    .build_stack = nt_build_stack,
    .thread_start = nt_thread_start,
    .exit = nt_exit,
};

static const struct personality nt_personality = {
    .name = "nt",
    .svc_imm = NT_SVC_GATE,
    .nr_reg = 8,
    .dispatch = nt_dispatch,
    .ops = &nt_ops,
};

/* ---- the module ---- */

static int nt_init(void) {
    S = c2o_services(C2O_SERVICES_VERSION);
    if (!S || S->size < sizeof *S) return -1;
    kops.map = S->vm_map;
    kops.unmap = S->vm_unmap;
    kops.protect = S->vm_protect;
    kops.query = S->vm_query;
    kops.copy_from_user = S->copy_from_user;
    kops.copy_to_user = S->copy_to_user;
    kops.alloc = S->kmalloc;
    kops.free = S->kfree;
    if (S->binfmt_register(&pe_format)) return -1;
    if (S->personality_register(&nt_personality)) {
        S->binfmt_unregister(&pe_format);
        return -1;
    }
    return 0;
}

static void nt_fini(void) {
    S->personality_unregister(&nt_personality);
    S->binfmt_unregister(&pe_format);
}

const struct c2o_module c2o_module = {
    .magic = MODULE_MAGIC,
    .api = MODULE_API_VERSION,
    .name = "windows-support",
    .init = nt_init,
    .exit = nt_fini,
};
