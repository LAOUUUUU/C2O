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
#define SYS_MKDIR     15  /* mkdir(path, path_len, mode): 0; mode as open's (U1) */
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
/* K9: threads, waits on user addresses, signals, pipes. */
#define SYS_THREAD_CREATE 28  /* thread_create(const struct c2o_thread_req *): the new thread's id */
#define SYS_THREAD_EXIT   29  /* thread_exit(value): never returns; the last thread ends the process with value */
#define SYS_THREAD_JOIN   30  /* thread_join(tid, uint32_t *value or 0, flags): tid */
#define SYS_GETTID        31  /* gettid(): the calling thread's id (the main thread's is the pid) */
#define SYS_FUTEX_WAIT    32  /* futex_wait(addr, expected, size, timeout_ns): 0 when woken */
#define SYS_FUTEX_WAKE    33  /* futex_wake(addr, n): how many threads were woken */
#define SYS_SIGACTION     34  /* sigaction(sig, const struct c2o_sigaction *new or 0, struct c2o_sigaction *old or 0): 0 */
#define SYS_SIGMASK       35  /* sigmask(how, set, uint64_t *old or 0): 0 (the calling thread's mask) */
#define SYS_SIGRETURN     36  /* sigreturn(const struct c2o_ucontext *): resumes it; an error only if it is bad */
#define SYS_KILL          37  /* kill(pid, sig): 0 (sig 0: only check that pid exists) */
#define SYS_TKILL         38  /* tkill(tid, sig): 0, to one thread */
#define SYS_SIGALTSTACK   39  /* sigaltstack(base, size): 0 (size 0: none) */
#define SYS_PIPE          40  /* pipe(int32_t fds[2]): 0; fds[0] reads, fds[1] writes */
#define SYS_DUP2          41  /* dup2(fd, newfd or -1): newfd (closed first if open), or the lowest free fd */
/* 42-43: free. K11a: shared-memory objects (decision 023); 47 stays K11a's spare, K10 starts at 48. */
#define SYS_SHM_CREATE    44  /* shm_create(size, flags 0): an fd open for reading and writing on a new object */
#define SYS_SHM_RESTRICT  45  /* shm_restrict(fd): a new fd on the same object, open for reading only */
#define SYS_VM_STATS      46  /* vm_stats(pid or 0, struct c2o_vmstats *): 0 */
/* K10: file metadata, links, rename, free space, time, randomness. */
#define SYS_STATX       48  /* statx(path, path_len, flags, struct c2o_statx *): 0 (flags C2O_AT_NOFOLLOW) */
#define SYS_FSTATX      49  /* fstatx(fd, struct c2o_statx *): 0 */
#define SYS_SETATTR     50  /* setattr(path, path_len, flags, const struct c2o_setattr *): 0 */
#define SYS_FSETATTR    51  /* fsetattr(fd, const struct c2o_setattr *): 0 */
#define SYS_RENAME      52  /* rename(old, old_len, new, new_len, flags): 0 (flags C2O_RENAME_*) */
#define SYS_SYMLINK     53  /* symlink(target, target_len, path, path_len): 0 */
#define SYS_READLINK    54  /* readlink(path, path_len, buf, buf_len): the target's length (at most buf_len bytes copied, no NUL) */
#define SYS_STATFS      55  /* statfs(path, path_len, struct c2o_statfs *): 0 */
#define SYS_FTRUNCATE   56  /* ftruncate(fd, size): 0 */
#define SYS_CLOCK_NS    57  /* clock_ns(clock): nanoseconds (C2O_CLOCK_*) */
#define SYS_GETENTROPY  58  /* getentropy(buf, len, flags): 0; len at most C2O_ENTROPY_MAX */
/* G5: devices a program drives itself (decision 025). 48-63 are K10's. */
#define SYS_DEVCTL        64  /* devctl(fd, op, arg, len): the op's result (>= 0) */
/* K11b (decision 026) */
#define SYS_WAIT_MANY     65  /* wait_many(struct c2o_wait *, n, deadline_ns, flags 0): how many are ready, 0 at the deadline */
#define SYS_TIMER_CREATE  66  /* timer_create(flags 0): a timer fd (disarmed) */
#define SYS_TIMER_SET     67  /* timer_set(fd, deadline_ns, period_ns, flags): 0 */
#define SYS_CHANNEL_CREATE 68 /* channel_create(int32_t fds[2]): 0 */
#define SYS_CHANNEL_WRITE 69  /* channel_write(fd, const struct c2o_msg *, flags): 0 */
#define SYS_CHANNEL_READ  70  /* channel_read(fd, struct c2o_msg *, flags 0): 0 */
#define SYS_THREAD_CLASS 71   /* thread_class(tid 0, C2O_CLASS_*): the calling thread's old class */
/* Disk lane D5-D6 (decision 027). */
#define SYS_FSYNC     72      /* fsync(fd, flags C2O_FSYNC_*): 0 once the file (and on c2fs everything before it) is durable */
#define SYS_SYNC      73      /* sync(flags 0): 0 once every file system's changes are durable */
#define SYS_MOUNT     74      /* mount(source, slen, path, plen, kind C2O_FSK_*, flags C2O_MOUNT_*): a block device's
                               * file system on an existing directory (D6: kind C2O_FSK_C2FS) */
#define SYS_UMOUNT    75      /* umount(path, plen, flags 0): changes made durable, the mount gone (C2O_EBUSY while
                               * a file in it is open or something is mounted below it) */
#define SYS_LINK      76      /* link(old, olen, new, nlen): another name for a file (old's link itself if a link) */
#define SYS_GETCRED   77      /* getcred(struct c2o_cred *): 0: who the caller is (U1) */
/* N1: sockets and the network's setup (decision 034; struct c2o_sockaddr and
 * the rest below). close, read, write, dup2, fstat and wait_many work on a
 * socket's fd as on any other. */
