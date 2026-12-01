# EXTERNAL notes: Darwin / macOS arm64 syscall and process ABI

Read date: 2026-12-01. Scope: facts for a C2O "Darwin personality".
Clean-room: numbers and conventions only, written as tables/facts. No code bodies copied.

## Method and caveats (read first)

- The raw GitHub download of `apple-oss-distributions/xnu` failed in this sandbox (curl exit 35, then WebFetch "ECONNRESET" on raw.githubusercontent.com). Syscall and errno data came from WebFetch of the github.com `blob/main/...` page. WebFetch returns a model-written reading of the file, not the bytes. Treat every number as "matches the file as read by a summariser, re-check against the raw file before coding against it".
- One fetch of `osfmk/kern/syscall_sw.c` returned HTTP 503. The Mach trap numbers below come from `osfmk/mach/syscall_sw.h` instead.
- WebSearch surfaced no 2024-2026 change notes for the arm64 syscall ABI. Anything about recent changes is *unverified*.
- Mirrors used: opensource.apple.com (older xnu snapshots, dyld sources), go.googlesource.com (Go runtime `sys_darwin_arm64.s`), theiphonewiki, hacktricks, developer.apple.com forums.

Sources (all read 2026-12-01):
- S1 https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/syscalls.master (WebFetch, two passes)
- S2 https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/syscall_sw.h (WebFetch)
- S3 https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/errno.h (WebFetch)
- S4 https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/arm/cpu_capabilities.h (WebFetch)
- S5 https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/_types/_ucontext64.h (WebFetch)
- S6 https://go.googlesource.com/go/+/refs/heads/dev.boringcrypto.go1.10/src/runtime/sys_darwin_arm64.s (WebSearch hit; Go runtime, behaviour of svc #0x80 and carry)
- S7 https://opensource.apple.com/source/xnu/xnu-4570.31.3/bsd/dev/arm/systemcalls.c.auto.html (WebSearch hit, old xnu; carry flag on error)
- S8 https://theiphonewiki.com/wiki/Kernel_Syscalls (WebSearch hit, not fetched)
- S9 https://yuraiz.github.io/dyld/ "How thread locals work on macOS" (WebSearch hit, summary only)
- S10 https://opensource.apple.com/source/dyld/dyld-852.2/src/dyldStartup.s.auto.html (WebSearch hit, not read)
- S11 https://developer.apple.com/forums/thread/811043 "Initial stack construction" (WebSearch hit, summary only)
- S12 https://book.hacktricks.xyz/macos-hardening/macos-security-and-privilege-escalation/macos-proces-abuse/macos-library-injection/macos-dyld-process (WebSearch hit, summary only)
- S13 https://opensource.apple.com/source/xnu/xnu-792.12.6/bsd/sys/errno.h.auto.html (WebSearch hit, old 2006 errno.h)

---

## 1. Entry into the kernel (arm64 macOS user code)

| Fact | Status | Source |
|---|---|---|
| Unix (BSD) syscalls: `svc #0x80`, number in x16 (IP0). Linux uses x8 instead. | Confirmed by several sources (Go runtime, theiphonewiki wrapper example) | S6, S8 |
| On success the Go runtime branches on carry clear and uses x0 as the result. On error (carry set) it negates x0 to get the errno. | Confirmed in Go runtime source as an implementation pattern | S6 |
| XNU's arm syscall return path sets the carry bit (PSR_CF) in the saved CPSR to signal an error. The return value / errno goes in x0. | Seen in an old xnu-4570 source (WebSearch summary). Exact current code *unverified* for arm64 | S7 |
| How libsystem_kernel's `cerror` path stores errno (`__error()`): not found in any fetched source. | *unverified* | - |
| Args in x0-x7. Whether >8 args go on the stack for BSD calls: not confirmed. Mach messages go through a buffer, so most calls fit in registers. | *unverified* (args beyond x7) | - |
| Second return value in x1 for some calls (e.g. `fork`, `pipe`): common BSD/Darwin convention, not confirmed in the fetched text. | *unverified* | - |
| Does XNU check the svc immediate? The Go and libsystem wrappers always use `#0x80`. Whether `svc #0` also works is not stated in any source. My recollection is that the immediate selects the class (0x80 unix, 0x81 Mach, 0x82 machdep) in the synchronous exception handler, which would mean `svc #0` is not valid. | *unverified* (do not rely on it) | - |
| Mach traps: negative x16. Table in section 3. | Confirmed by S2 | S2 |
| Machine-dependent (platform) calls: x16 = 0x80000000 base, e.g. thread_set_tsd_base. The number is not in S1 or S2. | *unverified* | - |
| 2024-2026 changes to the arm64 syscall ABI: none found. | *unverified* (no evidence either way) | - |

