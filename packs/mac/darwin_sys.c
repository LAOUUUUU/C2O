/* The Darwin system call layer (Mac track M1): decode, run through
 * darwin_ops, return the XNU way. The convention is in darwin_sys.h; it
 * matches what probes on macOS 27.2 showed (research/mac-track/
 * EXTERNAL-local-probes.md) and the dispatch shape of xnu's sleh.c and
 * systemcalls.c, read as a specification. Our own code. */
#include "darwin_sys.h"
#include "c2o_abi.h"

int darwin_errno(long e) {
    switch (e) {
    case C2O_ENOSYS: return DARWIN_ENOSYS;
    case C2O_EFAULT: return DARWIN_EFAULT;
    case C2O_EBADF: return DARWIN_EBADF;
    case C2O_EINVAL: return DARWIN_EINVAL;
    case C2O_ENOENT: return DARWIN_ENOENT;
    case C2O_ECHILD: return DARWIN_ECHILD;
    case C2O_ENOMEM: return DARWIN_ENOMEM;
    case C2O_ENOEXEC: return DARWIN_ENOEXEC;
    case C2O_ENOTDIR: return DARWIN_ENOTDIR;
    case C2O_EISDIR: return DARWIN_EISDIR;
    case C2O_EEXIST: return DARWIN_EEXIST;
    case C2O_ENOTEMPTY: return DARWIN_ENOTEMPTY;
    case C2O_ENAMETOOLONG: return DARWIN_ENAMETOOLONG;
    case C2O_EMFILE: return DARWIN_EMFILE;
    case C2O_EBUSY: return DARWIN_EBUSY;
    case C2O_E2BIG: return DARWIN_E2BIG;
    case C2O_ENOSPC: return DARWIN_ENOSPC;
    case C2O_EROFS: return DARWIN_EROFS;
    case C2O_EACCES: return DARWIN_EACCES;
    case C2O_EPRIV: return DARWIN_EPERM;
    case C2O_EBADPACK: return DARWIN_EFTYPE;   /* "inappropriate file type or format" */
    case C2O_ESIG: return DARWIN_EAUTH;        /* "authentication error" */
    case C2O_ESTALE: return DARWIN_ESTALE;
    /* N1: the network's */
    case C2O_EMSGSIZE: return DARWIN_EMSGSIZE;
    case C2O_EADDRINUSE: return DARWIN_EADDRINUSE;
    case C2O_EADDRNOTAVAIL: return DARWIN_EADDRNOTAVAIL;
    case C2O_ENETUNREACH: return DARWIN_ENETUNREACH;
    case C2O_EHOSTUNREACH: return DARWIN_EHOSTUNREACH;
    case C2O_ECONNREFUSED: return DARWIN_ECONNREFUSED;
    case C2O_EDESTADDRREQ: return DARWIN_EDESTADDRREQ;
    case C2O_ENETDOWN: return DARWIN_ENETDOWN;
    case C2O_ENODEV: return DARWIN_ENXIO;      /* if_nametoindex's and IP_BOUND_IF's, for no such interface */
    case C2O_ENOTSOCK: return DARWIN_ENOTSOCK;
    case C2O_EAFNOSUPPORT: return DARWIN_EAFNOSUPPORT;
    case C2O_EPROTONOSUPPORT: return DARWIN_EPROTONOSUPPORT;
    case C2O_ENOTCONN: return DARWIN_ENOTCONN;
    case C2O_EPROTO: return DARWIN_EPROTO;
    case C2O_EINPROGRESS: return DARWIN_EINPROGRESS;
    case C2O_EALREADY: return DARWIN_EALREADY;
    case C2O_EISCONN: return DARWIN_EISCONN;
    case C2O_ECONNRESET: return DARWIN_ECONNRESET;
    case C2O_ETIMEDOUT: return DARWIN_ETIMEDOUT;
    case C2O_EPIPE: return DARWIN_EPIPE;
    case DARWIN_ERR_NOTSUP: return DARWIN_ENOTSUP;
    case DARWIN_ERR_IO: return DARWIN_EIO;
    default: return DARWIN_EIO;                /* an error this table doesn't know yet */
    }
}

void darwin_result(struct trap_frame *f, long r) {
    if (r < 0) {
        f->x[0] = (uint64_t)darwin_errno(r);
        f->spsr |= DARWIN_SPSR_C;
    } else {
        f->x[0] = (uint64_t)r;
        f->spsr &= ~DARWIN_SPSR_C;
    }
}

