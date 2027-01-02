# The host's folder at /host (disk lane D7)

A folder on the Mac shows up in C2O as `/host`, read-write, through
virtio-9p and the 9P2000.L protocol. It is how files get in and out of a
running C2O without a restart: put a `.exe` or a Mac tool in the folder,
run it from `/host`, and the results land back in the folder. Plan:
[research/persistent-disk/RESEARCH.md](../../research/persistent-disk/RESEARCH.md)
(D7); decision [027](../decisions/027-persistent-disk.md); the raw disk
is [disk.md](disk.md).

## Using it
```sh
tools/run-mac.sh --hvf --host ~/c2o-share
```
or by hand:
```
-fsdev local,id=h0,path=DIR,security_model=mapped-xattr -device virtio-9p-device,fsdev=h0,mount_tag=host
```
The boot line says where it went:
```
c2o: host: /host is the host's folder tagged "host" (9P2000.L, legacy transport)
```
The share whose tag is `host` is `/host`; others mount at `/host1`,
`/host2`... (in device-tree order, which on QEMU is the reverse of the
command line). A read-only share (`readonly=on` on `-fsdev`) refuses
every change with `C2O_EROFS`. `run-mac.sh --host` refuses a path with a
comma or a space (QEMU and the shell would split it).

**What works:** read, write (also append), create (also exclusive),
`mkdir`, remove (files and empty directories), rename (also
`C2O_RENAME_NOREPLACE`), symbolic links and `readlink`, `statx` (sizes,
modes, owners, all four times, inode numbers), modes/owners/times through
`setattr`, `ftruncate`, `statfs` (kind `C2O_FSK_9P` = 4), listings of any
size. Changes made on the Mac show at once (nothing is cached).

**What doesn't:** C2O attribute flags (setting any is `C2O_EINVAL`) and a
birth time (ignored); hard links (`link`, call 76, gives `C2O_EROFS`
here); opening
anything on the Mac that isn't a regular file, a folder or a link (a FIFO
or a device: `C2O_EINVAL`, it would hold a request slot forever). A file
the Mac user can't read or write gives `C2O_EACCES`
(since U1; it was `C2O_EROFS`).

## Files
| File | What |
|---|---|
| `kernel/include/p9.h` | Message types, flags, bits; the codec; the transport and mount calls. |
| `kernel/fs/p9_msg.c` | Pure: every T-message built into a buffer, every R-message checked (exact size, tag, type, each field inside the reply, Rlerror → C2O errors). |
| `kernel/fs/p9fs.c` | The file system: a fid walked to each vnode's file, read/write/listing fids opened when first needed, a listing cursor over Treaddir cookies, file I/O without the VFS lock. |
| `kernel/drivers/virtio_9p.cpp` | The transport (device 9): 4 request slots, each a 64 KiB T buffer and a 64 KiB R buffer (msize 64 KiB, tag = slot), the mount tag from the config space, mounting at boot. |
| `kernel/fs/vfs.c` | Positioned unlocked I/O now honours `C2O_O_APPEND`. |
| `user/hosttest.c`, `kernel/core/ktest_disk.c` | Boot tests. |
| `tools/run-mac.sh --host DIR` | Share a folder. |

## How it fits the VFS
- Each vnode owns one fid walked to its file (`Twalk` of one name from the
  directory's fid). Files open a reading fid (`Tlopen` read-only) and a
  writing fid (`Tlopen` write-only) on a clone the first time they are
  read or written; a file just created keeps the fid `Tlcreate` opened
  (read-write) for both. Directories open a listing fid. `release` clunks
  them all.
- Metadata operations run under the VFS lock and wait for the host while
  holding it: fine for a shared folder, and the same as every other file
  system today. File reads and writes don't take the VFS lock
  (`VOPS_UNLOCKED_IO | VOPS_POSITIONED`), so copying a big file through
  `/host` doesn't stop the rest of the system's file operations.
- Listings: the VFS asks entry by entry; p9fs keeps the last `Treaddir`
  batch (8 KiB) and the cookie to go on from, skips `.` and `..` and names
  over 255 bytes, and frees the batch when a pass ends. Listed sizes are
  0 (a `Treaddir` entry has none); `stat` gives the size.
- Read and write calls are cut into pieces the message size allows
  (64 KiB minus 11 or 23 header bytes, or the server's `iounit` if
  smaller). User memory is never touched while a request slot is held
  (a fault on a mapping of a `/host` file would need a slot itself):
  kernel buffers, which the system calls pass, are copied straight into
  the slot, and user ones go through a bounce buffer.
- **Appends are whole:** the VFS takes the size (the new `size` vnode
  op, which can fail instead of meaning 0) and writes under its lock, so
  two appenders never land on the same bytes.
- **A host that stops answering** for 30 s is given up: the device is
  reset and every later request on that share fails with `C2O_EIO`
  (metadata calls wait holding the VFS lock, so a hung host would
  otherwise freeze every file operation).
- A reply is read only as far as both its own size field and the length
  the device says it wrote; a listing whose cookie stops moving is an
  error, not a loop.

## Tests
- Host `test_p9`: every T-message against frames written by hand from the
  field lists, every R-message we read, malformed replies (wrong size,
  tag, type, short, long, string past the end, more than 16 walk qids,
  more data than asked), the errno table, directory entries, and 300,000
  mutated replies through every checker under ASan.
- Boot (`tests/boot/cases.d/disk.sh`): `disk-9p-rw` (+ `-1cpu`, `-modern`)
  runs `hosttest` (a 19-byte file, 1 MiB checked byte by byte, a
  300-entry listing, statx/statfs; then mkdir, 512 KiB written and read
  back, exclusive create, rename with and without replacing, links,
  removes, chmod, ftruncate, append, flags refused) and 4 kernel threads
  reading the 1 MiB file while 2 write 256 KiB each; afterwards the case
  checks, **on the Mac**, every file the guest left. Also two directory
  listings in turns, a 255-byte name, a FIFO refused, and 2 threads
  appending 200 records each (every record whole and once).
  `disk-9p-ro`, `disk-9p-two` (`/host` by tag, `/host1`), `disk-9p-none`.
- Under Apple's hypervisor on the M3 by hand (`run-mac.sh --hvf --host`).

## Traps
- `security_model=mapped-xattr`: owners and modes live in extended
  attributes on the Mac, and a symbolic link made in C2O is a small
  regular file there (QEMU keeps its target as data). The Mac user running
  QEMU owns everything. `passthrough` would need QEMU to run as root.
- One `read` or `write` system call moves at most 64 KiB
  (`C2O_IO_MAX`); programs loop, as for any file.
- The test hooks match `c2o.test=` by substring, so no test name may be
  the start of another (`disk-9p-rw`, not `disk-9p`).
- APFS is case-insensitive by default: `/host/A` and `/host/a` are one
  file, whatever C2O's own mounts do.

## Not yet
- The timeout isn't tested (QEMU's 9P server can't be made to hang on
  cue).
- Fids come from a 32-bit counter that never reuses a live one only by
  luck: after about 4 billion lookups it wraps.
- Every path component costs a `Twalk` and a `Tclunk`, and a stat a
  `Tgetattr` (nothing cached): fine for moving files, slow for big trees.
- No `Tflush`: a request can't be cancelled; a signal waits for it.
- `fsync` (call 72) returns 0 and sends the Mac nothing: no `Tfsync` yet.
- UTM's folder sharing is not tried (the driver does run over
  `virtio-9p-pci`, [pci.md](pci.md)).