## 2. BSD syscall numbers (x16, unix class)

All numbers and argument lists below come from S1 (syscalls.master) as read via WebFetch on two passes, unless marked. Names as written in the file. "nosys" = unused slot. `*` = only built with a named config option.

| # | Name | Argument list (as in file) | Note |
|---|---|---|---|
| 1 | exit | (int rval) | |
| 2 | fork | (void) | |
| 3 | read | (int fd, user_addr_t cbuf, user_size_t nbyte) | |
| 4 | write | (int fd, user_addr_t cbuf, user_size_t nbyte) | |
| 5 | open | (user_addr_t path, int flags, int mode) | |
| 6 | close (sys_close) | (int fd) | |
| 7 | wait4 | (int pid, user_addr_t status, int options, user_addr_t rusage) | S1 pass 2 |
| 9 | link | (user_addr_t path, user_addr_t link) | S1 pass 2 |
| 10 | unlink | (user_addr_t path) | S1 pass 2 |
| 12 | chdir (sys_chdir) | (user_addr_t path) | S1 pass 2 |
| 13 | fchdir (sys_fchdir) | (int fd) | S1 pass 2 |
| 14 | mknod | (user_addr_t path, int mode, int dev) | |
| 15 | chmod | (user_addr_t path, int mode) | |
| 16 | chown | (user_addr_t path, int uid, int gid) | Matches the theiphonewiki chown example in S8 |
| 20 | getpid | (void) | S1 pass 1 |
| 24 | getuid | (void) | |
| 25 | geteuid | (void) | |
| 27* | recvmsg | (int s, struct msghdr *msg, int flags) | socket |
| 28* | sendmsg | (int s, caddr_t msg, int flags) | socket |
| 29* | recvfrom | (int s, void *buf, size_t len, int flags, struct sockaddr *from, int *fromlenaddr) | socket |
| 30* | accept | (int s, caddr_t name, socklen_t *anamelen) | socket |
| 33 | access | (user_addr_t path, int flags) | |
| 36 | sync | (void) | |
| 37 | kill | (int pid, int signum, int posix) | |
| 39 | getppid | (void) | |
| 41 | dup | (u_int fd) | |
| 42 | pipe | (void) | returns two fds |
| 43 | getegid | (void) | |
| 46 | sigaction | (int signum, struct __sigaction *nsa, struct sigaction *osa) | |
| 47 | getgid | (void) | |
| 48 | sigprocmask | (int how, user_addr_t mask, user_addr_t omask) | |
| 52 | sigpending | (struct sigvec *osv) | old-style |
| 54 | ioctl | (int fd, u_long com, caddr_t data) | |
| 58 | readlink | (char *path, char *buf, int count) | |
| 59 | execve | (char *fname, char **argp, char **envp) | |
| 60 | umask | (int newmask) | S1 pass 2 |
| 61 | chroot | (user_addr_t path) | S1 pass 2 |
| 66* | vfork | (void) | |
| 73 | munmap | (caddr_ut addr, size_ut len) | |
| 74 | mprotect | (caddr_ut addr, size_ut len, int prot) | |
| 75 | madvise | (caddr_ut addr, size_ut len, int behav) | |
| 78 | mincore | (caddr_ut addr, size_ut len, user_addr_t vec) | |
| 92 | fcntl (sys_fcntl) | (int fd, int cmd, long arg) | |
| 93 | select | (int nd, u_int32_t *in, u_int32_t *ou, u_int32_t *ex, struct timeval *tv) | |
| 95 | fsync | (int fd) | S1 pass 2 |
| 97* | socket | (int domain, int type, int protocol) | |
| 98* | connect | (int s, caddr_t name, socklen_t namelen) | |
| 111 | sigsuspend | (sigset_t mask) | S1 pass 2 |
| 116 | gettimeofday | (struct timeval *tp, struct timezone *tzp, uint64_t *mach_absolute_time) | |
| 117 | getrusage | (int who, struct rusage *rusage) | S1 pass 2 |
| 120 | readv | (int fd, struct iovec *iovp, u_int iovcnt) | S1 pass 2 |
| 121 | writev | (int fd, struct iovec *iovp, u_int iovcnt) | |
| 128 | rename | (char *from, char *to) | S1 pass 2 |
| 136 | mkdir | (user_addr_t path, int mode) | |
| 137 | rmdir | (char *path) | |
| 138 | utimes | (char *path, struct timeval *tptr) | |
| 139 | futimes | (int fd, struct timeval *tptr) | |
| 153 | pread | (int fd, user_addr_t buf, user_size_t nbyte, off_t offset) | |
| 154 | pwrite | (int fd, user_addr_t buf, user_size_t nbyte, off_t offset) | |
| 165 | quotactl | (const char *path, int cmd, int uid, caddr_t arg) | |
| 181 | setgid | (gid_t gid) | |
| 184 | sigreturn | (struct ucontext *uctx, int infostyle, user_addr_t token) | see section 8 |
| 194 | getrlimit | (u_int which, struct rlimit *rlp) | 144 is a nosys slot |
| 195 | setrlimit | (u_int which, struct rlimit *rlp) | S1 pass 2 |
| 197 | mmap | (caddr_ut addr, size_ut len, int prot, int flags, int fd, off_t pos) | |
| 199 | lseek | (int fd, off_t offset, int whence) | |
| 202 | sysctl (__sysctl) | (int *name, u_int namelen, void *old, size_t *oldlenp, void *new, size_t newlen) | |
| 220 | getattrlist | (const char *path, struct attrlist *alist, void *attributeBuffer, size_t bufferSize, u_long options) | S1 pass 2 |
| 230 | poll | (struct pollfd *fds, u_int nfds, int timeout) | S1 pass 2 |
| 234 | getxattr | (user_addr_t path, user_addr_t attrname, user_addr_t value, size_t size, uint32_t position, int options) | |
| 244 | posix_spawn | (pid_t *pid, const char *path, const struct _posix_spawn_args_desc *adesc, char **argv, char **envp) | |
| 274 | sysctlbyname (sys_sysctlbyname) | (const char *name, size_t namelen, void *old, size_t *oldlenp, void *new, size_t newlen) | |
| 294 | shared_region_check_np | (uint64_t *start_address) | |
| 296 | vm_pressure_monitor | (int wait_for_pressure, int nsecs_monitored, uint32_t *pages_reclaimed) | |
| 301 | psynch_mutexwait | (user_addr_t mutex, uint32_t mgen, uint32_t ugen, uint64_t tid, uint32_t flags) | [if PSYNCH]. S1 pass 2 |
| 302 | psynch_mutexdrop | (user_addr_t mutex, uint32_t mgen, uint32_t ugen, uint64_t tid, uint32_t flags) | [if PSYNCH]. S1 pass 2 |
| 305 | psynch_cvwait | (user_addr_t cv, uint64_t cvlsgen, uint32_t cvugen, user_addr_t mutex, uint64_t mugen, uint32_t flags, int64_t sec, uint32_t nsec) | [if PSYNCH] |
| 310 | getsid | (pid_t pid) | S1 pass 2 |
| 322 | iopolicysys | (int cmd, void *arg) | S1 pass 2 |
| 327 | issetugid | (void) | S1 pass 2 |
| 328 | __pthread_kill | (int thread_port, int sig) | S1 pass 2 |
| 329 | __pthread_sigmask | (int how, user_addr_t set, user_addr_t oset) | S1 pass 2 |
| 330 | __sigwait | (user_addr_t set, user_addr_t sig) | S1 pass 2 |
| 331 | __disable_threadsignal | (int value) | S1 pass 2 |
| 334 | __semwait_signal | (int cond_sem, int mutex_sem, int timeout, int relative, int64_t tv_sec, int32_t tv_nsec) | S1 pass 2 |
| 336 | proc_info | (int32_t callnum, int32_t pid, uint32_t flavor, uint64_t arg, user_addr_t buffer, int32_t buffersize) | S1 pass 2 |
| 338 | stat64 | (user_addr_t path, user_addr_t ub) | |
| 339 | fstat64 (sys_fstat64) | (int fd, user_addr_t ub) | |
| 340 | lstat64 | (user_addr_t path, user_addr_t ub) | |
| 341 | stat64_extended | (user_addr_t path, user_addr_t ub, user_addr_t xsecurity, user_addr_t xsecurity_size) | S1 pass 2 |
| 344 | getdirentries64 | (int fd, void *buf, user_size_t bufsize, off_t *position) | |
| 345 | statfs64 | (char *path, struct statfs64 *buf) | S1 pass 2 |
| 346 | fstatfs64 | (int fd, struct statfs64 *buf) | S1 pass 2 |
| 347 | getfsstat64 | (user_addr_t buf, int bufsize, int flags) | S1 pass 2 |
| 350 | audit | (void *record, int length) | S1 pass 2 |
| 360 | bsdthread_create | (user_addr_t func, user_addr_t func_arg, user_addr_t stack, user_addr_t pthread, uint32_t flags) | |
| 361 | bsdthread_terminate | (user_addr_t stackaddr, size_t freesize, uint32_t port, user_addr_t sema_or_ulock) | S1 pass 2 |
| 362 | kqueue | (void) | S1 pass 2 |
| 363 | kevent | (int fd, const struct kevent *changelist, int nchanges, struct kevent *eventlist, int nevents, const struct timespec *timeout) | |
| 366 | bsdthread_register | (user_addr_t threadstart, user_addr_t wqthread, uint32_t flags, user_addr_t stack_addr_hint, user_addr_t targetconc_ptr, uint32_t dispatchqueue_offset, uint32_t tsd_offset) | S1 pass 2 |
| 367 | workq_open | (void) | S1 pass 2 |
| 368 | workq_kernreturn | (int options, user_addr_t item, int affinity, int prio) | S1 pass 2 |
| 369 | kevent64 | (int fd, const struct kevent64_s *changelist, int nchanges, struct kevent64_s *eventlist, int nevents, unsigned int flags, const struct timespec *timeout) | |
| 372 | thread_selfid | (void) | |
| 374 | kevent_qos | (int fd, const struct kevent_qos_s *changelist, int nchanges, struct kevent_qos_s *eventlist, int nevents, void *data_out, size_t *data_available, unsigned int flags) | S1 pass 2 |
| 375 | kevent_id | (uint64_t id, ... ) | S1 pass 2 |
| 380 | __mac_execve | (char *fname, char **argp, char **envp, struct mac *mac_p) | S1 pass 2 |
| 381 | __mac_syscall | (char *policy, int call, user_addr_t arg) | [if CONFIG_MACF]. S1 pass 2 |
| 394 | pselect | (int nd, u_int32_t *in, u_int32_t *ou, u_int32_t *ex, const struct timespec *ts, const struct sigset_t *mask) | S1 pass 2 |
| 396-423 | *_nocancel variants (read, write, open, close, wait4, select, fsync, readv, writev, pread, pwrite, poll, __semwait_signal ...) | same args as the base call | S1 pass 2. Libsystem uses these for cancellation points |
| 427 | fsgetpath | (user_addr_t buf, size_t bufsize, user_addr_t fsid, uint64_t objid) | |
| 441 | guarded_open_np | (user_addr_t path, const guardid_t *guard, u_int guardflags, int flags, int mode) | |
| 463 | openat | (int fd, user_addr_t path, int flags, int mode) | |
| 464 | openat_nocancel | (int fd, user_addr_t path, int flags, int mode) | S1 pass 2 |
| 465 | renameat | (int fromfd, char *from, int tofd, char *to) | |
| 466 | faccessat | (int fd, user_addr_t path, int amode, int flag) | S1 pass 2 |
| 467 | fchmodat | (int fd, user_addr_t path, int mode, int flag) | S1 pass 2 |
| 468 | fchownat | (int fd, user_addr_t path, uid_t uid, gid_t gid, int flag) | S1 pass 2 |
| 469 | fstatat | (int fd, user_addr_t path, user_addr_t ub, int flag) | S1 pass 2 |
| 470 | fstatat64 | (int fd, user_addr_t path, user_addr_t ub, int flag) | from S1 pass 1. Pass 2 listed 469 as fstatat, not 470; check raw file |
| 471 | linkat | (int fd1, user_addr_t path, int fd2, user_addr_t link, int flag) | S1 pass 2 |
| 472 | unlinkat | (int fd, user_addr_t path, int flag) | |
| 473 | readlinkat | (int fd, user_addr_t path, user_addr_t buf, size_t bufsize) | S1 pass 2 |
| 474 | symlinkat | (user_addr_t *path1, int fd, user_addr_t path2) | S1 pass 2 |
| 475 | mkdirat | (int fd, user_addr_t path, int mode) | S1 pass 2 |
| 476 | getattrlistat | (int fd, const char *path, struct attrlist *alist, void *attributeBuffer, size_t bufferSize, u_long options) | S1 pass 2 |
| 478 | bsdthread_ctl | (user_addr_t cmd, user_addr_t arg1, user_addr_t arg2, user_addr_t arg3) | S1 pass 2 |
| 480 | recvmsg_x | (int s, struct msghdr_x *msgp, u_int cnt, int flags) | * socket |
| 481 | sendmsg_x | (int s, struct msghdr_x *msgp, u_int cnt, int flags) | * socket |
| 482 | thread_selfusage | (void) | S1 pass 2 |
| 488 | renameatx_np | (int fromfd, char *from, int tofd, char *to, u_int flags) | S1 pass 2 |
| 490 | netagent_trigger | ... | * |
| 491 | stack_snapshot_with_config | ... | S1 pass 2 |
| 496 | mach_eventlink_signal | (mach_port_name_t eventlink_port, uint64_t signal_count) | |
| 500 | getentropy | (void *buffer, size_t size) | |
| 515 | ulock_wait (sys_ulock_wait) | (uint32_t operation, void *addr, uint64_t value, uint32_t timeout) | S1 pass 2 |
| 516 | ulock_wake (sys_ulock_wake) | (uint32_t operation, void *addr, uint64_t wake_value) | S1 pass 2 |
| 518 | fs_snapshot | (uint32_t op, int dirfd, user_addr_t name1, user_addr_t name2, user_addr_t data, uint32_t flags) | |
| 520 | terminate_with_payload | (int pid, uint32_t reason_namespace, uint64_t reason_code, void *payload, uint32_t payload_size, const char *reason_string, uint64_t reason_flags) | |
| 521 | abort_with_payload | (uint32_t reason_namespace, uint64_t reason_code, void *payload, uint32_t payload_size, const char *reason_string, uint64_t reason_flags) | |
| 526 | fmount | (const char *type, int fd, int flags, void *data) | |
| 527 | ntp_adjtime | (struct timex *tp) | |
| 528 | ntp_gettime | (struct ntptimeval *ntvp) | S1 pass 2 |
| 530 | kqueue_workloop_ctl | (user_addr_t cmd, uint64_t options, user_addr_t addr, size_t sz) | S1 pass 2 |

