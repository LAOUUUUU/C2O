# kernel/fs/

File systems (K6): the VFS layer, the RAM file system that is the root,
the device file system, path names and the initial archive. Design and
tests: [../../docs/modules/files.md](../../docs/modules/files.md) and
[decision 005](../../docs/decisions/005-vfs-ramfs-initfs-tty.md).

## Files
| File | What |
|---|---|
| [vfs.c](vfs.c) | The VFS: the mount table (longest matching path), the walk over canonical paths, open files (`vfs_open/close/dup/read/write/seek/fstat/readdir`), calls by path (`vfs_stat/mkdir/unlink/resolve_dir/read_file`), descriptor tables (`fd_install/get/close/close_all`), `initfs_unpack`, and I/O buffers that copy to user memory through `uaccess` or to kernel memory. One sleeping lock, `vfs_lock`; device I/O runs without it. Host-tested and fuzzed against a model. Part b: `vfs_pread` (read at an offset without moving the file position, for file mappings). K9: descriptor tables have a lock, `fd_get` returns a reference, `fd_dup2`, `fd_copy` (a child's descriptors by map), `fd_install2`, `vfs_file_new` (open files on vnodes outside any directory: pipes), `vfs_lock_held`; pipes can't seek. K10: the walk goes component by component (mounts at any step, symbolic links spliced in, per-personality overlays), plus `statx`/`setattr`/`rename`/`symlink`/`readlink`/`statfs`/`ftruncate`, `vfs_mount_ram` ([decision 024](../../docs/decisions/024-vfs-time-random.md)). D6: `vfs_umount` (the `unmount` vnode op; empty slots keep other mounts' device numbers), `vfs_mount_src`, `/dev/mounts`, `vfs_vnode`. |
| [ramfs.c](ramfs.c) | The RAM file system: directories as lists in creation order, file data as an array of pages (holes read as zeros), 64 MiB per file, nodes freed when unlinked and no longer referenced. K10: file data in a radix tree (sparse, up to 512 GiB), heap names, links, owners/modes/flags/times, rename, statfs, case-insensitive instances (`RAMFS_FOLD`). |
| [pipe.c](pipe.c) | K9: pipes. Two vnodes (`C2O_T_PIPE`, unlocked I/O) over one 64 KiB ring; an end's release tells the other side (end of data, `EPIPE` + SIGPIPE); writes up to 4 KiB atomic; blocking reads and writes are interruptible. Kernel only. |
| [pipebuf.c](pipebuf.c) | K9: the pipe ring (counters for bytes put and taken, contiguous spans). Host-tested against a model. |
| [devfs.c](devfs.c) | The device file system (`/dev/console`, reads and writes through the terminal; G5: nodes drivers add at boot with `devfs_add`, one level of subdirectory, e.g. `/dev/display0`, `/dev/input/N`) and `vfs_init`: ramfs at `/`, the initfs unpacked into it, devfs at `/dev`. Kernel only. |
| [path.c](path.c) | `path_resolve` (working directory + path → canonical absolute path, length limits) and `path_split`. Host-tested and fuzzed. |
| [devfs.c](devfs.c) | The device file system (`/dev/console`, reads and writes through the terminal) and `vfs_init`: ramfs at `/`, the initfs unpacked into it, devfs at `/dev`. Kernel only. |
| [path.c](path.c) | `path_resolve` (working directory + path → canonical absolute path, length limits: K10 255-byte names, 4,095-byte paths), `path_split`, `path_get`/`path_put` (a page per path: never on the 16 KiB kernel stack). Host-tested and fuzzed. |
| [p9_msg.c](p9_msg.c) | Disk lane D7: the 9P2000.L codec: T-messages built, R-messages checked field by field. Pure, host-tested (`test_p9`) and fuzzed. |
| [p9fs.c](p9fs.c) | Disk lane D7: the host's folder through 9P2000.L (fids per vnode, lazily opened I/O fids, listings over Treaddir cookies, file I/O without the VFS lock). See docs/modules/host-folder.md. |
| [c2fs_read.c](c2fs_read.c) | Disk lane D4, pure: the c2fs reader (superblock and backup, groups, inodes, extent trees, directory B+trees with folding, links), checking everything before following it. Host-tested (`test_c2fs`) and fuzzed. Format: docs/modules/c2fs-format.md. |
| [c2fs_vfs.c](c2fs_vfs.c) | Disk lane D4-D5: c2fs under the VFS over a buffer cache, read-only (`c2fs_mount_ro`) or read-write (`c2fs_mount`): one lock per volume, a commit thread, `c2fs_power_off`. D6: the device claimed while mounted, `unmount` (refused while any of its vnodes besides the root lives; stops the commit thread, closes the volume). |
| [c2fs_write.c](c2fs_write.c), [c2fs_journal.c](c2fs_journal.c) | Disk lane D5, pure: the c2fs writer (allocation, extents, directory B+tree changes, the orphan list, mount and unmount) and its redo journal (transactions, commit, checkpoint, replay). API: `include/c2fs_rw.h`. Host-tested with crash images (`test_c2fs_rw`). |
| [c2fs_fsck.c](c2fs_fsck.c) | Disk lane D5, pure: the checker (`c2fs_fsck`), the same rules as `tools/c2fs.py fsck`. |
| [c2fs_int.h](c2fs_int.h) | Disk lane D5: the reader's helpers the writer and checker share. |
| [initfs.c](initfs.c) | The `C2OINIT1` archive parser: bounds-checked little-endian reads, name rules (no ".", "..", empty or absolute components). Host-tested and fuzzed. |

Everything here except `pipe.c`, `p9fs.c` and `c2fs_vfs.c` also builds on the host (`devfs.c` since G5, in `test_vfs_dev`) (with stub
locks) for the tests in [../../tests/host/](../../tests/host/README.md).