#define SYS_SOCKET    78      /* socket(family, type, protocol, flags C2O_SOCK_NONBLOCK): fd */
#define SYS_BIND      79      /* bind(fd, const struct c2o_sockaddr *, len): 0 */
#define SYS_CONNECT   80      /* connect(fd, const struct c2o_sockaddr *, len, flags C2O_MSG_*, deadline): 0 */
#define SYS_SEND_BATCH 81     /* send_batch(fd, struct c2o_sockmsg *, n, flags C2O_MSG_*, deadline): how many were sent */
#define SYS_RECV_BATCH 82     /* recv_batch(fd, struct c2o_sockmsg *, n, flags C2O_MSG_*, deadline): how many came */
#define SYS_SOCK_NAME 83      /* sock_name(fd, C2O_NAME_*, struct c2o_sockaddr *, len): the address's size */
#define SYS_SOCK_OPT  84      /* sock_opt(fd, C2O_SO_*, buf, len, set): 0 (set 1), or the bytes given (set 0) */
#define SYS_NET_CONFIG 85     /* net_config(C2O_NET_*, arg, len): see there */
/* N2b: TCP (decision 037) */
#define SYS_LISTEN    86      /* listen(fd, backlog, flags 0): 0 */
#define SYS_ACCEPT    87      /* accept(fd, struct c2o_sockaddr *peer or 0, len, flags, deadline): the connection's fd */
#define SYS_SHUTDOWN  88      /* shutdown(fd, C2O_SHUT_*): 0 */
#define SYS_COUNT     89
#define C2O_FSYNC_DATA 1      /* fsync: the data and the size only (c2fs: the same as 0) */
#define C2O_MOUNT_RDONLY 1    /* mount: read-only */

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
/* K9: spawnx flags. C2O_SPAWNX_FDMAP: the request is a struct
 * c2o_spawnx_fds; the child's fd i is the parent's fd map[i] (-1: closed),
 * for i < map_len (at most C2O_FD_MAX). Without it the child gets the
 * parent's fd 0-2. */
#define C2O_SPAWNX_FDMAP 0x100
/* U1: C2O_SPAWNX_CRED: the request is a struct c2o_spawnx_cred: the child is
 * who cred says (needs C2O_PRIV_SETCRED, and every privilege given). map_len 0
 * without FDMAP: fds 0-2 as usual. */
#define C2O_SPAWNX_CRED  0x200
#ifndef __ASSEMBLER__
struct c2o_spawnx_fds {
    struct c2o_spawnx x;      /* x.flags has C2O_SPAWNX_FDMAP */
    uint64_t map;             /* int32_t map[map_len] */
    uint64_t map_len;
};
struct c2o_cred;
struct c2o_spawnx_cred {
    struct c2o_spawnx_fds f;  /* f.x.flags has C2O_SPAWNX_CRED, and C2O_SPAWNX_FDMAP if map counts */
    uint64_t cred;            /* const struct c2o_cred * */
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
#define C2O_MAP_SHARED    0x20   /* K11a: fd is a shared-memory object: map its pages from off (page-aligned,
                                  * [off, off+len) inside the object); prot R or R|W (W needs an fd open for
                                  * writing), never X; not with ANON, RESERVE or GUARD */
/* Without ANON: a private copy of fd's bytes from off (page-aligned; fd
 * open for reading, a regular file); past the file's end: zeros. Writes
 * stay in the process. */

/* What a range of the address space is (the service table's vm_query). */
#define C2O_VM_FREE     0
#define C2O_VM_ANON     1
#define C2O_VM_RESERVED 2
#define C2O_VM_GUARD    3   /* never mappable */
#define C2O_VM_FILE     4
#define C2O_VM_SHM      5   /* K11a: pages of a shared-memory object */
#ifndef __ASSEMBLER__
struct c2o_vminfo {
    uint64_t start, end;      /* the whole region (or gap) holding the address */
    uint32_t kind;            /* C2O_VM_* */
    uint32_t prot, maxprot;   /* C2O_PROT_* */
    uint32_t guard;           /* one-shot guard pages */
};
#endif

#ifndef __ASSEMBLER__
/* K11a: vm_stats. Counts are pages unless named bytes. */
struct c2o_vmstats {
    uint64_t private_pages;   /* its own pages present (anonymous, file copies, stacks, code) */
    uint64_t shared_pages;    /* pages of shared objects present in its tables */
    uint64_t shared_bytes;    /* bytes of shared-object regions mapped (present or not) */
    uint64_t regions;         /* regions in its address space */
    uint64_t owned_objects;   /* live shared objects charged to it (its own and ones it passed on) */
    uint64_t owned_bytes;
    uint64_t all_objects;     /* the machine: live shared objects */
    uint64_t all_pages;       /* and the pages they hold */
};
#endif

#define C2O_WNOHANG   1   /* wait: return 0 instead of blocking */

/* K9: threads. A new thread starts at pc with sp, x0-x7 from x[] and
 * TPIDR_EL0 = tpidr (every other register 0). clear_tid: 0, or a 4-byte
 * aligned address where the kernel writes 0 and wakes one futex waiter
 * when the thread ends. */
#ifndef __ASSEMBLER__
struct c2o_thread_req {
    uint64_t pc, sp;
    uint64_t x[8];
    uint64_t tpidr;
    uint64_t clear_tid;
    uint64_t flags;           /* C2O_THREAD_* */
};
#endif
#define C2O_THREAD_DETACHED 1     /* nobody joins it: its record goes when it ends */
#define C2O_THREAD_MAX      64    /* threads per process, running or ended and not joined */
#define C2O_JOIN_DETACH     1     /* thread_join: detach it instead of waiting */
/* futex_wait: size 1, 2, 4 or 8 (addr aligned to it); timeout in ns,
 * C2O_FUTEX_FOREVER for none, 0 to not sleep. It may return 0 without a
 * wake for its address: callers re-check their condition. */
#define C2O_FUTEX_FOREVER (~0ull)

/* K9: signals 1-63, one bit each (bit n = signal n). Not queued: a
 * signal pending twice is delivered once. */
#define C2O_SIGHUP    1
#define C2O_SIGINT    2
#define C2O_SIGQUIT   3
#define C2O_SIGILL    4    /* undefined instruction, system register access */
#define C2O_SIGTRAP   5    /* BRK */
#define C2O_SIGABRT   6
#define C2O_SIGBUS    7    /* alignment faults */
#define C2O_SIGFPE    8
#define C2O_SIGKILL   9    /* can't be caught, blocked or ignored */
#define C2O_SIGUSR1   10
#define C2O_SIGSEGV   11   /* bad accesses; also guard pages (code C2O_SI_GUARD), if caught */
#define C2O_SIGUSR2   12
#define C2O_SIGPIPE   13   /* a write to a pipe nobody reads */
#define C2O_SIGALRM   14
#define C2O_SIGTERM   15   /* please end */
#define C2O_SIGCHLD   17   /* a child ended (ignored by default) */
#define C2O_NSIG      64   /* signals are 1 .. C2O_NSIG - 1 */
#define C2O_SIGBIT(n) (1ull << (n))

/* sigaction handler values besides an address */
#define C2O_SIG_DFL   0
#define C2O_SIG_IGN   1
/* sigaction flags */
#define C2O_SA_ONSTACK   1   /* run the handler on the alternate stack (sigaltstack) */
#define C2O_SA_RESETHAND 2   /* back to the default once delivered */
#define C2O_SA_NODEFER   4   /* don't block the signal while its handler runs */
/* sigmask how */
#define C2O_SIG_BLOCK    0
#define C2O_SIG_UNBLOCK  1
#define C2O_SIG_SETMASK  2