Mapped by name only, numbers not in any fetched text (*unverified*): shared_region_map_and_slide (old, 438 is nosys in S1), mach_msg-free BSD calls like sigaltstack, setitimer (83 confirmed in S1 pass 2), getitimer (86 confirmed), sigsuspend (111 confirmed), getpgrp (81), setpgid (not fetched).

Notes on the table:
- `sigaltstack`: not seen in any fetched list, number *unverified*.
- `fork` returns a second value in x1 on arm64 (BSD convention), *unverified* in these sources.
- Numbers 144, 148, 162, 166, 172, 181 etc. are nosys/old slots. Do not map those.
- Numbers 300s-500s are current; numbers below 100 are mostly stable from 1990s BSD.

## 3. Mach traps (negative x16)

From S2 (osfmk/mach/syscall_sw.h), read via WebFetch.

| Trap name | Number |
|---|---|
| _kernelrpc_mach_vm_allocate_trap | -10 |
| _kernelrpc_mach_vm_purgable_control_trap | -11 |
| _kernelrpc_mach_vm_deallocate_trap | -12 |
| task_dyld_process_info_notify_get | -13 |
| _kernelrpc_mach_vm_protect_trap | -14 |
| _kernelrpc_mach_vm_map_trap | -15 |
| _kernelrpc_mach_port_allocate_trap | -16 |
| _kernelrpc_mach_port_deallocate_trap | -18 |
| _kernelrpc_mach_port_mod_refs_trap | -19 |
| _kernelrpc_mach_port_move_member_trap | -20 |
| _kernelrpc_mach_port_insert_right_trap | -21 |
| _kernelrpc_mach_port_insert_member_trap | -22 |
| _kernelrpc_mach_port_extract_member_trap | -23 |
| _kernelrpc_mach_port_construct_trap | -24 |
| _kernelrpc_mach_port_destruct_trap | -25 |
| mach_reply_port | -26 |
| thread_self_trap | -27 |
| task_self_trap | -28 |
| host_self_trap | -29 |
| mach_msg_trap | -31 |
| mach_msg_overwrite_trap | -32 |
| semaphore_signal_trap | -33 |
| semaphore_signal_all_trap | -34 |
| semaphore_signal_thread_trap | -35 |
| semaphore_wait_trap | -36 |
| semaphore_wait_signal_trap | -37 |
| semaphore_timedwait_trap | -38 |
| semaphore_timedwait_signal_trap | -39 |
| _kernelrpc_mach_port_get_attributes_trap | -40 |
| _kernelrpc_mach_port_guard_trap | -41 |
| _kernelrpc_mach_port_unguard_trap | -42 |
| mach_generate_activity_id | -43 |
| task_name_for_pid | -44 |
| task_for_pid | -45 |
| pid_for_task | -46 |
| mach_msg2_trap | -47 |
| macx_swapon | -48 |
| macx_swapoff | -49 |
| thread_get_special_reply_port | -50 |
| macx_triggers | -51 |
| macx_backing_store_suspend | -52 |
| macx_backing_store_recovery | -53 |
| swtch_pri | -59 |
| swtch | -60 |
| syscall_thread_switch | -61 |
| clock_sleep_trap | -62 |
| mach_vm_reclaim_update_kernel_accounting_trap | -63 |
| host_create_mach_voucher_trap | -70 |
| mach_voucher_extract_attr_recipe_trap | -72 |
| _kernelrpc_mach_port_type_trap | -76 |
| _kernelrpc_mach_port_request_notification_trap | -77 |
| _exclaves_ctl_trap | -88 |
| mach_timebase_info_trap | -89 |
| mach_wait_until | -90 (file name has no `_trap` suffix) |
| mk_timer_create | -91 |
| mk_timer_destroy | -92 |
| mk_timer_arm | -93 |
| mk_timer_cancel | -94 |
| mk_timer_arm_leeway | -95 |
| debug_control_port_for_pid | -96 |

