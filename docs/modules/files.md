# Files, the console terminal, the shell (K6)

See [decision 005](../decisions/005-vfs-ramfs-initfs-tty.md) for the why.

## What K6 adds
- **A kernel heap** (`kmalloc`/`kfree`): size classes of 16-2048 bytes in
  4 KiB pages, bigger requests as whole page blocks (up to 4 MiB - 32
  bytes). Memory comes back zeroed and 16-byte aligned; a page whose
  objects are all freed goes straight back to the page allocator, so every
  "all pages back" check still holds. Bad and double frees panic.
  `kmalloc_footprint(n)` is the class or block an n takes, `kmalloc_share(n)`
  (N1) also counts what its page can't use: a 2048-byte object costs a page.
- **Wait queues and sleeping locks.** `struct waitq` is an eventcount:
  read `waitq_seq`, check your condition, `waitq_wait(q, seq)` returns at
  once if the count moved, so a wakeup between check and sleep is never
  lost. `waitq_wake_all` works from interrupts. `kmutex` is built on it
  (panics if taken while holding a spinlock); an unlock only wakes (and
  takes `sched_lock`) when a waiter has counted itself in.
- **The VFS**: vnodes with an operations table, a mount table, open files
  with offsets, per-process descriptor tables (32 each; K10: 256, the slots past 32 made on first need).
- **ramfs** (the root file system, in RAM; all file data together may use
  at most half of RAM), **devfs** at `/dev`
  (`console`; later `display0`, `input/N`, `vdN` and `mounts`), and the
  **initfs**: an archive built at compile time and
  unpacked into `/` at boot. The test programs moved out of the kernel
  image into `/bin`.
- **The console terminal**: UART receive interrupt → line discipline
  (echo, Backspace/DEL, Ctrl-U, Ctrl-C, Ctrl-D; escape sequences dropped,
  CR LF = one Enter) → `read(0, ...)`, which blocks until a line is
  finished or a signal comes.