/* siginfo codes */
#define C2O_SI_USER   1   /* kill or tkill: pid and tid of the sender */
#define C2O_SI_KERNEL 2   /* the kernel (SIGPIPE) */
#define C2O_SI_FAULT  3   /* a fault: addr (FAR, for aborts) and esr */
#define C2O_SI_GUARD  4   /* a guard page was touched at addr (the access went ahead once handled) */
#define C2O_SI_CHILD  5   /* pid = the child that ended */

#ifndef __ASSEMBLER__
struct c2o_sigaction {
    uint64_t handler;         /* C2O_SIG_DFL, C2O_SIG_IGN or an address */
    uint64_t mask;            /* more signals blocked while it runs */
    uint64_t flags;           /* C2O_SA_* */
    uint64_t restorer;        /* with a handler: the code it returns to, which calls sigreturn */
};

struct c2o_siginfo {
    int32_t sig, code;        /* C2O_SI_* */
    int32_t pid, tid;         /* the sender (C2O_SI_USER) or the child (C2O_SI_CHILD) */
    uint64_t addr;            /* faults and guard pages */
    uint64_t esr;             /* faults: the exception syndrome */
};

/* The registers a handler interrupted, and what sigreturn puts back.
 * pstate: only N Z C V (bits 31-28) are taken back; pc must be a user
 * address. */
struct c2o_ucontext {
    uint64_t x[31];
    uint64_t sp, pc, pstate;
    uint64_t sigmask;         /* the thread's mask to restore */
    uint64_t flags;           /* 0 */
    uint64_t fpcr, fpsr;
    uint64_t v[64];           /* q0-q31 */
};

/* A native handler starts with sp at one of these (16-byte aligned),
 * x0 = sig, x1 = &info, x2 = &uc, x30 = the restorer. */
struct c2o_sigframe {
    struct c2o_siginfo info;
    struct c2o_ucontext uc;
};
#endif
#define C2O_PIPE_SIZE 65536   /* bytes a pipe holds */
#define C2O_PIPE_ATOMIC 4096  /* writes up to this size are never split */

/* open flags */
#define C2O_O_READ    0x01
#define C2O_O_WRITE   0x02
#define C2O_O_CREATE  0x04   /* make the file if it isn't there */
#define C2O_O_EXCL    0x08   /* with CREATE: fail if it is there */
#define C2O_O_TRUNC   0x10   /* with WRITE: cut a file to 0 bytes */
#define C2O_O_APPEND  0x20   /* every write goes to the end */
/* U1: with a mode for open's CREATE or mkdir: use it exactly. Without it a
 * mode of 0 means none was given: 0644, or 0755 for a directory. */
#define C2O_MODE_SET 0x10000
#define C2O_O_NOFOLLOW 0x40  /* K10: the last component may not be a symbolic link (C2O_ELOOP) */
/* K10: open's fourth argument (x3) is the new file's mode with CREATE:
 * 0 means 0644. mkdir makes directories 0755. */

/* seek whence */
#define C2O_SEEK_SET  0
#define C2O_SEEK_CUR  1
#define C2O_SEEK_END  2

#define C2O_PATH_MAX  4096   /* bytes with the NUL (K10; 256 before) */
#define C2O_NAME_MAX  255    /* bytes in one path component (K10; 63 before) */
#define C2O_FD_MAX    256    /* open files per process (K10; 32 before) */
#define C2O_IO_MAX    65536  /* bytes per read or write call; callers loop */

/* File types */
#define C2O_T_FILE 1
#define C2O_T_DIR  2
#define C2O_T_DEV  3
#define C2O_T_PIPE 4         /* K9 */
#define C2O_T_SHM  5         /* K11a: a shared-memory object (size = its bytes, ino = its id) */

#define C2O_T_TIMER 7        /* K11b */
#define C2O_T_SOCKET 9       /* N1 (8 is C2O_T_CHANNEL) */

/* K11b: timer fds. A read (8 bytes) blocks until the timer has expired and
 * gives a uint64_t: how many times since the last read or set. deadline is
 * monotonic ns (with REL: from now), NEVER disarms; period 0: once. */
#define C2O_TIMER_REL        1
#define C2O_TIMER_NEVER      (~0ull)
#define C2O_TIMER_PERIOD_MIN 100000ull   /* 100 us */
#define C2O_TIMER_PROC       64          /* live timers one process made */
#define C2O_TIMER_ALL        1024        /* and all of them */

/* K11b: wait_many. Up to C2O_WAIT_MAX items; each says what it wants and
 * gets in got what holds now (state, not edges; another reader may still
 * be faster). deadline: monotonic ns, 0 = only look, ~0 = none. HUP is
 * reported unasked. An fd closed during the wait stays waited on.
 *   FD     id = fd; pipes, the console, /dev/input/N, timers, channels, sockets; files and
 *          directories are always ready; others C2O_EINVAL. A STREAM socket: READ also at the
 *          end and for an error, WRITE also for one and when connecting has succeeded or
 *          failed, HUP when both directions are over; a listener: READ when accept has one
 *   FUTEX  id = address, size 1, 2, 4 or 8: READ when the value isn't
 *          `value`. Not counted by futex_wake
 *   CHILD  id = pid or -1: READ when one has ended (wait won't block) */
#define C2O_WAIT_MAX   64
#define C2O_WAIT_FD    1
#define C2O_WAIT_FUTEX 2
#define C2O_WAIT_CHILD 3
#define C2O_WAIT_READ  1u
#define C2O_WAIT_WRITE 2u
#define C2O_WAIT_HUP   4u
#ifndef __ASSEMBLER__
struct c2o_wait {
    uint32_t kind, want;      /* C2O_WAIT_FD..., events wanted */
    uint64_t id, value;
    uint32_t size;
    uint32_t got;             /* out */
};
#endif

/* K11b: urgent threads run before normal ones and preempt them when they
 * wake, for at most half of each 16 ms on a CPU while normal threads wait
 * there. Any thread may ask until users exist. New threads are normal. */
#define C2O_CLASS_NORMAL 0
#define C2O_CLASS_URGENT 1