Not present in S2 (so the names the brief asked about do not exist under those names):
- `_kernelrpc_mach_port_mod_refs`, `insert_right`, `insert_member`, `extract_member`, `construct`, `destruct`, `guard`, `unguard`: the real names carry the `_kernelrpc_` prefix and the `_trap` suffix (table above).
- `mach_wait_until_trap`: real name `mach_wait_until`.
- `iokit_user_client_trap`: not in S2. Not located (*unverified*).
- `thread_set_tsd_base`: not in S2. Not located (*unverified*).
- `semaphore_*` trap names: present as above.

## 4. Errno values (1-106)

From S3 (bsd/sys/errno.h), WebFetch. Cross-check: EAGAIN=35 and ENOTSUP=45 agree with S13 (old header, generated mirror) and with the nc crate generated darwin errno file (search summary). EDEADLK=11 agrees with S13.

| # | Name | # | Name |
|---|---|---|---|
| 1 | EPERM | 54 | ECONNRESET |
| 2 | ENOENT | 55 | ENOBUFS |
| 3 | ESRCH | 56 | EISCONN |
| 4 | EINTR | 57 | ENOTCONN |
| 5 | EIO | 58 | ESHUTDOWN |
| 6 | ENXIO | 59 | ETOOMANYREFS |
| 7 | E2BIG | 60 | ETIMEDOUT |
| 8 | ENOEXEC | 61 | ECONNREFUSED |
| 9 | EBADF | 62 | ELOOP |
| 10 | ECHILD | 63 | ENAMETOOLONG |
| 11 | EDEADLK | 64 | EHOSTDOWN |
| 12 | ENOMEM | 65 | EHOSTUNREACH |
| 13 | EACCES | 66 | ENOTEMPTY |
| 14 | EFAULT | 67 | EPROCLIM |
| 15 | ENOTBLK | 68 | EUSERS |
| 16 | EBUSY | 69 | EDQUOT |
| 17 | EEXIST | 70 | ESTALE |
| 18 | EXDEV | 71 | EREMOTE |
| 19 | ENODEV | 72 | EBADRPC |
| 20 | ENOTDIR | 73 | ERPCMISMATCH |
| 21 | EISDIR | 74 | EPROGUNAVAIL |
| 22 | EINVAL | 75 | EPROGMISMATCH |
| 23 | ENFILE | 76 | EPROCUNAVAIL |
| 24 | EMFILE | 77 | ENOLCK |
| 25 | ENOTTY | 78 | ENOSYS |
| 26 | ETXTBSY | 79 | EFTYPE |
| 27 | EFBIG | 80 | EAUTH |
| 28 | ENOSPC | 81 | ENEEDAUTH |
| 29 | ESPIPE | 82 | EPWROFF |
| 30 | EROFS | 83 | EDEVERR |
| 31 | EMLINK | 84 | EOVERFLOW |
| 32 | EPIPE | 85 | EBADEXEC |
| 33 | EDOM | 86 | EBADARCH |
| 34 | ERANGE | 87 | ESHLIBVERS |
| 35 | EAGAIN (= EWOULDBLOCK) | 88 | EBADMACHO |
| 36 | EINPROGRESS | 89 | ECANCELED |
| 37 | EALREADY | 90 | EIDRM |
| 38 | ENOTSOCK | 91 | ENOMSG |
| 39 | EDESTADDRREQ | 92 | EILSEQ |
| 40 | EMSGSIZE | 93 | ENOATTR |
| 41 | EPROTOTYPE | 94 | EBADMSG |
| 42 | ENOPROTOOPT | 95 | EMULTIHOP |
| 43 | EPROTONOSUPPORT | 96 | ENODATA |
| 44 | ESOCKTNOSUPPORT | 97 | ENOLINK |
| 45 | ENOTSUP | 98 | ENOSR |
| 46 | EPFNOSUPPORT | 99 | ENOSTR |
| 47 | EAFNOSUPPORT | 100 | EPROTO |
| 48 | EADDRINUSE | 101 | ETIME |
| 49 | EADDRNOTAVAIL | 102 | EOPNOTSUPP |
| 50 | ENETDOWN | 103 | ENOPOLICY |
| 51 | ENETUNREACH | 104 | ENOTRECOVERABLE |
| 52 | ENETRESET | 105 | EOWNERDEAD |
| 53 | ECONNABORTED | 106 | EQFULL |

