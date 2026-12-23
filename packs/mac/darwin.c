/* The mac pack's kernel module (Mac track M1, M2): registers the Mach-O
 * binary format and the Darwin personality (svc #0x80, number in x16) with
 * the kernel, and runs Darwin calls on the native kernel. M2: a dynamic
 * program gets our dyld as its interpreter (exec_setup) and the Darwin
 * start-up stack (build_stack); the M2 calls (files, memory, the TSD base,
 * time) run here. The parser
 * (macho.c) and the call layer (darwin_sys.c) are pure and tested on the
 * host; this file is the glue. Module API 2: everything goes through the
 * personality service table (services.h), asked for once in init. Results
 * use the kernel's carry convention (PERS_RET_CARRY, darwin_errno as
 * map_error, svc_result). Our own code. */
#include <stddef.h>
#include "binfmt.h"
#include "c2o_abi.h"
#include "darwin_sys.h"
#include "macho.h"
#include "module.h"
#include "personality.h"
#include "services.h"
#include "sysreg.h"
#include "trap.h"

static const struct c2o_services *S;

/* Our dyld, from the pack, mapped in place of /usr/lib/dyld. */
#define DYLD_PATH "/packs/mac/usr/lib/dyld"
/* Where dyld goes: one of 16 places 16 MiB apart, a new one for each
 * program (deterministic until K10's CSPRNG; it shows dyld's self-rebase
 * really runs at several slides). Far above programs (0x1_0000_0000 + slide). */
#define DYLD_HINT_BASE 0x0000600000000000ull
#define DYLD_HINT_STEP (16ull << 20)
static unsigned dyld_seq;

/* ---- Darwin calls on the native kernel ---- */
/* A native call on a frame of its own (svc_native reads x0-x5 of it), so
 * the Darwin frame stays as the program left it. */
static long native4(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    struct trap_frame t = { 0 };
    t.x[0] = a0;
    t.x[1] = a1;
    t.x[2] = a2;
    t.x[3] = a3;
    return S->svc_native(&t, nr);
}
static long native(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) { return native4(nr, a0, a1, a2, 0); }

/* read/write move at most C2O_IO_MAX bytes per native call; a Darwin call
 * moves all it can (programs expect whole reads of files), stopping at a
 * short transfer. An error after some bytes moved returns the count. */
static long transfer(uint64_t nr, int64_t fd, uint64_t buf, uint64_t len) {
    if (fd < 0) return C2O_EBADF;
    uint64_t done = 0;
    do {
        uint64_t n = len - done < C2O_IO_MAX ? len - done : C2O_IO_MAX;
        long r = native(nr, (uint64_t)fd, buf + done, n);
        if (r < 0) return done ? (long)done : r;
        done += (uint64_t)r;
        if ((uint64_t)r < n) break;
    } while (done < len);
    return (long)done;
}

static long d_write(int64_t fd, uint64_t buf, uint64_t len) { return transfer(SYS_WRITE, fd, buf, len); }
static long d_getpid(void) { return S->proc_pid(S->proc_current()); }
static void d_exit(uint32_t value) { S->proc_exit(value); }

static void d_kill(uint32_t nr, uint64_t x16) {
    int pid = S->proc_pid(S->proc_current());
    if (nr == 0x80000000u)
        S->kprintf("c2o: darwin: process %d killed: the platform call isn't there yet (x16 = 0x%llx)\n", pid,
                   (unsigned long long)x16);
    else
        S->kprintf("c2o: darwin: process %d killed: no Darwin system call %u (x16 = 0x%llx)\n", pid, nr,
                   (unsigned long long)x16);
    S->proc_kill(C2O_STATUS_BADSYS);
}

static void d_result(struct trap_frame *f, long r) { S->svc_result(f, r); }

/* ---- M2 calls ---- */
/* The length of a NUL-terminated user string shorter than max: the
 * length, C2O_EFAULT, or C2O_ENAMETOOLONG. */