/* K11b: channels: two ends, messages both ways, each up to C2O_CHAN_BYTES
 * and C2O_CHAN_FDS descriptors, whole and in order. Write copies the
 * descriptors (C2O_CHAN_MOVE: and closes the sender's once queued); on an
 * error nothing changed. C2O_EAGAIN: the queue is full, or the message
 * carries channel ends and the other end is itself in a message nobody has
 * received; C2O_EBUSY: it carries an end with channel ends in its own
 * queue; C2O_EINVAL: it carries one of this channel's own ends; C2O_EPIPE:
 * the other end is closed; C2O_ENOMEM: too much is queued in the machine
 * (or charged to the process that made the channel): wait_many doesn't
 * report that. Read takes a whole message or leaves it:
 * C2O_EMSGSIZE (len and nfds then say what it needs), C2O_EMFILE,
 * C2O_EAGAIN (none yet), C2O_EPIPE (none, and the other end is closed). It
 * doesn't block: wait_many does (READ, WRITE, HUP). */
#define C2O_T_CHANNEL   8
#define C2O_CHAN_BYTES  65536
#define C2O_CHAN_FDS    16
#define C2O_CHAN_QUEUE_MSGS  256          /* waiting at one end */
#define C2O_CHAN_QUEUE_BYTES (1u << 20)
#define C2O_CHAN_PROC   256               /* live channels one process made, wherever their ends are */
#define C2O_CHAN_ALL    4096              /* channels in the machine */
#define C2O_CHAN_MOVE   1                 /* write flags */
#ifndef __ASSEMBLER__
/* Who wrote a message, filled in by the kernel (app: 0 until programs have
 * identities). The structure may grow. */
struct c2o_sender {
    int32_t pid, tid;         /* never reused */
    uint32_t uid, gid;
    uint64_t session, app;
    uint64_t privs;           /* U1: C2O_PRIV_* it holds */
};
/* One message. In: where, and how much room (read) or data (write). Out,
 * on read: len and nfds. sender may be 0. */
struct c2o_msg {
    uint64_t buf, len;
    uint64_t fds, nfds;       /* int32_t fds[nfds] */
    uint64_t sender, sender_len;
};
#endif

/* K11a: shared-memory limits (decision 023). */
#define C2O_SHM_SIZE_MAX     (256ull << 20)   /* one object */
#define C2O_SHM_PROC_OBJECTS 256              /* live objects charged to one process */
#define C2O_SHM_PROC_BYTES   (512ull << 20)   /* bytes charged to one process */
#define C2O_T_LINK 6         /* K10: a symbolic link (5 is K11a's shared-memory object) */

/* K10: limits and flags of the metadata calls. */
#define C2O_SYMLOOP_MAX 40   /* symbolic links one lookup may follow */
#define C2O_AT_NOFOLLOW 1    /* statx, setattr: act on a symbolic link itself */
#define C2O_RENAME_NOREPLACE 1   /* rename: C2O_EEXIST if the new name exists */
/* Clocks for clock_ns. REALTIME is ns since 1970-01-01 UTC, C2O_ENOENT
 * when the machine has no wall clock; MONOTONIC is ns since boot. */
#define C2O_CLOCK_MONOTONIC 0
#define C2O_CLOCK_REALTIME  1
/* getentropy: blocks until the kernel's generator is first seeded, unless
 * NONBLOCK (then C2O_EAGAIN); a signal ends the wait with C2O_EINTR. */
#define C2O_ENTROPY_MAX     256
#define C2O_GRND_NONBLOCK   1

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

/* K10: everything about a file. Times are ns since 1970-01-01 UTC.
 * Owners and modes are stored and reported; nothing checks them until
 * users exist (sysplan U1). */
struct c2o_statx {
    uint32_t type;            /* C2O_T_* */
    uint32_t mode;            /* permission bits, 07777 */
    uint32_t uid, gid;
    uint32_t nlink;           /* 0 once unlinked (still open) */
    uint32_t flags;           /* C2O_ATTR_* */
    uint64_t size;            /* bytes; a link: its target's length */
    uint64_t alloc;           /* bytes of storage it holds */
    uint64_t ino;             /* unique within its file system */
    uint64_t dev;             /* which mounted file system */
    int64_t atime_ns, mtime_ns, ctime_ns, btime_ns;   /* access, modify, change, birth */
    uint64_t spare[4];
};
/* C2O attribute flags (Windows' and the Mac's file flags map onto them). */
#define C2O_ATTR_READONLY 0x01
#define C2O_ATTR_HIDDEN   0x02
#define C2O_ATTR_SYSTEM   0x04
#define C2O_ATTR_ARCHIVE  0x08
#define C2O_ATTR_APPEND   0x10    /* U1: only grows: no rewriting, cutting or removing without C2O_PRIV_AUDIT */
#define C2O_ATTR_MASK     0x1f

/* K10: setattr changes what mask names. */
struct c2o_setattr {
    uint32_t mask;            /* C2O_SET_* */
    uint32_t mode, uid, gid, flags;
    uint32_t pad;
    int64_t atime_ns, mtime_ns, btime_ns;
};
#define C2O_SET_MODE      0x01
#define C2O_SET_UID       0x02
#define C2O_SET_GID       0x04
#define C2O_SET_FLAGS     0x08
#define C2O_SET_ATIME     0x10
#define C2O_SET_MTIME     0x20
#define C2O_SET_BTIME     0x40
#define C2O_SET_ATIME_NOW 0x80    /* the time now, not atime_ns */
#define C2O_SET_MTIME_NOW 0x100
#define C2O_SET_ALL       0x1ff

/* K10: a mounted file system. */
struct c2o_statfs {
    uint64_t total_bytes, free_bytes, avail_bytes;
    uint64_t files;           /* files and directories in it */
    uint32_t block_size, name_max;
    uint32_t flags;           /* C2O_FS_* */
    uint32_t kind;            /* C2O_FSK_* */
    uint64_t dev;             /* as in c2o_statx */
    uint64_t spare[2];
};
#define C2O_FS_FOLD    1      /* case-insensitive, case-preserving names (decision 024) */
#define C2O_FS_RDONLY  2
#define C2O_FSK_RAM    1
#define C2O_FSK_DEV    2
#define C2O_FSK_C2FS   3      /* disk lane D4: C2O's own file system (docs/modules/c2fs-format.md) */
#define C2O_FSK_9P     4      /* disk lane D7: the host's folder (3 c2fs and 5 exFAT come later; decision 027) */