Differences from Linux that matter for a personality (Linux value in brackets):
- EAGAIN = 35 (Linux 11). EWOULDBLOCK is the same value.
- EDEADLK = 11 (Linux 35).
- ENOTSUP = 45 (Linux 95). EOPNOTSUPP = 102 (Linux 95). Darwin has two distinct values, Linux has one.
- ENOSYS = 78 (Linux 38).
- ENAMETOOLONG = 63 (Linux 36). ENOTEMPTY = 66 (Linux 39). ELOOP = 62 (Linux 40).
- EINPROGRESS = 36 (Linux 115). EALREADY = 37 (Linux 114). ENOTSOCK = 38 (Linux 88).
- ETIMEDOUT = 60 (Linux 110). ECONNREFUSED = 61 (Linux 111). ECONNRESET = 54 (Linux 104).
- EOVERFLOW = 84 (Linux 75). EILSEQ = 92 (Linux 84). ECANCELED = 89 (Linux 125). EIDRM = 90 (Linux 43).
- ENODATA = 96 (Linux 61). ENOLCK = 77 (Linux 37). EDQUOT = 69 (Linux 122). ESTALE = 70 (Linux 116).
- Values 1-10, 12-34 and 39-41 match Linux (e.g. EPERM 1, EINTR 4, EINVAL 22, EPIPE 32).
- Linux's values 11, 35, 38, 40, 36 differ as above. The table above is the source of truth. Re-check against the raw file.