static long user_strlen(uint64_t p, uint64_t max) {
    for (uint64_t i = 0; i < max; i++) {
        char c;
        if (S->copy_from_user(&c, p + i, 1)) return C2O_EFAULT;
        if (!c) return (long)i;
    }
    return C2O_ENAMETOOLONG;
}

/* Random bytes only from the CPU's own generator (RNDR, FEAT_RNG) until
 * K10 brings a kernel CSPRNG: anything mixed from counters would be
 * guessable, and programs use getentropy for keys. Without RNDR (most
 * CPUs QEMU and Apple's hypervisor show) getentropy fails with EIO, said
 * once in the kernel log. 0, or -1 if no random number came. */
static int rndr64(uint64_t *v) {
    if (!((read_sysreg(id_aa64isar0_el1) >> 60) & 0xf)) return -1;
    for (int tries = 0; tries < 16; tries++) {
        uint64_t x, ok;
        __asm__ volatile("mrs %0, s3_3_c2_c4_0\n cset %1, ne" : "=r"(x), "=r"(ok) : : "cc");
        if (ok) {
            *v = x;
            return 0;
        }
    }
    return -1;
}
static int said_no_entropy;

static long d_open(uint64_t path, uint32_t dflags, uint32_t mode) {
    unsigned cflags;
    long n = user_strlen(path, C2O_PATH_MAX);
    if (n < 0) return n;
    if (darwin_open_flags(dflags, &cflags)) return C2O_EINVAL;
    return native4(SYS_OPEN, path, (uint64_t)n, cflags, darwin_new_mode(mode));
}

/* pread: the native kernel has no positioned read yet; one thread per
 * process until K9, so seek there, read, and seek back. */
static long d_pread(int64_t fd, uint64_t buf, uint64_t len, int64_t off) {
    if (off < 0) return C2O_EINVAL;
    long was = native(SYS_SEEK, (uint64_t)fd, 0, C2O_SEEK_CUR);
    if (was < 0) return was;
    long r = native(SYS_SEEK, (uint64_t)fd, (uint64_t)off, C2O_SEEK_SET);
    if (r >= 0) r = transfer(SYS_READ, fd, buf, len);
    native(SYS_SEEK, (uint64_t)fd, (uint64_t)was, C2O_SEEK_SET);
    return r;
}

static long d_fstat(int64_t fd, uint64_t buf) {
    /* The native call writes its smaller struct into the program's buffer;
     * read it back and write Darwin's layout over it. */
    struct c2o_stat st;
    uint8_t out[DARWIN_STAT_SIZE];
    _Static_assert(sizeof st <= DARWIN_STAT_SIZE, "c2o_stat fits Darwin's");
    long r = native(SYS_FSTAT, (uint64_t)fd, buf, 0);
    if (r < 0) return r;
    if (S->copy_from_user(&st, buf, sizeof st)) return C2O_EFAULT;
    darwin_stat(&st, out);
    return S->copy_to_user(buf, out, sizeof out) ? C2O_EFAULT : 0;
}

/* sysctlbyname(name, namelen, old, oldlenp, new, newlen): read-only. */
static long d_sysctl(uint64_t name, uint64_t namelen, uint64_t old, uint64_t oldlenp, uint64_t new, uint64_t newlen) {
    char buf[DARWIN_SYSCTL_NAME_MAX];
    uint64_t vlen, have;
    if (namelen > sizeof buf) return C2O_ENOENT;
    if (S->copy_from_user(buf, name, namelen)) return C2O_EFAULT;
    const void *v = darwin_sysctl(buf, namelen, &vlen);
    if (!v) return C2O_ENOENT;
    if (new || newlen) return C2O_EROFS;          /* Darwin says EPERM; nothing is settable */
    if (!oldlenp) return C2O_EINVAL;
    if (old) {
        if (S->copy_from_user(&have, oldlenp, sizeof have)) return C2O_EFAULT;
        /* As XNU (measured): a 64-bit number fits a 4-byte buffer if its
         * value does; any other short buffer is ENOMEM with *oldlenp = 0. */
        uint64_t n64 = 0;
        if (have < vlen && vlen == 8 && have == 4) {
            for (int i = 0; i < 8; i++) n64 |= (uint64_t)((const uint8_t *)v)[i] << (8 * i);
            if (n64 <= 0xffffffffu) vlen = 4;
        }
        if (have < vlen) {
            uint64_t zero = 0;
            return S->copy_to_user(oldlenp, &zero, sizeof zero) ? C2O_EFAULT : C2O_ENOMEM;
        }
        if (S->copy_to_user(old, v, vlen)) return C2O_EFAULT;
    }
    return S->copy_to_user(oldlenp, &vlen, sizeof vlen) ? C2O_EFAULT : 0;
}

