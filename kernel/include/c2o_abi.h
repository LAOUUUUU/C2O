/* The native C2O system call ABI, shared by the kernel and user programs.
 * A program enters the kernel with `svc #0xC2`, the call number in x8 and
 * arguments in x0-x5; the result comes back in x0 (negative = error). */
#ifndef C2O_ABI_H
#define C2O_ABI_H
#ifndef __ASSEMBLER__
#include <stdint.h>
#endif

#define C2O_SVC_IMM 0xC2

/* Call numbers (x8). Paths are (pointer, length) pairs: no NUL needed,
 * none allowed inside, at most C2O_PATH_MAX - 1 bytes; relative paths
 * start at the process's working directory. */
#define SYS_EXIT      0   /* exit(code): never returns; the parent sees code & 0xff */
#define SYS_WRITE     1   /* write(fd, buf, len): bytes written */
#define SYS_YIELD     2   /* yield(): 0 */
#define SYS_SLEEP_MS  3   /* sleep_ms(ms): 0 */
#define SYS_GETPID    4   /* getpid(): pid */
#define SYS_SPAWN     5   /* spawn(path, path_len, args, args_len): child pid */
#define SYS_WAIT      6   /* wait(pid or -1, status_ptr or 0, flags): pid, or 0 (C2O_WNOHANG) */
#define SYS_CLOCK_MS  7   /* clock_ms(): milliseconds since boot */
#define SYS_OPEN      8   /* open(path, path_len, flags): fd */
#define SYS_CLOSE     9   /* close(fd): 0 */
#define SYS_READ      10  /* read(fd, buf, len): bytes read, 0 at the end */
#define SYS_SEEK      11  /* seek(fd, offset, whence): the new offset */
#define SYS_STAT      12  /* stat(path, path_len, struct c2o_stat *): 0 */
#define SYS_FSTAT     13  /* fstat(fd, struct c2o_stat *): 0 */
#define SYS_READDIR   14  /* readdir(fd, struct c2o_dirent *): 1, or 0 after the last */
#define SYS_MKDIR     15  /* mkdir(path, path_len): 0 */
#define SYS_UNLINK    16  /* unlink(path, path_len): a file or an empty directory; 0 */
#define SYS_CHDIR     17  /* chdir(path, path_len): 0 */
#define SYS_GETCWD    18  /* getcwd(buf, len): length without the NUL it writes */
#define SYS_EXEC      19  /* exec(path, path_len, args, args_len): only returns on error */
/* Support packs (K7): checked against the kernel's keyring, files under
 * /packs/<name>/, the module loaded. */
#define SYS_PACK_INSTALL 20  /* pack_install(path, path_len): 0 */
#define SYS_PACK_REMOVE  21  /* pack_remove(name, name_len): 0 */
#define SYS_PACK_LIST    22  /* pack_list(struct c2o_packinfo *, max): how many */
/* K8: spawn and exec with an environment and a start-up block. */
#define SYS_SPAWNX    23  /* spawnx(const struct c2o_spawnx *): child pid */
#define SYS_EXECX     24  /* execx(const struct c2o_spawnx *): only returns on error */
/* K8 part b: the process's memory. Pages appear on first touch. */
#define SYS_MMAP      25  /* mmap(addr, len, prot, flags, fd, off): the address */
#define SYS_MUNMAP    26  /* munmap(addr, len): 0 */
#define SYS_MPROTECT  27  /* mprotect(addr, len, prot): 0 */
#define SYS_COUNT     28

/* Arguments for spawn and exec: args_len bytes of NUL-terminated strings
 * back to back (argv[0] first), at most C2O_ARGS_MAX bytes and
 * C2O_ARGC_MAX strings. args_len 0 means argv = { path }. The program
 * starts with x0 = argc, x1 = argv (on its stack, NULL-terminated). */
#define C2O_ARGS_MAX  1024
#define C2O_ARGC_MAX  32

/* spawnx and execx (K8): one request in user memory. args and env are in
 * the spawn format (env_len 0: an empty environment); startup is an opaque
 * block the new program's personality reads at exec (native programs
 * ignore it). Native programs start with x0 = argc, x1 = argv, x2 = envp
 * (both NULL-terminated, envp right after argv's NULL, on the stack). The
 * old spawn/exec pass an empty environment. */
#ifndef __ASSEMBLER__
struct c2o_spawnx {
    uint64_t path, path_len;
    uint64_t args, args_len;
    uint64_t env, env_len;
    uint64_t startup, startup_len;
    uint64_t flags;           /* 0 */
};
#endif
#define C2O_ARGSX_MAX    65536   /* args, and env, bytes each */
#define C2O_ARGCX_MAX    4096    /* args, and env, strings each */
#define C2O_STARTUP_MAX  65536

/* mmap/mprotect prot: any of these, or 0 (no access); never WRITE with EXEC. */
#define C2O_PROT_READ  1
#define C2O_PROT_WRITE 2
#define C2O_PROT_EXEC  4
/* mmap flags. Without FIXED or NOREPLACE, addr is a hint (0: anywhere);
 * the kernel picks 64 KiB-aligned addresses below 2^47. */