## 5. Process start: dyld vs static (LC_UNIXTHREAD)

Status: mostly *unverified*. Sources found were summaries of dyld and HackTricks, not the kernel source for `exec_mach_imgact`.

- Kernel side: the exec path builds an `executable_path=` string in the image-parameter area (S-WebSearch hit to xnu-7195.81.3 kern_exec.c; not read directly). Dumps of `apple[]` show keys: `executable_path=`, `ptr_munge=`, `main_stack=`, `executable_file=`, `dyld_file=`, and later `stack_guard=`, `malloc_entropy=`, `executable_cdhash=` (S12, summary only).
- Stack shape (S11 summary, dyld-97.1 comment): strings area at the top, then `apple[n]` down to `apple[0]`, a NULL, the environment pointers below. The usual shape of `argc`, `argv[]`, NULL, `envp[]`, NULL, `apple[]`, NULL is consistent with this but the exact ordering of `ptr_munge`/`main_stack` is *unverified*.
- The dyld entry (LC_MAIN case) calls `main(argc, argv, envp, apple)` (S10 summary). The apple vector is passed as the fourth argument.
- A developer forum thread (S11) says `DYLD_INSERT_LIBRARIES` broke an assumption that `envp[i+1] == apple[0]`, and that the `executable_path=` prefix changed in macOS 10.14. Treat as a claim, not verified.
- Alignment (16 bytes on arm64 is the usual SP requirement) and initial registers (x0 = mach_header pointer for dyld? x1..x3?) are *unverified*.
- Static program (LC_UNIXTHREAD): the kernel sets PC from the thread state in the load command. Register contents and whether apple[] is built are *unverified*.