void darwin_syscall(struct trap_frame *f, const struct darwin_ops *ops) {
    uint64_t x16 = f->x[DARWIN_NR_REG];
    int32_t t = (int32_t)(uint32_t)x16;
    if (t == DARWIN_PLATFORM) {
        /* The thread's TSD base (libSystem keeps errno there). No result
         * convention: the registers stay as they are, x0 aside for get. */
        if (f->x[3] == DARWIN_PLAT_SET_TSD) ops->set_tsd(f->x[0]);
        else if (f->x[3] == DARWIN_PLAT_GET_TSD) f->x[0] = ops->get_tsd();
        else ops->kill_badsys(0x80000000u, x16);
        return;
    }
    if (t < 0) {
        /* Mach traps return their value in x0; nothing else changes. */
        if (t == DARWIN_TRAP_ABSTIME) f->x[0] = ops->abstime();
        else if (t == DARWIN_TRAP_TIMEBASE) f->x[0] = ops->timebase(f->x[0]);
        else f->x[0] = KERN_INVALID_ARGUMENT;
        return;
    }
    uint32_t nr = (uint32_t)x16 & 0xffff;
    const uint64_t *a = &f->x[0];
    if (nr == 0) {                                /* indirect: syscall(nr, ...) */
        nr = (uint32_t)f->x[0] & 0xffff;
        a = &f->x[1];
    }
    long r;
    switch (nr) {
    case DARWIN_SYS_EXIT:
        ops->exit((uint32_t)a[0]);
        return;
    case DARWIN_SYS_WRITE:
        /* write(int fd, const void *buf, size_t n): XNU refuses n > INT_MAX. */
        r = a[2] > 0x7fffffff ? C2O_EINVAL : ops->write((int32_t)(uint32_t)a[0], a[1], a[2]);
        break;
    case DARWIN_SYS_GETPID:
        r = ops->getpid();
        break;
    default:
        if (!darwin_bsd_known(nr)) {
            ops->kill_badsys(nr, x16);
            return;
        }
        r = ops->bsd(nr, a);
        break;
    }
    /* x0 and the carry flag in the personality's convention; x1 = 0. */
    ops->result(f, r);
    f->x[1] = 0;
}

int darwin_bsd_known(uint32_t nr) {
    switch (nr) {
    case DARWIN_SYS_EXIT: case DARWIN_SYS_WRITE: case DARWIN_SYS_GETPID:
    case DARWIN_SYS_READ: case DARWIN_SYS_OPEN: case DARWIN_SYS_CLOSE: case DARWIN_SYS_MUNMAP:
    case DARWIN_SYS_MPROTECT: case DARWIN_SYS_PREAD: case DARWIN_SYS_MMAP: case DARWIN_SYS_LSEEK:
    case DARWIN_SYS_SYSCTLBYNAME: case DARWIN_SYS_ISSETUGID: case DARWIN_SYS_FSTAT64: case DARWIN_SYS_GETENTROPY:
        return 1;
    default:
        return 0;
    }
}

/* ---- M2 translations ---- */
int darwin_open_flags(uint32_t d, unsigned *c) {
    static const unsigned acc[4] = { C2O_O_READ, C2O_O_WRITE, C2O_O_READ | C2O_O_WRITE, 0 };
    if ((d & DARWIN_O_ACCMODE) == DARWIN_O_ACCMODE) return C2O_EINVAL;
    unsigned r = acc[d & DARWIN_O_ACCMODE];
    if (d & DARWIN_O_CREAT) r |= C2O_O_CREATE;
    if (d & DARWIN_O_EXCL) r |= C2O_O_EXCL;
    if (d & DARWIN_O_TRUNC) r |= C2O_O_TRUNC;
    if (d & DARWIN_O_APPEND) r |= C2O_O_APPEND;
    if (d & DARWIN_O_NOFOLLOW) r |= C2O_O_NOFOLLOW;
    *c = r;
    return 0;
}

uint32_t darwin_new_mode(uint32_t mode) { return C2O_MODE_SET | (mode & 0755); }

int darwin_prot(uint32_t prot, unsigned *c) {
    if (prot & ~(uint32_t)DARWIN_PROT_MASK) return C2O_EINVAL;
    /* The bits are the same on both sides (read 1, write 2, exec 4). */
    *c = (prot & 1 ? C2O_PROT_READ : 0) | (prot & 2 ? C2O_PROT_WRITE : 0) | (prot & 4 ? C2O_PROT_EXEC : 0);
    return 0;
}