static long d_getentropy(uint64_t buf, uint64_t len) {
    if (len > DARWIN_ENTROPY_MAX) return C2O_EINVAL;
    uint8_t b[DARWIN_ENTROPY_MAX];
    for (uint64_t i = 0; i < len; i += 8) {
        uint64_t v;
        if (rndr64(&v)) {
            if (!__atomic_exchange_n(&said_no_entropy, 1, __ATOMIC_RELAXED))
                S->kprintf("c2o: darwin: getentropy: no hardware random numbers and no CSPRNG yet (K10): EIO\n");
            return DARWIN_ERR_IO;
        }
        for (int k = 0; k < 8 && i + k < len; k++) b[i + k] = (uint8_t)(v >> (8 * k));
    }
    long r = S->copy_to_user(buf, b, len) ? C2O_EFAULT : 0;
    for (uint64_t i = 0; i < len; i++) ((volatile uint8_t *)b)[i] = 0;
    return r;
}

static long d_bsd(uint32_t nr, const uint64_t *a) {
    int64_t fd = (int32_t)(uint32_t)a[0];         /* file descriptors are 32-bit ints */
    struct darwin_map m;
    uint64_t len;
    unsigned prot;
    long r;
    switch (nr) {
    case DARWIN_SYS_READ:
        return a[2] > 0x7fffffff ? C2O_EINVAL : transfer(SYS_READ, fd, a[1], a[2]);
    case DARWIN_SYS_OPEN:
        return d_open(a[0], (uint32_t)a[1], (uint32_t)a[2]);
    case DARWIN_SYS_CLOSE:
        return fd < 0 ? C2O_EBADF : native(SYS_CLOSE, (uint64_t)fd, 0, 0);
    case DARWIN_SYS_LSEEK:
        if (fd < 0) return C2O_EBADF;
        if ((uint32_t)a[2] > C2O_SEEK_END) return C2O_EINVAL;
        return native(SYS_SEEK, (uint64_t)fd, a[1], (uint32_t)a[2]);
    case DARWIN_SYS_PREAD:
        if (fd < 0) return C2O_EBADF;
        return a[2] > 0x7fffffff ? C2O_EINVAL : d_pread(fd, a[1], a[2], (int64_t)a[3]);
    case DARWIN_SYS_MMAP:
        if (!a[1]) return 0;                      /* XNU (measured): length 0 maps nothing and returns 0 */
        r = darwin_mmap_args(a[0], a[1], (uint32_t)a[2], (uint32_t)a[3], (int32_t)(uint32_t)a[4], a[5], &m);
        return r ? r : S->vm_map(m.addr, m.len, m.prot, m.flags, m.fd, m.off);
    case DARWIN_SYS_MUNMAP:
        if (darwin_range(a[0], a[1], &len) || !len) return C2O_EINVAL;
        return S->vm_unmap(a[0], len);
    case DARWIN_SYS_MPROTECT:
        if (darwin_range(a[0], a[1], &len) || darwin_prot((uint32_t)a[2], &prot)) return C2O_EINVAL;
        return len ? S->vm_protect(a[0], len, prot) : 0;
    case DARWIN_SYS_SYSCTLBYNAME:
        return d_sysctl(a[0], a[1], a[2], a[3], a[4], a[5]);
    case DARWIN_SYS_ISSETUGID:
        return 0;                                 /* no set-id programs on C2O */
    case DARWIN_SYS_FSTAT64:
        return fd < 0 ? C2O_EBADF : d_fstat(fd, a[1]);
    case DARWIN_SYS_GETENTROPY:
        return d_getentropy(a[0], a[1]);
    default:
        return C2O_ENOSYS;                        /* darwin_bsd_known and this switch disagree */
    }
}

