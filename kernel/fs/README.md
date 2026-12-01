# kernel/fs/

File systems (K6): the VFS layer, the RAM file system that is the root,
the device file system, path names and the initial archive. Design and
tests: [../../docs/modules/files.md](../../docs/modules/files.md) and
[decision 005](../../docs/decisions/005-vfs-ramfs-initfs-tty.md).

## Files
| File | What |
|---|---|
| [vfs.c](vfs.c) | The VFS: the mount table (longest matching path), the walk over canonical paths, open files (`vfs_open/close/dup/read/write/seek/fstat/readdir`), calls by path (`vfs_stat/mkdir/unlink/resolve_dir/read_file`), descriptor tables (`fd_install/get/close/close_all`), `initfs_unpack`, and I/O buffers that copy to user memory through `uaccess` or to kernel memory. One sleeping lock, `vfs_lock`; device I/O runs without it. Host-tested and fuzzed against a model. Part b: `vfs_pread` (read at an offset without moving the file position, for file mappings). |
| [ramfs.c](ramfs.c) | The RAM file system: directories as lists in creation order, file data as an array of pages (holes read as zeros), 64 MiB per file, nodes freed when unlinked and no longer referenced. |
| [devfs.c](devfs.c) | The device file system (`/dev/console`, reads and writes through the terminal) and `vfs_init`: ramfs at `/`, the initfs unpacked into it, devfs at `/dev`. Kernel only. |
| [path.c](path.c) | `path_resolve` (working directory + path → canonical absolute path, length limits) and `path_split`. Host-tested and fuzzed. |
| [initfs.c](initfs.c) | The `C2OINIT1` archive parser: bounds-checked little-endian reads, name rules (no ".", "..", empty or absolute components). Host-tested and fuzzed. |

Everything here except `devfs.c` also builds on the host (with stub
locks) for the tests in [../../tests/host/](../../tests/host/README.md).
