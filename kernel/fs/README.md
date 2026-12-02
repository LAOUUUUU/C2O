# kernel/fs/

File systems (K6): the VFS layer, the RAM file system that is the root,
the device file system, path names and the initial archive. Design and
tests: [../../docs/modules/files.md](../../docs/modules/files.md) and
[decision 005](../../docs/decisions/005-vfs-ramfs-initfs-tty.md).

## Files
| File | What |
|---|---|
| [vfs.c](vfs.c) | The VFS: the mount table (longest matching path), the walk over canonical paths, open files (`vfs_open/close/dup/read/write/seek/fstat/readdir`), calls by path (`vfs_stat/mkdir/unlink/resolve_dir/read_file`), descriptor tables (`fd_install/get/close/close_all`), `initfs_unpack`, and I/O buffers that copy to user memory through `uaccess` or to kernel memory. One sleeping lock, `vfs_lock`; device I/O runs without it. Host-tested and fuzzed against a model. Part b: `vfs_pread` (read at an offset without moving the file position, for file mappings). K9: descriptor tables have a lock, `fd_get` returns a reference, `fd_dup2`, `fd_copy` (a child's descriptors by map), `fd_install2`, `vfs_file_new` (open files on vnodes outside any directory: pipes), `vfs_lock_held`; pipes can't seek. |
| [ramfs.c](ramfs.c) | The RAM file system: directories as lists in creation order, file data as an array of pages (holes read as zeros), 64 MiB per file, nodes freed when unlinked and no longer referenced. |
| [pipe.c](pipe.c) | K9: pipes. Two vnodes (`C2O_T_PIPE`, unlocked I/O) over one 64 KiB ring; an end's release tells the other side (end of data, `EPIPE` + SIGPIPE); writes up to 4 KiB atomic; blocking reads and writes are interruptible. Kernel only. |
| [pipebuf.c](pipebuf.c) | K9: the pipe ring (counters for bytes put and taken, contiguous spans). Host-tested against a model. |
| [devfs.c](devfs.c) | The device file system (`/dev/console`, reads and writes through the terminal; G5: nodes drivers add at boot with `devfs_add`, one level of subdirectory, e.g. `/dev/display0`, `/dev/input/N`) and `vfs_init`: ramfs at `/`, the initfs unpacked into it, devfs at `/dev`. Kernel only. |
| [path.c](path.c) | `path_resolve` (working directory + path → canonical absolute path, length limits) and `path_split`. Host-tested and fuzzed. |
| [initfs.c](initfs.c) | The `C2OINIT1` archive parser: bounds-checked little-endian reads, name rules (no ".", "..", empty or absolute components). Host-tested and fuzzed. |

Everything here except `pipe.c` also builds on the host (`devfs.c` since G5, in `test_vfs_dev`) (with stub
locks) for the tests in [../../tests/host/](../../tests/host/README.md).