static void d_set_tsd(uint64_t v) { S->proc_set_tpidrro(v); }
static uint64_t d_get_tsd(void) { return read_sysreg(tpidrro_el0); }
static uint64_t d_abstime(void) { return darwin_ns(read_sysreg(cntvct_el0), read_sysreg(cntfrq_el0)); }
static uint64_t d_timebase(uint64_t info) {
    static const uint32_t one[2] = { 1, 1 };      /* numer, denom: abstime is in nanoseconds */
    return S->copy_to_user(info, one, sizeof one) ? KERN_INVALID_ADDRESS : KERN_SUCCESS;
}

static const struct darwin_ops ops = { d_write, d_getpid, d_exit, d_kill, d_result,
                                       d_bsd, d_set_tsd, d_get_tsd, d_abstime, d_timebase };

static void dispatch(struct trap_frame *f) { darwin_syscall(f, &ops); }

static long map_error(long err) { return darwin_errno(err); }

/* ---- registration ---- */
static int load(const void *file, size_t len, struct exec_image *img) {
    int r = macho_load(file, len, img);
    if (r) S->kprintf("c2o: darwin: Mach-O refused: %s\n", macho_strerror(r));
    return r;
}

static const struct binfmt macho_format = { .name = "mach-o", .probe = macho_probe, .load = load };

/* ---- exec (M2) ---- */
/* Where the main program's mach_header is: its __TEXT starts the file (or
 * its slice), so it is the mapped segment with the lowest file offset. */
static uint64_t main_header(const struct exec_ctx *x) {
    const struct exec_image *img = x->img;
    const struct exec_seg *best = 0;
    for (int i = 0; i < img->nseg; i++) {
        const struct exec_seg *s = &img->seg[i];
        if (!(s->flags & SEG_RESERVE) && s->filesz && (!best || s->offset < best->offset)) best = s;
    }
    return best ? best->vaddr + x->slide : 0;
}

static int read_filetype(struct exec_ctx *x, uint64_t mh, uint32_t *type) {
    uint32_t h[4];
    if (!mh || S->exec_read(x, mh, h, sizeof h) || h[0] != MH_MAGIC_64) return C2O_ENOEXEC;
    *type = h[3];
    return 0;
}

/* A dynamic program (relocatable: the parser only lets LC_MAIN + dyld
 * programs and dyld itself move) gets our dyld; dyld itself can't be run. */
static int exec_setup(struct exec_ctx *x) {
    if (!(x->img->flags & IMG_RELOC)) return 0;   /* static (M1): starts at its own entry */
    uint32_t type;
    if (read_filetype(x, main_header(x), &type)) return C2O_ENOEXEC;
    if (type != MH_EXECUTE) {
        S->kprintf("c2o: darwin: %s is dyld, not a program\n", x->path);
        return C2O_ENOEXEC;
    }
    unsigned seq = __atomic_fetch_add(&dyld_seq, 1, __ATOMIC_RELAXED);
    struct exec_loaded dl;
    int r = S->exec_load_image(x, DYLD_PATH, DYLD_HINT_BASE + (seq % 16) * DYLD_HINT_STEP, &dl);
    if (r) {
        S->kprintf("c2o: darwin: can't load dyld (%s): %d\n", DYLD_PATH, r);
        return r;
    }
    if (read_filetype(x, dl.lo, &type) || type != MH_DYLINKER) {
        S->kprintf("c2o: darwin: %s isn't a dyld\n", DYLD_PATH);
        return C2O_ENOEXEC;
    }
    x->entry = dl.entry;
    return 0;
}

/* XNU's start-up stack, from sp up: [the program's mach_header (dynamic
 * programs only)], argc, argv[], 0, envp[], 0, apple[], 0, then the
 * strings. apple[0] = "executable_path=<path as exec'd>". Every register
 * starts at 0 for dyld (it reads the stack); a static program also gets
 * x0 = argc, x1 = argv, x2 = envp, as in M1. */