## 6. TLS / TPIDRRO_EL0 and CPU number

- dyld's TLS helper reads TPIDRRO_EL0 and clears the low three bits (`and ... #-8`) before using it as the TLS base (S9 summary; dyld threadLocalHelpers.s seen in WebSearch hit). Confirmed as an example of dyld code, from the summary.
- compiler-rt commit (WebSearch hit, llvm.googlesource.com) also masks the low bits of TPIDRRO_EL0 on Darwin arm64. The comment says the low bits hold the CPU id.
- XNU writes the CPU number into TPIDRRO_EL0 low bits at startup (S9 summary).
- So: TPIDRRO_EL0 = TLS base (8-byte aligned) | cpu number in the low 3 bits. EL0 can read it (read-only). The thread-local base is set by the kernel, not by a user-visible thread_set_tsd_base in these sources.
- Whether TPIDR_EL0 (read/write) is used too, and how this changed across macOS versions: *unverified*.
- thread_set_tsd_base and the platform syscall number: not located (*unverified*).

## 7. Commpage (arm64)

From S4 (osfmk/arm/cpu_capabilities.h), WebFetch.

| Name | Address |
|---|---|
| _COMM_PAGE64_BASE_ADDRESS (and _COMM_PAGE_BASE_ADDRESS, arm64 user) | 0x0000000FFFFFC000 (in TTBR0) |
| _COMM_PAGE64_RO_ADDRESS | 0x0000000FFFFF4000 (in TTBR0) |
| _COMM_PAGE_SIGNATURE | 0x0000000FFFFFC000 (start + 0x000) |
| _COMM_PAGE_VERSION | 0x0000000FFFFFC01E |
| _COMM_PAGE_NCPUS | 0x0000000FFFFFC022 |
| _COMM_PAGE_CPU_CAPABILITIES | 0x0000000FFFFFC020 |
| _COMM_PAGE_CPU_CAPABILITIES64 | 0x0000000FFFFFC010 |
| _COMM_PAGE_PHYSICAL_CPUS | 0x0000000FFFFFC035 |
| _COMM_PAGE_TIMEOFDAY_DATA | 0x0000000FFFFFC040 |
| _COMM_PAGE_CPUFAMILY | 0x0000000FFFFFC080 |
| _COMM_PAGE_TIMEBASE_OFFSET | 0x0000000FFFFFC088 |
| _COMM_PAGE_USER_TIMEBASE | 0x0000000FFFFFC090 |
| _COMM_PAGE_APPROX_TIME | 0x0000000FFFFFC0C0 |
| _COMM_PAGE_KDEBUG_ENABLE | 0x0000000FFFFFC100 |
| _COMM_PAGE_DYLD_FLAGS | 0x0000000FFFFFC160 |
| _COMM_PAGE_USER_PAGE_SHIFT_32 | 0x0000000FFFFF4024 |
| _COMM_PAGE_USER_PAGE_SHIFT_64 | 0x0000000FFFFF4025 |
| _COMM_PAGE_KERNEL_PAGE_SHIFT | 0x0000000FFFFF4037 |