- **Ctrl-C ends the program in front** (2026-12-23). The shell names it with
  the console's device control `C2O_DEVCTL_TTY_FOREGROUND` (`c2o_abi.h`)
  before it waits, and names nobody when it is back at its prompt.
  - Ctrl-C drops the finished lines nobody has read, so what was typed at a
    hung program doesn't run in the shell, then sends `SIGINT` to that process
    and everything it started (`signal_foreground_interrupt`, straight from
    the keyboard's interrupt). Processes carry the front program's pid
    (`job`), inherited at spawn: one still being started, or whose parent has
    ended, is reached too.
  - With nobody in front it only clears the line being typed.
  - A process may name itself, one of its descendants, or nobody, and only
    while the program in front is itself or under it. The descriptor has to be
    open for reading (`EBADF`): a program that got the console only to print,
    as those under `desk`, has no say in it.
  - The shell ignores `SIGINT`; a program may catch or ignore it too. There
    is no second key for a program that ignores it.
  - Limits: a shell started by another program (not by a shell) can't name
    its own programs while that one is in front; Ctrl-C typed on a keyboard a
    program holds through `/dev/input` (`/bin/paint`) goes to that program.
  - Boot cases `ctrl-c`, `ctrl-c-nested`, `ctrl-c-child`, `ctrl-c-orphan`,
    `ctrl-c-exec`.
- **Processes from files**: `spawn` and `exec` take a path and an argument
  list; `wait` takes -1 (any child) and `C2O_WNOHANG`; orphans go to init.
- **`/bin/sh` as init**: started when the kernel command line has no
  `c2o.test=`; when it ends, the kernel reaps what's left and powers off.

## Files
| File | What |
|---|---|
| `kernel/mm/kmalloc.c`, `include/kmalloc.h` | The heap. Lock rank `LOCK_RANK_KMALLOC` (35, inside VM, outside PMM). |
| `kernel/core/sched.c`, `include/thread.h` | `waitq_seq`, `waitq_wait`, `waitq_wake_all` (under `sched_lock`). |
| `kernel/core/kmutex.c`, `include/kmutex.h` | Sleeping locks. |
| `kernel/fs/path.c`, `include/path.h` | `path_resolve` (cwd + path → canonical absolute path), `path_split`. |
| `kernel/fs/vfs.c`, `include/vfs.h` | Mount table, the walk, `vfs_open/close/dup/read/write/seek/fstat/readdir`, `vfs_stat/mkdir/unlink/resolve_dir/read_file`, descriptor tables, `initfs_unpack`, I/O buffers (`struct iobuf`: user memory through `uaccess`, or kernel memory). |
| `kernel/fs/ramfs.c` | The RAM file system. |
| `kernel/fs/devfs.c` | devfs (`/dev/console`) and `vfs_init` (ramfs at `/`, initfs, devfs at `/dev`). |
| `kernel/fs/initfs.c`, `include/initfs.h` | The archive parser. |
| `kernel/core/initfs_blob.S` | `build/initfs.img`, embedded on pages of its own; given back once unpacked (`pmm_give`). |
| `tools/mkinitfs.py` | Builds the archive (`dir:NAME`, `file:NAME=SOURCE`, `link:NAME=TARGET`; links since version 2, [commands.md](commands.md)). |
| `rootfs/` | Files that go into the initfs besides the programs (`/etc/motd`). |
| `kernel/core/ldisc.c`, `include/ldisc.h` | The line discipline: pure state, host-tested. |
| `kernel/core/tty.c`, `include/tty.h` | `console_input` (from the UART interrupt), `tty_read` (blocking), `tty_write`. Lock rank `LOCK_RANK_CONSOLE_IN`. |
| `kernel/core/process.c` | Spawn/exec by path with arguments, descriptor tables, working directory, `process_wait(pid or -1, status, flags)`, `process_set_init`. |
| `kernel/core/syscall.c` | Calls 8-19 and the new spawn/wait/write. |
| `kernel/core/ktest_fs.c` | Boot tests `fs-kernel`, `user-fs`, `user-tty`, `shell`, `fs-all`. |
| `user/sh.c` | The shell. |

## The file system layout at boot
```
/bin    the programs (sh, hello, fstest, ...)
/dev    devfs: console, display0, input/, vd*, mounts
/etc    motd
/tmp    empty, for your files
```
Everything lives in RAM: changes are gone at power-off.

## Native system calls added in K6 (`svc #0xC2`, number in x8)
Paths are (pointer, length): no NUL needed, none allowed, under 256 bytes,
components up to 63 bytes; relative paths start at the working directory.
(K10: under 4,096 bytes, components up to 255; symbolic links and the K10
calls are in [vfs-time-random.md](vfs-time-random.md).)
| # | Call | Result |
|---|---|---|
| 1 | `write(fd, buf, len)` | now any open file; up to 64 KiB per call |
| 5 | `spawn(path, len, args, args_len)` | child pid. `args`: NUL-terminated strings back to back (argv[0] first), at most 1024 bytes and 32 strings; `args_len` 0 means argv = { path }. The child starts with x0 = argc, x1 = argv, inherits fd 0-2 and the working directory. |
| 6 | `wait(pid or -1, status_ptr, flags)` | pid; 0 with `C2O_WNOHANG` if none has ended; `ECHILD`, `EINVAL` (flags), `EFAULT` |
| 8 | `open(path, len, flags)` | fd (lowest free). Flags `READ`, `WRITE`, `CREATE`, `EXCL`, `TRUNC`, `APPEND`. |
| 9 | `close(fd)` | 0 or `EBADF` |
| 10 | `read(fd, buf, len)` | bytes, 0 at the end; the console gives one line per read and blocks. Only the bytes returned must be writable (the console checks its line-sized count before taking a line). |
| 11 | `seek(fd, off, whence)` | new offset (`SET`, `CUR`, `END`); `EINVAL` for devices, before 0, or past 2^63 |
| 12 | `stat(path, len, st)` | `struct c2o_stat { type, nlink, size, ino }` |
| 13 | `fstat(fd, st)` | the same for an open file (nlink 0 once unlinked) |
| 14 | `readdir(fd, ent)` | 1 and the next `struct c2o_dirent { type, name_len, size, name[64] }`, 0 after the last |
| 15 | `mkdir(path, len)` | 0 |
| 16 | `unlink(path, len)` | 0; a file or an empty directory; `EBUSY` for a mount point |
| 17 | `chdir(path, len)` | 0 |
| 18 | `getcwd(buf, len)` | length (writes a NUL); `E2BIG` if it doesn't fit |
| 19 | `exec(path, len, args, args_len)` | on success never returns (same pid, new program, fds kept); on failure an error and the old program carries on |
New errors: `ENOTDIR` -9, `EISDIR` -10, `EEXIST` -11, `ENOTEMPTY` -12,
`ENAMETOOLONG` -13, `EMFILE` -14, `EBUSY` -15, `E2BIG` -16, `ENOSPC` -17,
`EROFS` -18.

## The shell
`c2o:/tmp$` prompt. Words split at spaces and tabs; double quotes group.
Builtins: `cd [dir]`, `pwd`, `ls [path...]`, `cat file...`,
`echo words... [> file | >> file]`, `mkdir dir...`, `rm path...`,
`exec program [args...]`, `exit [code]`, `help`. Anything else runs
`/bin/<word>` (or the path, if the word has a `/`). While a program runs
the shell waits for *any* child, so orphans it inherited as init are
reaped as they end ("sh: reaped orphan pid N"); it also reaps before each
prompt. Non-zero exits and kills are reported.

## Locking
- `vfs_lock` (one `kmutex`) covers the mount table, every vnode's
  reference count, every file system's tree and data and every file's
  offset. Device reads and writes (`VOPS_UNLOCKED_IO`) run without it, so
  a blocked console read holds nothing.
- `tty_lock` (spinlock, rank 70) covers the line discipline; echo is
  written and readers are woken after it is released.
- `proc_lock` (rank 20) is held while waking a parent's wait queue
  (`sched_lock` is rank 50), so the parent can't be freed meanwhile.
- A process's descriptor table has its own lock (K9: every thread of the
  process uses it; order: the table's lock, then `vfs_lock`), and `fd_get`
  hands out a reference of the caller's own. Exit closes its files with
  IRQs on, before it becomes a zombie, so a parent that waits sees
  everything written.
- K9: no user memory is touched while `vfs_lock` is held: `read`/`write`
  go through a kernel buffer ([threads.md](threads.md)); console reads are
  interruptible (`C2O_EINTR`). A read from the console or a pipe returns
  at most 4 KiB (callers loop, as for any short read).

## Tests
- Host: `test_kmalloc` (sizes 1 byte to the largest block, 200,000 random
  alloc/free with contents checked, running out, bad and double frees,
  every page back), `test_path` (fixed cases + 300,000 fuzzed paths
  compared with an independent component-stack model, every result
  canonical), `test_ldisc` (every key, short reads, Ctrl-D cases, full
  line and full buffer, 200,000 random bytes), `test_initfs` (good and
  damaged archives, every name rule, the real `build/initfs.img`, 300,000
  mutated archives under ASan with every accepted entry checked against
  the rules), `test_vfs` (mounts, devices run unlocked, every file
  operation and error, holes, append, unlink while open, the 64 MiB cap,
  the half-of-RAM quota,
  descriptor tables, unpacking the real initfs, then 200,000 random
  operations through random spellings of 39 paths compared with a model;
  the lock is balanced after every call; every page back).
- Mutation checks: see `docs/state.md` (K6).
- Boot: `fs-kernel` (a wakeup before the wait is kept, the VFS from four kernel threads at once through the
  sleeping lock, the heap), `user-fs` (`fstest`: every call with good and
  bad arguments, EMFILE, a 200 KB file, holes, append, unlink while open,
  children with relative paths, inherited cwd and fd 0-2 only),
  `user-tty` (`ttytest`: typed lines with edits and Ctrl-D, the first
  read blocks), `shell` and `shell-1cpu` (the shell as init driven by
  typed commands: quotes, cd, mkdir, `>`/`>>`, cat, ls, rm, programs with
  exit codes, orphans reaped, not-found, all pages back), `user-exec`
  (exec keeps the pid, failed execs change nothing, exec into the test
  personality), `user-args` (strings, empty ones, the 32-string and
  1024-byte limits, every way spawn can fail), `user-orphans` (a stand-in
  init reaps a child's three orphans), `uart-shell` (the shell over the
  real serial line), `fs-all` at EL2 and on `-cpu max`, and every default
  boot case now boots to the shell and types `exit`. `user-badptr` checks
  every new call with bad pointers.

## RAM cost
The heap's metadata is a 32-byte header per page. A ramfs node is about
128 bytes plus its data pages; the boot initfs (at K6: 17 programs and
motd, 283 KiB, 90 pages) is unpacked once, and the archive's own pages are
then given back ([memory.md](memory.md)). Per process: 32 descriptor slots
in its slot (K10: more, up to 256, on first need); the working directory
and each open file are small heap objects.