static int build_stack(struct exec_ctx *x) {
    static const char exe[] = "executable_path=";
    uint64_t plen = 0;
    while (x->path[plen]) plen++;
    uint64_t napple = 1, slen = x->args_len + x->env_len + sizeof exe - 1 + plen + 1;
    int dyn = (x->img->flags & IMG_RELOC) != 0;
    uint64_t nvec = (uint64_t)dyn + 1 + x->argc + 1 + x->envc + 1 + napple + 1;
    uint8_t *strs = S->kmalloc(slen);
    uint64_t *vec = S->kmalloc(nvec * 8);
    int r = C2O_ENOMEM;
    if (!strs || !vec) goto out;
    uint64_t at = 0;
    for (uint64_t i = 0; i < x->args_len; i++) strs[at++] = (uint8_t)x->args[i];
    for (uint64_t i = 0; i < x->env_len; i++) strs[at++] = (uint8_t)x->env[i];
    for (uint64_t i = 0; i < sizeof exe - 1; i++) strs[at++] = (uint8_t)exe[i];
    for (uint64_t i = 0; i <= plen; i++) strs[at++] = (uint8_t)x->path[i];
    uint64_t base;
    if ((r = S->exec_push(x, strs, slen, &base))) goto out;
    /* Pointers to each string: argc of them, then envc, then the apple ones. */
    uint64_t v = 0, s = base, argv_at, envp_at = 0;
    if (dyn) vec[v++] = main_header(x);
    vec[v++] = x->argc;
    argv_at = v;
    for (int part = 0; part < 3; part++) {
        uint64_t count = part == 0 ? x->argc : part == 1 ? x->envc : napple;
        if (part == 1) envp_at = v;
        for (uint64_t k = 0; k < count; k++) {
            vec[v++] = s;
            while (strs[s - base]) s++;
            s++;
        }
        vec[v++] = 0;
    }
    uint64_t sp;
    if ((r = S->exec_push(x, vec, nvec * 8, &sp))) goto out;
    if (!dyn) {
        x->reg[0] = x->argc;
        x->reg[1] = sp + argv_at * 8;
        x->reg[2] = sp + envp_at * 8;
    }
out:
    if (strs) S->kfree(strs);
    if (vec) S->kfree(vec);
    return r;
}

/* Results in the carry convention; dyld and the Darwin stack at exec.
 * Designated: pers_ops grows at its end (K9 added fault and signal). The
 * TSD base (TPIDRRO_EL0) is the calling thread's own value, 0 at exec. */
static const struct pers_ops darwin_ops = {
    .version = PERS_OPS_VERSION,
    .ret = PERS_RET_CARRY,
    .map_error = map_error,
    .exec_setup = exec_setup,
    .build_stack = build_stack,
};
static const struct personality darwin = {
    .name = "darwin",
    .svc_imm = DARWIN_SVC_IMM,
    .nr_reg = DARWIN_NR_REG,
    .dispatch = dispatch,
    .ops = &darwin_ops,
};

static int mac_init(void) {
    S = c2o_services(C2O_SERVICES_VERSION);
    if (!S || S->size < sizeof *S) return -1;
    if (S->binfmt_register(&macho_format)) {
        S->kprintf("c2o: darwin: can't register the Mach-O format\n");
        return -1;
    }
    if (S->personality_register(&darwin)) {
        S->kprintf("c2o: darwin: can't register the darwin personality (svc #0x80)\n");
        S->binfmt_unregister(&macho_format);
        return -1;
    }
    S->kprintf("c2o: darwin: Mach-O format and darwin personality (svc #0x80, x16) registered\n");
    return 0;
}

static void mac_exit(void) {
    int a = S->personality_unregister(&darwin), b = S->binfmt_unregister(&macho_format);
    S->kprintf("c2o: darwin: unregistered (%d, %d)\n", a, b);
}

const struct c2o_module c2o_module = { MODULE_MAGIC, MODULE_API_VERSION, "mac", mac_init, mac_exit };