- `_COMM_PAGE_TIME_DATA_START` is not defined in S4. The closest is the timeofday data at +0x040.
- The page-size field: the user page shift is in the RO page (+0x024 / +0x025). The brief's "page size" field name is not present.
- Whether user binaries read the commpage directly or only through libSystem: *unverified*. libSystem is the normal path. Direct reads are possible at these fixed addresses but are not an interface.
- Address and field values are from one summary of the file. Re-check the raw header before using them.

## 8. Signals (arm64)

- sigaction (46) takes `struct __sigaction *nsa`. The trampoline (`sa_tramp`) argument is set by libSystem to `__sigtramp`. S1 gives the signature; the sa_tramp detail is from the brief and is *unverified* against source.
- sigreturn (184): `(struct ucontext *uctx, int infostyle, user_addr_t token)` (S1).
- ucontext64 (S5): fields in order: `int uc_onstack`; `__darwin_sigset_t uc_sigmask`; `_STRUCT_SIGALTSTACK uc_stack`; `_STRUCT_UCONTEXT64 *uc_link`; `__darwin_size_t uc_mcsize`; `_STRUCT_MCONTEXT64 *uc_mcontext64`.
- mcontext64 inner layout (arm64 thread state and neon state fields and order): not retrieved. *unverified*.
- sigaltstack number: *unverified* (see section 2 note).

## 9. Items still open (to check against raw source before coding)

1. Raw xnu source fetch (curl to raw.githubusercontent.com failed; retry from a machine with network, or clone apple-oss-distributions/xnu).
2. `syscall_sw.c` (503 on fetch): confirm trap table and the unix/Mach/machdep dispatch by svc immediate.
3. Whether `svc #0` works (dispatch by immediate); whether >8 args go on the stack.
4. libsystem_kernel cerror / errno path.
5. dyld LC_MAIN start registers and apple[] order (dyld-852 `dyldStartup.s`, xnu `kern_exec.c`).
6. TPIDRRO_EL0 vs TPIDR_EL0 across macOS releases; thread_set_tsd_base / machdep numbers.
7. 2024-2026 changes to any of the above: none found.
8. fstatat vs fstatat64 numbers 469 vs 470 (the two fetches disagree on which name is 470).