static int page_round(uint64_t len, uint64_t *out) {
    if (len > ~0ull - (DARWIN_PAGE - 1)) return C2O_EINVAL;
    *out = (len + DARWIN_PAGE - 1) & ~(DARWIN_PAGE - 1);
    return 0;
}

int darwin_range(uint64_t addr, uint64_t len, uint64_t *rlen) {
    if (addr % DARWIN_PAGE) return C2O_EINVAL;
    return page_round(len, rlen);
}

int darwin_mmap_args(uint64_t addr, uint64_t len, uint32_t prot, uint32_t flags, int32_t fd, uint64_t off,
                     struct darwin_map *m) {
    /* Flags we know; NORESERVE and the cache hints (0x200, 0x400) change nothing here. */
    const uint32_t known = DARWIN_MAP_SHARED | DARWIN_MAP_PRIVATE | DARWIN_MAP_FIXED | DARWIN_MAP_NORESERVE |
                           0x200 | 0x400 | DARWIN_MAP_JIT | DARWIN_MAP_ANON;
    if (flags & ~known) return C2O_EINVAL;
    if (flags & DARWIN_MAP_JIT) return DARWIN_ERR_NOTSUP;    /* W^X exceptions: not before a decision (open question 12) */
    if ((flags & DARWIN_MAP_SHARED) && (flags & DARWIN_MAP_PRIVATE)) return C2O_EINVAL;
    if (!len || darwin_prot(prot, &m->prot) || page_round(len, &m->len)) return C2O_EINVAL;
    if (flags & DARWIN_MAP_FIXED) {
        if (addr % DARWIN_PAGE) return C2O_EINVAL;
        m->addr = addr;
        m->flags = C2O_MAP_FIXED;
    } else {
        m->addr = addr & ~(DARWIN_PAGE - 1);      /* a hint */
        m->flags = 0;
    }
    if (flags & DARWIN_MAP_ANON) {
        /* fd may carry a VM tag for anonymous memory: ignored, like off. */
        m->flags |= C2O_MAP_ANON;
        m->fd = -1;
        m->off = 0;
        return 0;
    }
    if (fd < 0) return C2O_EBADF;
    if (off % 0x1000) return C2O_EINVAL;
    /* A shared file mapping that can be written would have to reach the
     * file: no shared mappings yet. Read-only it's the same as private. */
    if (!(flags & DARWIN_MAP_PRIVATE) && (m->prot & C2O_PROT_WRITE)) return DARWIN_ERR_NOTSUP;
    m->fd = fd;
    m->off = off;
    return 0;
}

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

void darwin_stat(const struct c2o_stat *in, uint8_t out[DARWIN_STAT_SIZE]) {
    for (int i = 0; i < DARWIN_STAT_SIZE; i++) out[i] = 0;
    uint32_t mode = in->type == C2O_T_DIR ? 0040755u : in->type == C2O_T_FILE ? 0100644u : 0020666u;
    put32(out + 0, 1);                                     /* st_dev */
    out[4] = (uint8_t)mode;                                /* st_mode (16 bits) */
    out[5] = (uint8_t)(mode >> 8);
    uint32_t nlink = in->nlink > 0xffff ? 0xffff : in->nlink;
    out[6] = (uint8_t)nlink;                               /* st_nlink (16 bits) */
    out[7] = (uint8_t)(nlink >> 8);
    put64(out + 8, in->ino);                               /* st_ino */
    put64(out + 96, in->size);                             /* st_size */
    put64(out + 104, (in->size + 511) / 512);              /* st_blocks */
    put32(out + 112, 4096);                                /* st_blksize */
}

const void *darwin_sysctl(const char *name, uint64_t len, uint64_t *vlen) {
    static const uint64_t pagesize = DARWIN_PAGE;          /* hw.pagesize is 64-bit on macOS */
    static const struct { const char *name; const void *v; uint64_t n; } tab[] = {
        { "hw.pagesize", &pagesize, sizeof pagesize },
    };
    for (unsigned i = 0; i < sizeof tab / sizeof tab[0]; i++) {
        uint64_t k = 0;
        while (k < len && tab[i].name[k] && tab[i].name[k] == name[k]) k++;
        if (k == len && !tab[i].name[k]) {
            *vlen = tab[i].n;
            return tab[i].v;
        }
    }
    return 0;
}

uint64_t darwin_ns(uint64_t count, uint64_t frq) {
    if (!frq) return 0;
    /* rem < frq < 2^34, so rem * 10^9 can't overflow. */
    return count / frq * 1000000000ull + count % frq * 1000000000ull / frq;
}