struct c2o_dirent {
    uint32_t type;
    uint32_t name_len;
    uint64_t size;
    char name[C2O_NAME_MAX + 1];   /* NUL-terminated (K10: up to 255 bytes) */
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
#define C2O_EBUSY   (-15) /* a mount point; K9: sigaltstack while running on the alternate stack */
#define C2O_E2BIG   (-16) /* arguments or program too big */
#define C2O_ENOSPC  (-17) /* file too big, or no memory for its data */
#define C2O_EROFS   (-18) /* the file system doesn't allow this */
#define C2O_EBADPACK (-19) /* not a well-formed pack, or its module was refused */
#define C2O_ESIG    (-20) /* not signed by a key the kernel trusts */
#define C2O_ESTALE  (-21) /* older than a pack of that name seen before */
#define C2O_EAGAIN  (-22) /* K9: futex value differed, or a limit (threads) was reached */
#define C2O_ETIMEDOUT (-23)
#define C2O_EINTR   (-24) /* a signal or a kill interrupted the wait */
#define C2O_ESRCH   (-25) /* no such process or thread */
#define C2O_EPIPE   (-26) /* a write to a pipe nobody reads */
#define C2O_EDEADLK (-27) /* a thread joining itself */
#define C2O_ELOOP   (-28) /* K10: more than C2O_SYMLOOP_MAX symbolic links, or NOFOLLOW met one */
#define C2O_EXDEV   (-29) /* K10: rename across file systems */
#define C2O_EILSEQ  (-30) /* K10: a name that isn't WTF-8 on a case-insensitive file system */
#define C2O_EMSGSIZE (-31) /* K11b: the message needs a bigger buffer or more fds */
#define C2O_EIO     (-32) /* disk lane D1: the device failed the request, or broke the protocol */
#define C2O_EACCES  (-33) /* U1: the file's owner, group and mode don't allow it */
#define C2O_EPRIV   (-34) /* U1: only its owner, or a holder of a privilege, may (an administrator could) */
/* N1: sockets */
#define C2O_EADDRINUSE    (-35) /* another socket has that port (or echo identifier) */
#define C2O_EADDRNOTAVAIL (-36) /* not an address of this machine, or not usable for that destination */
#define C2O_ENETUNREACH   (-37) /* no route there */
#define C2O_EHOSTUNREACH  (-38) /* nobody answers at that address, or a router said so */
#define C2O_ECONNREFUSED  (-39) /* the host says nothing listens on that port */
#define C2O_EDESTADDRREQ  (-40) /* no address given, and the socket isn't connected */
#define C2O_ENETDOWN      (-41) /* the interface is down */
#define C2O_ENODEV        (-42) /* no such interface */
#define C2O_ENOTSOCK      (-43) /* the fd isn't a socket */
#define C2O_EAFNOSUPPORT  (-44) /* an address family the kernel doesn't have */
#define C2O_EPROTONOSUPPORT (-45) /* a socket type or protocol the kernel doesn't have */
#define C2O_ENOTCONN      (-46) /* the socket has no peer */
#define C2O_EPROTO        (-47) /* the other side doesn't speak this protocol, or found our datagram malformed */
/* N2b: TCP. C2O_ETIMEDOUT: the other end no longer answers, the connection is
 * over (a deadline of one's own that passes is C2O_EAGAIN). C2O_EPIPE: this
 * end has finished sending, or the connection is over (no signal comes). */
#define C2O_EINPROGRESS   (-48) /* the connection is being made; wait_many says WRITE when that is decided */
#define C2O_EALREADY      (-49) /* ... since an earlier connect */
#define C2O_EISCONN       (-50) /* it is connected already */
#define C2O_ECONNRESET    (-51) /* the other end ended the connection at once (or this one did: C2O_SHUT_ABORT) */

/* The exit status of a process the kernel killed. Programs' own codes are
 * 0-255, so these can't be forged. */
#define C2O_STATUS_FAULT (-128)   /* a fault (bad access, undefined instruction...) */
#define C2O_STATUS_GATE  (-129)   /* svc with another personality's immediate */
#define C2O_STATUS_BADSYS (-130)  /* K8: a call number its personality doesn't have (personalities kill with it) */
/* K9: ended by a signal it didn't catch: -257 .. -319. */
#define C2O_STATUS_SIGNAL(sig) (-256 - (sig))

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
/* ---- U1: who a process is (decision 033, docs/modules/permissions.md) ----
 * Users are 32-bit ids: 0 the system, 1-999 its services, people from
 * 1000. Rights beyond a file's mode come from privileges, one bit each. */
#define C2O_GROUPS_MAX 32
#define C2O_PRIV_FILES_ANY 0x0001ull   /* every file, whatever its mode says */
#define C2O_PRIV_PROC_ANY  0x0002ull   /* signal, end and inspect every process */
#define C2O_PRIV_SETCRED   0x0004ull   /* start programs as someone else */
#define C2O_PRIV_PACKS     0x0008ull   /* install and remove packs (kernel modules) */
#define C2O_PRIV_MOUNT     0x0010ull   /* attach and detach file systems */
#define C2O_PRIV_RAW_DISK  0x0020ull   /* open disks and partitions as devices */
#define C2O_PRIV_DEVICES   0x0040ull   /* take over the screen and input devices */
#define C2O_PRIV_NET_ADMIN 0x0080ull
#define C2O_PRIV_USERS     0x0100ull
#define C2O_PRIV_UPDATE    0x0200ull
#define C2O_PRIV_TIME      0x0400ull   /* set the clock */
#define C2O_PRIV_POWER     0x0800ull
#define C2O_PRIV_AUDIT     0x1000ull   /* change append-only files */
#define C2O_PRIV_LOG       0x2000ull   /* read the kernel's log */
#define C2O_PRIV_URGENT    0x4000ull   /* C2O_CLASS_URGENT threads */
#define C2O_PRIV_ALL       0x7fffull
#ifndef __ASSEMBLER__
struct c2o_cred {
    uint32_t uid, gid;
    uint64_t privs;
    uint64_t session;
    uint32_t ngroups, pad;     /* pad 0 */
    uint32_t groups[C2O_GROUPS_MAX];
};
#endif

/* ---- N1: sockets (decision 034, docs/modules/net.md) ----
 * TCP, UDP and ICMP echo ("ping") over IPv4. The structures leave room for IPv6
 * (a family, 16 address bytes, a scope and a flow label), for local sockets
 * (an address is passed with its length) and for ancillary data (ctl).
 *
 * An address given to the kernel: len is exactly the family's size, unused
 * fields are 0 (else C2O_EINVAL); a family the socket doesn't speak is
 * C2O_EAFNOSUPPORT. One the kernel gives is cut to len, and its real size is
 * told. */
#define C2O_AF_LOCAL 1               /* later */
#define C2O_AF_INET  4
#define C2O_AF_INET6 6               /* later */
#define C2O_SOCK_STREAM 1            /* TCP (N2b) */
#define C2O_SOCK_DGRAM  2
#define C2O_PROTO_ICMP 1             /* DGRAM: echo requests and their replies */
#define C2O_PROTO_TCP  6             /* STREAM: the default (0) */
#define C2O_PROTO_UDP  17            /* DGRAM: the default (0) */
#define C2O_SOCK_NONBLOCK 1          /* socket: as C2O_SO_NONBLOCK */
/* DGRAM sockets still open, counted for who made them: C2O_EAGAIN past a limit. 256
 * in all, for NET_ADMIN's holders too; the last 32 only for them, and the two
 * limits below not for them. (A machine under 32 MiB has fewer, in proportion.)
 * STREAM sockets have no part in this: their limits are TCP's, by user
 * (docs/modules/net.md), and give C2O_EAGAIN, too. */
#define C2O_SOCK_PROC 64             /* by one process */
#define C2O_SOCK_USER 96             /* by one user, in all processes */
#define C2O_SOCK_BATCH 64            /* messages per send_batch or recv_batch */
#define C2O_DGRAM_MAX 65507          /* bytes in one IPv4 datagram */
#define C2O_PORT_RESERVED 1024       /* binding a port below needs C2O_PRIV_NET_ADMIN (C2O_EPRIV) */
#ifndef __ASSEMBLER__
/* INET and INET6: 32 bytes. For ICMP echo, port is the identifier in bind
 * and names, and the sequence number in messages. */
struct c2o_sockaddr {
    uint16_t family;                 /* C2O_AF_* */
    uint16_t port;                   /* a number, not network order */
    uint32_t scope;                  /* INET6: the interface of a link-local address; INET: 0 */
    uint8_t addr[16];                /* as on the wire; INET uses the first 4, the rest are 0 */
    uint32_t flow, pad;              /* INET6: flow label; else 0 */
};
/* STREAM: the messages are pieces of one stream, taken or filled in order;
 * addr is 0; done says how much of a piece went; a piece that didn't go
 * whole is the last. recv: done 0 is the other end's last word (nothing more
 * will come), full is done.
 * DGRAM: one datagram of a batch. send: buf and len are the data, addr the
 * destination (0: the peer). recv: buf and len the room; addr, if not 0,
 * is filled with who sent it. ctl and ctl_len are 0. */
struct c2o_sockmsg {
    uint64_t buf, len;
    uint64_t addr;                   /* struct c2o_sockaddr *, or 0 */
    uint32_t addr_len;               /* its size; recv: out, the address's real size */
    uint32_t flags;                  /* send: 0; recv: out, C2O_MSG_TRUNC */
    uint64_t done;                   /* out: the bytes sent, or put in buf */
    uint64_t full;                   /* recv: out, the datagram's whole length */
    uint32_t ifindex, ttl;           /* recv: out, the interface it came in on, and its TTL */
    uint64_t ctl, ctl_len;
};
/* What became of a datagram sent earlier (C2O_SO_ERROR). */
struct c2o_sockerr {
    int32_t error;                   /* C2O_E*, 0: nothing */
    uint8_t icmp_type, icmp_code;    /* the ICMP message that said so, 0 0: none did */
    uint16_t mtu;                    /* C2O_EMSGSIZE: what fits, if told */
    struct c2o_sockaddr dst;         /* where it was going */
};
#endif
/* send_batch and recv_batch stop at the first message that fails: its error
 * if it is the first, else the count of those before it. recv_batch waits
 * for the first message only and takes what else is there. Sending a datagram
 * doesn't wait: C2O_ENOMEM when the network's memory is used up. One that
 * left may still be lost without anyone saying so.
 *
 * STREAM: sending waits until all of it is taken over by the kernel (not:
 * has arrived). read and write work, too: read gives what is there, at least
 * a byte, 0 at the end. Two threads that send at once may have their text
 * mixed. Bytes that went before a signal, an error or a deadline are
 * counted, and an error is then the next call's. A send that never has to
 * wait looks at signals and its deadline after every 32 KiB.
 *
 * connect: after C2O_EINTR or C2O_EINPROGRESS the same call goes on waiting
 * (one that may not wait gives C2O_EALREADY). If it was decided meanwhile,
 * the first call after that tells: 0 or the error; then C2O_EISCONN. */
#define C2O_MSG_DONTWAIT 1           /* C2O_EAGAIN instead of waiting (connect: C2O_EINPROGRESS) */
#define C2O_MSG_TRUNC    2           /* out: the datagram was longer than the room; the rest is gone */
#define C2O_MSG_MORE     4           /* STREAM, send: more text follows at once, a short segment may wait for it */
#define C2O_MSG_PEEK     8           /* STREAM, recv: what is read stays there */
#define C2O_MSG_DEADLINE 16          /* the call's last argument is a deadline, as wait_many's: monotonic ns, 0 = only
                                      * look, ~0 = none. When it passes the call gives what DONTWAIT gives */
/* accept: C2O_SOCK_NONBLOCK (for the new socket) and C2O_MSG_DEADLINE. The
 * new socket has the listener's options but NONBLOCK, and counts for the
 * listener's user. On an error no connection is lost (C2O_EMFILE...). */
#define C2O_BACKLOG_MAX  128         /* listen: connections that may wait for accept; more is cut to this */
#define C2O_SHUT_RD    1             /* no more reading: what comes is thrown away, read gives 0 */
#define C2O_SHUT_WR    2             /* no more sending: what is queued goes, then the other end reads 0 */
#define C2O_SHUT_ABORT 4             /* alone: the connection ends now (RST), what is queued is lost; a listener stops
                                      * listening. Close alone sends the rest and ends in good order */
#define C2O_NAME_LOCAL 0             /* port 0: not bound yet */
#define C2O_NAME_PEER  1             /* C2O_ENOTCONN without one. STREAM: there is one from the moment the connection
                                      * is made (also half closed, and until its last state, TIME_WAIT, is over); none
                                      * while connecting, and none once it is over, by an error or in good order */
/* Options: a uint32_t unless said otherwise. */
#define C2O_SO_NONBLOCK  1           /* every call as with C2O_MSG_DONTWAIT */
#define C2O_SO_TTL       2           /* 1..255 (64) */
#define C2O_SO_BROADCAST 3           /* DGRAM: may send to broadcast addresses (else C2O_EACCES) */
#define C2O_SO_IFINDEX   4           /* only through this interface, also while it has no address; 0: any */
#define C2O_SO_ERROR     5           /* get only: struct c2o_sockerr, then cleared */
/* STREAM only (N2b). A listener's are its new connections', too. */
#define C2O_SO_NODELAY   6           /* 0 or 1: a short segment doesn't wait for the answer to the one before */
#define C2O_SO_KEEPALIVE 7           /* 0 or 1: ask an idle peer whether it is still there */
#define C2O_SO_KEEPIDLE  8           /* ... after so many s (7200) */
#define C2O_SO_KEEPINTVL 9           /* ... again every so many s (75) */
#define C2O_SO_KEEPCNT   10          /* ... and give up after so many questions (9), 1..255 */
#define C2O_SO_USER_TIMEOUT 11       /* ms without an answer to something sent until C2O_ETIMEDOUT (300000); 0: never */
#define C2O_SO_SNDBUF    12          /* bytes; cut to what is possible, 4064 to 1032256. It takes memory only when used */
#define C2O_SO_RCVBUF    13          /* the same; over 65535 set it before connect or listen */
#define C2O_SO_REUSEADDR 14          /* 0 or 1, reads 1: old connections never keep a port from a new listener, and two
                                      * listeners never share one, whatever this says */
#define C2O_SO_INFO      15          /* get only: struct c2o_tcpinfo, cut to len; its real size is the result */
#ifndef __ASSEMBLER__
struct c2o_tcpinfo {                 /* more may be added at the end */
    uint32_t state;                  /* C2O_TCP_* */
    int32_t error;                   /* what the next call will say; it stays */
    int32_t soft_error;              /* the last trouble on the way that didn't end it */
    uint32_t flags;                  /* C2O_TCPI_* */
    uint32_t unread, unsent, unacked;   /* bytes */
    uint32_t waiting;                /* a listener: connections for accept */
    uint32_t mss, cwnd, snd_wnd, rcv_wnd;   /* bytes */
    uint32_t rtt_us, rto_ms;
    uint32_t retries;                /* of the oldest segment without an answer */
    uint32_t mem;                    /* bytes of the kernel's memory it holds */
};
#endif
#define C2O_TCPI_SACK 1
#define C2O_TCPI_TIMESTAMPS 2
#define C2O_TCPI_ECN 4
#define C2O_TCP_CLOSED      0
#define C2O_TCP_LISTEN      1
#define C2O_TCP_SYN_SENT    2
#define C2O_TCP_SYN_RCVD    3
#define C2O_TCP_ESTABLISHED 4
#define C2O_TCP_FIN_WAIT_1  5
#define C2O_TCP_FIN_WAIT_2  6
#define C2O_TCP_CLOSE_WAIT  7
#define C2O_TCP_CLOSING     8
#define C2O_TCP_LAST_ACK    9
#define C2O_TCP_TIME_WAIT   10

/* net_config. The GET operations are for everyone; the others need
 * C2O_PRIV_NET_ADMIN (C2O_EPRIV). arg is len bytes, the structure named.
 * lo0 is interface 1 and can't be changed; net0, net1... follow. */
#define C2O_NET_IF_GET    1          /* c2o_netif: the first interface with an index >= ifindex; C2O_ENOENT: none */
#define C2O_NET_IF_SET    2          /* c2o_netif: what set says of the interface ifindex */
#define C2O_NET_ADDR_GET  3          /* c2o_netaddr: address number n of ifindex; C2O_ENOENT past the last */
#define C2O_NET_ADDR_ADD  4          /* c2o_netaddr: ifindex, addr, prefix */
#define C2O_NET_ADDR_DEL  5          /* c2o_netaddr: ifindex, addr */
#define C2O_NET_ROUTE_GET 6          /* c2o_netroute: route number n; C2O_ENOENT past the last */
#define C2O_NET_ROUTE_ADD 7          /* c2o_netroute: dst, prefix, gateway (family 0: none), ifindex, metric */
#define C2O_NET_ROUTE_DEL 8          /* c2o_netroute: dst, prefix, ifindex */
#define C2O_NET_COUNTERS  9          /* c2o_netcount[len / 32]: how many there are; as many filled as fit.
                                      * Needs NET_ADMIN: they tell what others do */
#define C2O_IF_UP       1            /* flags: switched on */
#define C2O_IF_LINK     2            /* the cable is in (read only) */
#define C2O_IF_LOOPBACK 4
#define C2O_IF_SET_UP   1            /* set: up or down, as flags' C2O_IF_UP says */
#define C2O_IF_SET_MTU  2            /* set: mtu, 68 to max_mtu */
#ifndef __ASSEMBLER__
struct c2o_netif {
    uint32_t ifindex, flags;         /* flags: C2O_IF_* */
    uint32_t mtu, max_mtu;
    uint32_t set;                    /* IF_SET: C2O_IF_SET_* */
    uint8_t mac[8];                  /* 6 bytes, 0 without C2O_PRIV_NET_ADMIN (it names the machine) */
    char name[16];                   /* "lo0", "net0" */
    char driver[16];                 /* "virtio-net" */
    uint32_t spare;
};
struct c2o_netaddr {
    uint32_t ifindex, n;
    uint32_t prefix, flags;          /* flags 0 */
    struct c2o_sockaddr addr;        /* port 0 */
};
struct c2o_netroute {
    uint32_t n, ifindex;
    uint32_t prefix, metric;         /* the lower metric is preferred */
    uint32_t flags, pad;             /* C2O_ROUTE_CONNECTED (read only), else 0 */
    struct c2o_sockaddr dst, gateway;
};
struct c2o_netcount {
    char name[24];                   /* "udp_rx", "net0.rx_bad"; names may be added */
    uint64_t value;
};
#endif
#define C2O_ROUTE_CONNECTED 1        /* it belongs to an address and goes with it */

/* ---- G5: device control (decision 025, docs/modules/devices.md) ----
 * devctl(fd, op, arg, len) on a device file: arg points at exactly len
 * bytes (the op's structure; FLUSH: the header and count rectangles). A
 * wrong len is C2O_EINVAL, an op the device doesn't have C2O_ENOSYS, a
 * file that isn't a device C2O_EINVAL. /dev/display0 and /dev/input/N are
 * exclusive and opened for reading and writing (a read-only open is
 * C2O_EINVAL): while one open file on them exists (in any process,
 * through any fd or dup), every other open is C2O_EBUSY. Closing the last fd
 * (also at exit or a kill) gives the device back: the text console
 * returns to the screen and keys type into it again. */
#define C2O_DEVCTL_DISPLAY_INFO   0x0101  /* out: struct c2o_display_info; 0 */
#define C2O_DEVCTL_DISPLAY_MAP    0x0102  /* out: struct c2o_display_map; the new fd */
#define C2O_DEVCTL_DISPLAY_FLUSH  0x0103  /* in: struct c2o_display_flush + rects; 0 */
#define C2O_DEVCTL_DISPLAY_WAIT   0x0104  /* out: struct c2o_display_wait; 0 */
#define C2O_DEVCTL_DISPLAY_TEST_PANIC 0x01ff /* only when booted with c2o.g5=panic (a test): panics */
#define C2O_DEVCTL_INPUT_INFO     0x0201  /* out: struct c2o_input_info; 0 */
#define C2O_DEVCTL_INPUT_SET_FLAGS 0x0202 /* in: uint32_t flags (C2O_INPUT_NONBLOCK); 0 */
/* Disk lane D1 (decision 027): block devices /dev/vdN. Reads and writes
 * take whole blocks (offset and length multiples of block_size, else
 * C2O_EINVAL); reads stop at the end, a write starting there is
 * C2O_ENOSPC, writes on a read-only device C2O_EROFS, a failed request
 * C2O_EIO. A completed write is durable only after BLK_FLUSH. */
#define C2O_DEVCTL_BLK_INFO       0x0301  /* out: struct c2o_blk_info; 0 */
#define C2O_DEVCTL_BLK_FLUSH      0x0302  /* no argument (len 0); 0 once earlier writes are durable */

/* The console (/dev/console, a shell's fd 0): which program is in front.
 * Ctrl-C sends C2O_SIGINT to it and to every process it started (and they
 * started, also when one in between has ended). pid is the caller or one of its descendants, or 0 for none
 * (Ctrl-C then only clears the line being typed); C2O_ESRCH for any other.
 * While a program that is neither the caller nor started by it is in front,
 * C2O_EBUSY. When the program in front ends, none is. The fd has to be open for
 * reading (else C2O_EBADF): a program that may only print has no say in it. */
#define C2O_DEVCTL_TTY_FOREGROUND 0x0401  /* in: int32_t pid; 0 */

#define C2O_DISPLAY_XRGB8888 1     /* 32-bit words 0x00RRGGBB (bytes B, G, R, X) */
#define C2O_DISPLAY_FLUSH_MAX 64   /* rectangles per flush */
#define C2O_DISPLAY_HZ 60          /* the WAIT pacing clock (no vblank exists: decision 025) */

#ifndef __ASSEMBLER__
/* The display's mode. generation changes with every mode change (a host
 * resize): a buffer mapped at an older generation can't be flushed
 * (C2O_ESTALE); ask again and map a new one. */
struct c2o_display_info {
    uint32_t width, height;       /* pixels */
    uint32_t format;              /* C2O_DISPLAY_XRGB8888 */
    uint32_t generation;
    uint32_t pref_width, pref_height;   /* what the host prefers, 0 if unknown */
    char name[16];                /* the driver: "virtio-gpu", "ramfb" */
};
/* MAP: a buffer for the current mode, kernel-owned shared memory; fd is
 * a new fd on it (read and write) to mmap with C2O_MAP_SHARED. Mapping
 * again in the same generation gives another fd on the same buffer. */
struct c2o_display_map {
    int32_t fd;
    uint32_t generation;
    uint32_t width, height, stride;     /* stride: bytes per row */
    uint32_t reserved;
    uint64_t bytes;                     /* the object's size (whole pages) */
};
struct c2o_rect { uint32_t x, y, w, h; };
/* FLUSH: this header, then count struct c2o_rect right after it (len =
 * 8 + 16 * count). Copies the rectangles (buffer pixels; clipped to the
 * buffer and the mode) from the buffer to the screen and shows them;
 * count 0 = all of it. Returns once the device has the pixels. */
struct c2o_display_flush {
    uint32_t generation;          /* the buffer's (C2O_ESTALE if the mode changed since) */
    uint32_t count;               /* 0..C2O_DISPLAY_FLUSH_MAX */
};
/* WAIT: sleep until the next tick of a 60 Hz frame clock (from the
 * monotonic counter, as fine as the scheduler's timer allows); frame is
 * its number since boot, generation the display's now (a program that
 * only paces still learns of a mode change). C2O_EINTR if a signal or a
 * kill came. */
struct c2o_display_wait {
    uint64_t frame;
    uint64_t time_ns;
    uint32_t generation;
    uint32_t reserved;
};

/* An input event as read() from /dev/input/N: whole events only (len
 * below 24 is C2O_EINVAL); a read blocks for the first one unless the
 * file is non-blocking (then 0 when none is queued). Codes are the
 * virtio-input (evdev) key and axis numbers; absolute axes 0..65535. */
struct c2o_input_event {
    uint64_t time_ns;             /* monotonic */
    uint16_t device;              /* N */
    uint16_t type;                /* C2O_INPUT_SYNC, _KEY, _REL, _ABS */
    uint16_t code;
    uint16_t flags;               /* C2O_INPUT_F_DROPPED on a SYNC: events were lost before it */
    int32_t value;                /* key: 0 up, 1 down, 2 repeat; rel: delta; abs: 0..65535 */
    uint32_t reserved;
};
#endif
#define C2O_INPUT_SYNC 0
#define C2O_INPUT_KEY  1
#define C2O_INPUT_REL  2
#define C2O_INPUT_ABS  3
#define C2O_INPUT_F_DROPPED 1
#define C2O_INPUT_ABS_MAX 65535
#define C2O_INPUT_KEYBOARD 1u      /* kinds */
#define C2O_INPUT_MOUSE    2u      /* relative pointer */
#define C2O_INPUT_TABLET   4u      /* absolute pointer */
#define C2O_INPUT_NONBLOCK 1u      /* SET_FLAGS */
#define C2O_INPUT_LED_NUM    1u    /* leds */
#define C2O_INPUT_LED_CAPS   2u
#define C2O_INPUT_LED_SCROLL 4u
#ifndef __ASSEMBLER__
struct c2o_blk_info {
    uint64_t bytes;               /* the device's size */
    uint32_t block_size;          /* reads and writes are whole blocks */
    uint32_t max_io;              /* bytes the driver sends in one request */
    uint32_t flags;               /* C2O_BLK_* */
    uint32_t index;               /* N in /dev/vdN */
    char name[16];                /* "virtio-blk" */
    /* D2: a GPT partition (/dev/vdNpM): its slot M, its first sector on the
     * whole disk, its type GUID as stored; all 0 for a whole disk. */
    uint32_t part;
    uint32_t pad;
    uint64_t start;
    uint8_t type[16];
};
#define C2O_BLK_RDONLY    1
#define C2O_BLK_WRITEBACK 2       /* writes sit in a cache until BLK_FLUSH */
struct c2o_input_info {
    char name[64];
    uint32_t kinds;               /* C2O_INPUT_KEYBOARD | _MOUSE | _TABLET */
    uint16_t bus, vendor, product, version;
    uint32_t flags;               /* the SET_FLAGS bits in force */
    uint32_t leds;                /* the lock keys' lights now, C2O_INPUT_LED_*: one state for all keyboards */
};
#endif

#endif
