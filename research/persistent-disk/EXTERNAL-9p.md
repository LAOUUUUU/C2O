# External research: 9P2000.L wire format and virtio 9P transport (clean-room, spec documents only)
**Date:** 2026-12-03

Clean-room scope: only protocol documents were read (diod protocol.md, Plan 9 manual pages, the 9P2000 RFC draft, OASIS VIRTIO 1.3 PDF). No Linux, QEMU, diod or v9fs code was opened. Errno and open(2) data came from man7.org and a secondary errno table.

**Important caveat:** the diod protocol.md text came back through a summarising fetch, not as raw bytes. Field lists are as extracted, and the byte sizes are my arithmetic on them. Check each field against the raw file before writing a parser. Plan 9 man pages on man.cat-v.org returned HTTP 402 and 9p.io/sys/man/5/intro returned 404, so the qid type values and the message-type table are not confirmed (see Unverified).

## Key findings

### 1. Framing
| Item | Value | Source |
|---|---|---|
| Header | size[4] type[1] tag[2], all integers little-endian | diod protocol.md (https://raw.githubusercontent.com/chaos/diod/master/protocol.md); RFC draft sec. 2 (http://ericvh.github.io/9p-rfc/rfc9p2000.html) |
| string s | len[2] followed by len bytes of UTF-8, no NUL | diod protocol.md; RFC draft sec. 2 ("s[2] followed by s bytes of UTF-8 text") |
| qid | type[1] version[4] path[8] = 13 bytes | diod protocol.md; RFC draft |
| NOTAG | (ushort)~0 = 0xFFFF | RFC draft sec. 2; 9p.io/sys/man/5/version (https://9p.io/sys/man/5/version) |
| NOFID | (u32int)~0 = 0xFFFFFFFF | RFC draft sec. 13.2 |
| msize | Includes the size field and all 9P bytes; excludes enveloping transport. Server reply msize must be <= client value. | 9p.io/sys/man/5/version (https://9p.io/sys/man/5/version) (Plan 9 version(5), undated); RFC draft sec. 13.1 |
| iounit 0 | Permitted. Plan 9 gives it no further meaning; the transfer guarantee is only for non-zero. Treat 0 as "no guarantee, use msize". | 9p.io/sys/man/5/open (https://9p.io/sys/man/5/open) (quoted: "The iounit field returned by open and create may be zero.") |
| Rread max data | count <= msize - 11 (size4+type1+tag2+count4) | Derived from the field list in diod protocol.md |
| Twrite max data | count <= msize - 23 (size4+type1+tag2+fid4+offset8+count4) | Derived from the field list in diod protocol.md |
| Rreaddir max data | count <= msize - 11 (same header as Rread) | Derived |
| Version string | Must begin with "9P". "9P2000" is the Plan 9 version. The 9P2000.L string is UNCONFIRMED. | 9p.io/sys/man/5/version |
| Tversion tag | NOTAG | 9p.io/sys/man/5/version |

### 2. Message layouts (field lists in order; sizes in bytes)
T/R type numbers are UNCONFIRMED for every message (see Unverified). Field lists come from diod protocol.md (https://raw.githubusercontent.com/chaos/diod/master/protocol.md, summarised fetch, 2026-12-03). Undated.

| Message | Request fields | Reply fields | Notes |
|---|---|---|---|
| Tversion/Rversion | msize[4] version[s] | msize[4] version[s] | Tag = NOTAG |
| Tauth/Rauth | afid[4] uname[s] aname[s] n_uname[4] | aqid[13] | |
| Tattach/Rattach | fid[4] afid[4] uname[s] aname[s] n_uname[4] | qid[13] | afid = NOFID when no auth. Error if fid already in use (9p.io/sys/man/5/attach, https://9p.io/sys/man/5/attach). |
| Rlerror | (none; reply only) | ecode[4] | 9P2000.L error reply. Tlerror not defined. ecode is a numeric Linux errno. Clients/servers on non-Linux hosts must translate. |
| Rerror (Plan 9) | (none) | ename[s] | Plan 9 error(5), https://9p.io/sys/man/5/error. Not used by 9P2000.L. |
| Twalk/Rwalk | fid[4] newfid[4] nwname[2] wname[s]*nwname | nwqid[2] qid[13]*nwqid | MAXWELEM = 16 (9p.io/sys/man/5/walk, https://9p.io/sys/man/5/walk). |
| Tclunk/Rclunk | fid[4] | (none) | fid invalid after clunk even if clunk returns an error (9p.io/sys/man/5/clunk, https://9p.io/sys/man/5/clunk). |
| Tread/Rread | fid[4] offset[8] count[4] | count[4] data[count] | Plan 9 read(5): count in reply may be less than requested. |
| Twrite/Rwrite | fid[4] offset[8] count[4] data[count] | count[4] | |
| Tflush/Rflush | oldtag[2] | (none) | Rflush echoes the Tflush tag. Plan 9 flush(5), https://9p.io/sys/man/5/flush. |
| Tlopen/Rlopen | fid[4] flags[4] | qid[13] iounit[4] | flags = Linux open(2) bits. |
| Tlcreate/Rlcreate | fid[4] name[s] flags[4] mode[4] gid[4] | qid[13] iounit[4] | flags = Linux open(2) bits; diod adds O_CREAT if missing; EINVAL if O_DIRECT set. |
| Tgetattr/Rgetattr | fid[4] request_mask[8] | valid[8] qid[13] mode[4] uid[4] gid[4] nlink[8] rdev[8] size[8] blksize[8] blocks[8] atime_sec[8] atime_nsec[8] mtime_sec[8] mtime_nsec[8] ctime_sec[8] ctime_nsec[8] btime_sec[8] btime_nsec[8] gen[8] data_version[8] | Reply is 153 bytes of payload (160 with header). |
| Tsetattr/Rsetattr | fid[4] valid[4] mode[4] uid[4] gid[4] size[8] atime_sec[8] atime_nsec[8] mtime_sec[8] mtime_nsec[8] | (none) | Time bit without its SET bit = server uses current time. |
| Treaddir/Rreaddir | fid[4] offset[8] count[4] | count[4] data[count] | Data = entries of qid[13] offset[8] type[1] name[s] (24 + len(name) bytes each). |
| Tmkdir/Rmkdir | dfid[4] name[s] mode[4] gid[4] | qid[13] | |
| Tsymlink/Rsymlink | fid[4] name[s] symtgt[s] gid[4] | qid[13] | |
| Treadlink/Rreadlink | fid[4] | target[s] | |
| Tunlinkat/Runlinkat | dirfd[4] name[s] flags[4] | (none) | flags values not stated in diod doc. If server returns EOPNOTSUPP, client falls back to remove. |
| Trenameat/Rrenameat | olddirfid[4] oldname[s] newdirfid[4] newname[s] | (none) | |
| Tstatfs/Rstatfs | fid[4] | type[4] bsize[4] blocks[8] bfree[8] bavail[8] files[8] ffree[8] fsid[8] namelen[4] | 60 bytes of payload. |
| Tfsync/Rfsync | fid[4] datasync[4] | (none) | Yes, has a datasync field. |
| Tlink/Rlink | dfid[4] fid[4] name[s] | (none) | |
| Tlock/Rlock, Tgetlock/Rgetlock, Txattrwalk, Txattrcreate | in diod doc | in diod doc | Not needed for the list; see diod protocol.md. |

getattr request_mask / valid bits (diod protocol.md): MODE 0x1, NLINK 0x2, UID 0x4, GID 0x8, RDEV 0x10, ATIME 0x20, MTIME 0x40, CTIME 0x80, INO 0x100, SIZE 0x200, BLOCKS 0x400, BTIME 0x800, GEN 0x1000, DATA_VERSION 0x2000. BASIC = 0x7ff, ALL = 0x3fff.

setattr valid bits (diod protocol.md): MODE 0x1, UID 0x2, GID 0x4, SIZE 0x8, ATIME 0x10, MTIME 0x20, CTIME 0x40, ATIME_SET 0x80, MTIME_SET 0x100.

### 3. Open flags and errno
- Access modes (open(2), https://man7.org/linux/man-pages/man2/open.2.html, undated): O_RDONLY = 0, O_WRONLY = 1, O_RDWR = 2 ("defined respectively as 0, 1, and 2").
- O_CREAT, O_EXCL, O_TRUNC, O_APPEND, O_DIRECTORY: numeric values NOT on the man page. Values are UNCONFIRMED (see Unverified).
- Lopen/lcreate flags use the Linux open(2) bit values, not the host's (diod protocol.md).
- Errno values: man7 errno(3) (https://man7.org/linux/man-pages/man3/errno.3.html) gives names only and says "Numeric values are not included". Numbers below come from the Wikipedia Errno table (https://en.wikipedia.org/wiki/Errno, undated) and are secondary:
  - EPERM 1, ENOENT 2, EIO 5, EBADF 9, EACCES 13, EEXIST 17, EXDEV 18, ENOTDIR 20, EISDIR 21, EINVAL 22, ENOSPC 28, EROFS 30, ENAMETOOLONG 36, ENOSYS 38, ENOTEMPTY 39, ELOOP 40, EOPNOTSUPP 95.
  - ENOTSUP: man7 says it is the same value as EOPNOTSUPP on Linux, so 95. Wikipedia lists 134. Conflict, so UNCONFIRMED; use EOPNOTSUPP (95).

### 4. Mode and qid type bits
- st_mode types (man7 inode(7), https://man7.org/linux/man-pages/man7/inode.7.html, undated): S_IFMT 0170000, S_IFDIR 0040000, S_IFREG 0100000, S_IFLNK 0120000 (also S_IFSOCK 0140000, S_IFBLK 0060000, S_IFCHR 0020000, S_IFIFO 0010000).
- QTFILE = 0 (RFC draft sec. 2, http://ericvh.github.io/9p-rfc/rfc9p2000.html).
- Qid type bits (RFC draft): "from the top bit down: QTDIR, QTAPPEND, QTEXCL, (skipping one bit) QTAUTH, and QTTMP". No numeric values given. Inferred: QTDIR 0x80, QTAPPEND 0x40, QTEXCL 0x20, QTAUTH 0x08, QTTMP 0x04. Inference only.
- QTSYMLINK: not confirmed in any allowed source. diod does not define qid type bits.

### 5. Virtio 9P transport (OASIS VIRTIO 1.3)
- Document: VIRTIO 1.3 Committee Specification Draft 01, 06 October 2023 (https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.pdf and https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html). Check whether a later stage exists.
- Device ID 9 = "9P transport". CONFIRMED from the device ID table on p.92 of the PDF (doc page 92).
- The 1.3 CSD01 device-type list (section 5.1 to 5.18, read from TOC pages 8 to 14) has no 9P device section. Device 5.19 was not read. So VIRTIO_9P_MOUNT_TAG, the config layout, queue count and buffer rules are not in the normative text I could read.
- The PCI transitional ID for 9P (0x1009) is reported as in section 4.1.2.1 by a summarised fetch. Not confirmed on the page.

### 6. Semantics
- Tlcreate: after success the fid represents the new file (open). Before, it represents the parent directory. Source: diod protocol.md (summarised fetch).
- Twalk nwname 0: legal; newfid becomes the same file as fid (9p.io/sys/man/5/walk).
- Twalk partial: nwqid is nwname or the index of the first failing element. If not all elements walk, newfid and fid are unaffected. newfid is set only when all elements walk. If the first element fails, Rerror is returned (9p.io/sys/man/5/walk).
- Tclunk: the fid is invalid after clunk, even on error (9p.io/sys/man/5/clunk).
- Treaddir offset: offset 0 on the first call. Later calls use the offset from the last entry of the previous reply. Seeking to another offset is illegal in a directory (9p.io/sys/man/5/read, https://9p.io/sys/man/5/read; diod protocol.md for the 9P2000.L form). Diod: an empty reply marks the end; "If count is not zero in the response, more data is available" (summarised).
- "." and "..": diod does not say whether they are returned. UNCONFIRMED.
- Flush (9p.io/sys/man/5/flush): if oldtag is pending, abort it; Rflush always echoes the Tflush tag. If the original reply arrives before Rflush, honour it.
- Attach with fid already in use: error (9p.io/sys/man/5/attach).

## Current best practices
- Build the wire format from the field lists above and check each against the raw diod protocol.md before use.
- Use msize from Rversion as the bound. Cap Rread/Rreaddir data at msize - 11 and Twrite data at msize - 23.
- Send Linux open(2) bit values in Tlopen/Tlcreate, and map flags on non-Linux hosts.
- Map server errors by numeric Linux errno, after translation if the host differs.

## Breaking changes / gotchas
- The diod text came through a summarising fetch. Byte-level details (reserved bytes, exact type values) must be checked against the raw file.
- Plan 9 man pages were partly unreachable (402/404), so intro(5) qid and mode bit values are not confirmed.
- Message type numbers (Tversion=100 etc. in the classic set) are NOT in any document I read. Do not hardcode them from memory.
- ENOTSUP vs EOPNOTSUPP: the two sources disagree on the Linux value of ENOTSUP (95 vs 134).
- Virtio 9P device feature bits and config layout are not in the normative 1.3 text I could read.

## Unverified
- All message type numbers (T and R), including Tlerror/Rlerror numbers. Not in diod protocol.md, the RFC draft, or the Plan 9 pages I could reach.
- Tversion version string for 9P2000.L (exact text and value).
- Open flag numeric values: O_CREAT, O_EXCL, O_TRUNC, O_APPEND, O_DIRECTORY. Not on man7 open(2). Common Linux x86 values are believed to be 0100, 0200, 01000, 02000, 0200000 (octal) but I did not confirm them from an allowed source. Arch-dependent.
- Errno values for EPERM through EOPNOTSUPP: from a secondary Wikipedia table, not a primary source. ENOTSUP conflicts (95 vs 134).
- Qid type values QTDIR, QTAPPEND, QTEXCL, QTAUTH, QTTMP (inferred from bit order only), QTSYMLINK (not confirmed).
- readdir entry type byte value set. Not stated.
- Whether "." and ".." are returned by Treaddir.
- Plan 9 Tclunk/Twalk/Tread/Tversion full text was summarised from 9p.io pages; the Tversion, Tlcreate and walk statements were quoted by the fetch tool, not checked against the raw man pages.
- VIRTIO 9P: device section, feature bit name and bit number, config layout (tag_len and tag sizes), number of virtqueues, request buffer layout and buffer-size rules. Not in the 1.3 CSD01 device list up to 5.18 that I read. 5.19 not read.
- PCI transitional device ID 0x1009 (summarised fetch of section 4.1.2.1 only).
- 9P2000.u draft: not fetched (not needed for 9P2000.L; QTSYMLINK would be defined there).

## Sources
- https://raw.githubusercontent.com/chaos/diod/master/protocol.md: diod 9P2000.L wire format (framing, field lists, getattr/setattr bits, lopen/lcreate, readdir, Tlcreate fid semantics). Undated. Read through a summarising fetch.
- http://ericvh.github.io/9p-rfc/rfc9p2000.html: 9P2000 RFC draft. Message header, string format, qid, QTFILE=0, NOTAG/NOFID, msize, Rerror. Undated.
- https://9p.io/sys/man/5/version: Plan 9 version(5). msize includes header, NOTAG rule, "9P" prefix. Undated.
- https://9p.io/sys/man/5/walk: Plan 9 walk(5). Synopsis, MAXWELEM 16, nwname 0 clone, partial walk. Undated.
- https://9p.io/sys/man/5/read: Plan 9 read(5). Count and directory offset rule. Undated.
- https://9p.io/sys/man/5/clunk: Plan 9 clunk(5). Fid invalid after clunk. Undated.
- https://9p.io/sys/man/5/flush: Plan 9 flush(5). Tflush/Rflush and oldtag rule. Undated.
- https://9p.io/sys/man/5/error: Plan 9 error(5). Rerror = ename[s]. Undated.
- https://9p.io/sys/man/5/attach: Plan 9 attach(5). NOFID for afid, fid-in-use error. Undated.
- https://9p.io/sys/man/5/open: Plan 9 open(5). iounit may be zero, open mode bits. Undated.
- https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.pdf: VIRTIO 1.3 CSD01, 06 October 2023. Device ID table (Device ID 9 = 9P transport, p.92) and device-type TOC (pp. 8-14). Read locally.
- https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html: same spec, HTML. Used for fetch attempts; the 9P device section was not found there.
- https://man7.org/linux/man-pages/man2/open.2.html: open(2). Access mode values 0, 1, 2; flag names. Undated.
- https://man7.org/linux/man-pages/man3/errno.3.html: errno(3). Names only, no numeric values. Undated.
- https://man7.org/linux/man-pages/man7/inode.7.html: inode(7). S_IF* octal values. Undated.
- https://en.wikipedia.org/wiki/Errno: secondary errno numeric table. Undated.

## Addendum (2026-12-03, the coordinator's disk session)
- **Field lists checked verbatim** against the raw protocol.md (a second,
  verbatim fetch): every message D7 uses matches the tables above. The
  getattr request-mask and setattr valid bits are given there as numbers.
- **Not in any allowed document:** the numeric message types (the RFC
  defers them to Plan 9's `fcall.h`; protocol.md gives none), the Linux
  errno values, the open(2) flag values beyond the access modes, and the
  virtio 9P transport's feature bit and config layout (VIRTIO 1.3 lists
  device 9 but has no section for it).
- **What D7 does instead** (recorded in docs/CLEANROOM.md, Records): it
  uses those numbers as interface facts, the same way G3 used the evdev
  key codes, and confirms each by observation against QEMU's 9P server in
  the boot tests (`tests/boot/cases.d/disk.sh`, `disk-9p-*`): a wrong
  type number is answered with Rlerror and the case fails; each mapped
  errno is checked by provoking it (ENOENT, EEXIST, ENOTEMPTY, EROFS on a
  read-only share, EINVAL); `O_CREAT`/`O_EXCL` by an exclusive create of
  an existing file; `AT_REMOVEDIR` by removing a directory; the mount tag
  by reading "host" from the config space. `O_DIRECTORY` is not used (its
  value differs between Linux architectures).