#define C2O_MAP_ANON      0x01   /* memory of its own (fd ignored), zero-filled */
#define C2O_MAP_FIXED     0x02   /* exactly at addr, replacing what is there (never a guard range) */
#define C2O_MAP_NOREPLACE 0x04   /* exactly at addr, or C2O_EEXIST if anything is there */
#define C2O_MAP_RESERVE   0x08   /* address space only (reserve); FIXED over memory: give it back (decommit) */
#define C2O_MAP_GUARD     0x10   /* the pages start as one-shot guard pages (first touch clears each) */
/* Without ANON: a private copy of fd's bytes from off (page-aligned; fd
 * open for reading, a regular file); past the file's end: zeros. Writes
 * stay in the process. */

/* What a range of the address space is (the service table's vm_query). */
#define C2O_VM_FREE     0
#define C2O_VM_ANON     1
#define C2O_VM_RESERVED 2
#define C2O_VM_GUARD    3   /* never mappable */
#define C2O_VM_FILE     4
#ifndef __ASSEMBLER__
struct c2o_vminfo {
    uint64_t start, end;      /* the whole region (or gap) holding the address */
    uint32_t kind;            /* C2O_VM_* */
    uint32_t prot, maxprot;   /* C2O_PROT_* */
    uint32_t guard;           /* one-shot guard pages */
};
#endif

#define C2O_WNOHANG   1   /* wait: return 0 instead of blocking */

/* open flags */
#define C2O_O_READ    0x01
#define C2O_O_WRITE   0x02
#define C2O_O_CREATE  0x04   /* make the file if it isn't there */
#define C2O_O_EXCL    0x08   /* with CREATE: fail if it is there */
#define C2O_O_TRUNC   0x10   /* with WRITE: cut a file to 0 bytes */
#define C2O_O_APPEND  0x20   /* every write goes to the end */

/* seek whence */
#define C2O_SEEK_SET  0
#define C2O_SEEK_CUR  1
#define C2O_SEEK_END  2

#define C2O_PATH_MAX  256    /* bytes with the NUL */
#define C2O_NAME_MAX  63     /* bytes in one path component */
#define C2O_FD_MAX    32     /* open files per process */
#define C2O_IO_MAX    65536  /* bytes per read or write call; callers loop */

/* File types */
#define C2O_T_FILE 1
#define C2O_T_DIR  2
#define C2O_T_DEV  3

#ifndef __ASSEMBLER__
struct c2o_stat {
    uint32_t type;          /* C2O_T_* */
    uint32_t nlink;         /* 0 once unlinked (still open) */
    uint64_t size;
    uint64_t ino;           /* unique within its file system */
};

/* pack_list: every pack the kernel knows this boot, installed or only
 * remembered (its highest serial, so an older one can't come back). */
struct c2o_packinfo {
    char name[32];
    char version[16];
    uint64_t serial;
    uint32_t installed;
    uint32_t module;        /* it has a kernel module, loaded */
    uint32_t nfiles;
    uint32_t ndeps;
};

struct c2o_dirent {
    uint32_t type;
    uint32_t name_len;
    uint64_t size;
    char name[C2O_NAME_MAX + 1];   /* NUL-terminated */
};
#endif

/* Errors (negative results). */
#define C2O_ENOSYS  (-1)  /* no such call */
#define C2O_EFAULT  (-2)  /* a pointer isn't mapped for this access in the process */
#define C2O_EBADF   (-3)  /* not an open fd, or not open for this */
#define C2O_EINVAL  (-4)
#define C2O_ENOENT  (-5)  /* no such file or directory */
#define C2O_ECHILD  (-6)  /* not a child, or already being waited for */
#define C2O_ENOMEM  (-7)
#define C2O_ENOEXEC (-8)  /* not a format or personality the kernel knows */
#define C2O_ENOTDIR (-9)  /* a path component isn't a directory */
#define C2O_EISDIR  (-10)
#define C2O_EEXIST  (-11)
#define C2O_ENOTEMPTY (-12)
#define C2O_ENAMETOOLONG (-13)
#define C2O_EMFILE  (-14) /* the process has C2O_FD_MAX files open */
#define C2O_EBUSY   (-15) /* a mount point */
#define C2O_E2BIG   (-16) /* arguments or program too big */
#define C2O_ENOSPC  (-17) /* file too big, or no memory for its data */
#define C2O_EROFS   (-18) /* the file system doesn't allow this */
#define C2O_EBADPACK (-19) /* not a well-formed pack, or its module was refused */
#define C2O_ESIG    (-20) /* not signed by a key the kernel trusts */
#define C2O_ESTALE  (-21) /* older than a pack of that name seen before */

/* The exit status of a process the kernel killed. Programs' own codes are
 * 0-255, so these can't be forged. */
#define C2O_STATUS_FAULT (-128)   /* a fault (bad access, undefined instruction...) */
#define C2O_STATUS_GATE  (-129)   /* svc with another personality's immediate */
#define C2O_STATUS_BADSYS (-130)  /* K8: a call number its personality doesn't have (personalities kill with it) */

/* Programs name their personality in an ELF note: owner "C2O", type 1,
 * the description a NUL-terminated personality name ("c2o" for native). */
#define C2O_NOTE_PERSONALITY 1

/* The user address space. */
#define USER_MIN        0x10000ull               /* nothing below: null guard */
#define USER_IMAGE_TOP  0x0000700000000000ull    /* program segments end below */
#define USER_STACK_TOP  0x00007ffffff00000ull
#define USER_STACK_SIZE 0x10000ull               /* 64 KiB, a guard page under it */
#define USER_TOP        0x0001000000000000ull    /* 48-bit TTBR0 range */
#define USER_IMAGE_MAX  0x10000000ull            /* 256 MiB of segments per program */
#endif
