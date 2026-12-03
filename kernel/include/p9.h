/* 9P2000.L, the client side (disk lane D7, decision 027,
 * docs/modules/host-folder.md). Message layouts are from diod's
 * protocol.md (the 9P2000.L notes) and the 9P2000 RFC draft (framing,
 * qids, NOTAG/NOFID); the request-mask and setattr bits from protocol.md.
 * Message type numbers, Linux errno values and open(2) flag values are
 * interface numbers no allowed document lists: they are confirmed by
 * observation against QEMU's 9P server (docs/CLEANROOM.md, Records).
 * Our own code.
 *
 * Pure part (p9_msg.c, host-tested): building T-messages into a buffer
 * and checking R-messages, every read bounds-checked. */
#ifndef C2O_P9_H
#define C2O_P9_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define P9_TLERROR 6
#define P9_TSTATFS 8
#define P9_TLOPEN 12
#define P9_TLCREATE 14
#define P9_TSYMLINK 16
#define P9_TREADLINK 22
#define P9_TGETATTR 24
#define P9_TSETATTR 26
#define P9_TREADDIR 40
#define P9_TFSYNC 50
#define P9_TLINK 70
#define P9_TMKDIR 72
#define P9_TRENAMEAT 74
#define P9_TUNLINKAT 76
#define P9_TVERSION 100
#define P9_TATTACH 104
#define P9_TWALK 110
#define P9_TREAD 116
#define P9_TWRITE 118
#define P9_TCLUNK 120
/* Every reply is its request's type + 1, or Rlerror. */
#define P9_RLERROR (P9_TLERROR + 1)

#define P9_NOTAG 0xffffu
#define P9_NOFID 0xffffffffu
#define P9_HDR 7                  /* size[4] type[1] tag[2] */
#define P9_MAXWELEM 16
#define P9_QID 13
#define P9_RREAD_HDR 11           /* size type tag count[4]: data per Rread/Rreaddir is msize - 11 */
#define P9_TWRITE_HDR 23          /* ... fid[4] offset[8] count[4]: data per Twrite is msize - 23 */

#define P9_QTDIR 0x80
#define P9_QTSYMLINK 0x02

/* Linux open(2) flags (Tlopen, Tlcreate) and unlinkat's flag. */
#define P9_O_RDONLY 0
#define P9_O_WRONLY 1
#define P9_O_RDWR 2
#define P9_O_CREAT 0x40
#define P9_O_EXCL 0x80
#define P9_AT_REMOVEDIR 0x200

#define P9_GETATTR_BASIC 0x7ffull
#define P9_GETATTR_BTIME 0x800ull
#define P9_SETATTR_MODE 0x1u
#define P9_SETATTR_UID 0x2u
#define P9_SETATTR_GID 0x4u
#define P9_SETATTR_SIZE 0x8u
#define P9_SETATTR_ATIME 0x10u
#define P9_SETATTR_MTIME 0x20u
#define P9_SETATTR_CTIME 0x40u
#define P9_SETATTR_ATIME_SET 0x80u
#define P9_SETATTR_MTIME_SET 0x100u

#define P9_S_IFMT 0170000u
#define P9_S_IFDIR 0040000u
#define P9_S_IFREG 0100000u
#define P9_S_IFLNK 0120000u

struct p9_qid {
    uint8_t type;
    uint32_t version;
    uint64_t path;
};

struct p9_attr {                  /* Rgetattr */
    uint64_t valid;
    struct p9_qid qid;
    uint32_t mode, uid, gid;
    uint64_t nlink, rdev, size, blksize, blocks;
    uint64_t atime_sec, atime_nsec, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, btime_sec, btime_nsec;
    uint64_t gen, data_version;
};

struct p9_setattr {               /* Tsetattr */
    uint32_t valid, mode, uid, gid;
    uint64_t size, atime_sec, atime_nsec, mtime_sec, mtime_nsec;
};

struct p9_statfs {
    uint32_t type, bsize;
    uint64_t blocks, bfree, bavail, files, ffree, fsid;
    uint32_t namelen;
};

struct p9_dirent {                /* one Rreaddir entry */
    struct p9_qid qid;
    uint64_t offset;              /* the cookie to continue after it */
    uint8_t type;
    const char *name;             /* inside the reply, not NUL-terminated */
    uint16_t name_len;
};

/* ---- building a T-message: each returns its length, or 0 if it doesn't
 * fit cap (or a name is longer than 65535 bytes). ---- */
uint32_t p9_tversion(uint8_t *b, uint32_t cap, uint32_t msize, const char *version);
uint32_t p9_tattach(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, const char *uname, const char *aname,
                    uint32_t n_uname);
/* names[i] is lens[i] bytes; n at most P9_MAXWELEM. */
uint32_t p9_twalk(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint32_t newfid, int n,
                  const char *const *names, const uint16_t *lens);
uint32_t p9_tclunk(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid);
uint32_t p9_tlopen(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint32_t flags);
uint32_t p9_tlcreate(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, const char *name, uint16_t nlen,
                     uint32_t flags, uint32_t mode, uint32_t gid);
uint32_t p9_tmkdir(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t dfid, const char *name, uint16_t nlen,
                   uint32_t mode, uint32_t gid);
uint32_t p9_tsymlink(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t dfid, const char *name, uint16_t nlen,
                     const char *target, uint16_t tlen, uint32_t gid);
uint32_t p9_treadlink(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid);
uint32_t p9_tgetattr(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t mask);
uint32_t p9_tsetattr(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, const struct p9_setattr *a);
uint32_t p9_tstatfs(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid);
uint32_t p9_tread(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count);
/* The header only: the caller puts count data bytes at b + P9_TWRITE_HDR. */
uint32_t p9_twrite(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count);
uint32_t p9_treaddir(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count);
uint32_t p9_tunlinkat(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t dfid, const char *name, uint16_t nlen,
                      uint32_t flags);
uint32_t p9_trenameat(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t odfid, const char *oname, uint16_t olen,
                      uint32_t ndfid, const char *nname, uint16_t nlen);
uint32_t p9_tfsync(uint8_t *b, uint32_t cap, uint16_t tag, uint32_t fid, uint32_t datasync);

/* ---- checking an R-message (r, len bytes as the device wrote them) ----
 * Each returns 0 and the fields, the C2O error for an Rlerror
 * (p9_error), or C2O_EIO for anything malformed: a size field that isn't
 * len, another tag, another type, a field or string running past the
 * end, bytes left over. */
int p9_rcheck(const uint8_t *r, uint32_t len, uint8_t ttype, uint16_t tag);   /* bodies with nothing in them */
int p9_rversion(const uint8_t *r, uint32_t len, uint32_t *msize, char *version, uint32_t vcap);
int p9_rqid(const uint8_t *r, uint32_t len, uint8_t ttype, uint16_t tag, struct p9_qid *q);   /* Rattach/Rmkdir/Rsymlink */
int p9_rwalk(const uint8_t *r, uint32_t len, uint16_t tag, uint16_t *nwqid, struct p9_qid *qids);
int p9_ropen(const uint8_t *r, uint32_t len, uint8_t ttype, uint16_t tag, struct p9_qid *q, uint32_t *iounit);
int p9_rgetattr(const uint8_t *r, uint32_t len, uint16_t tag, struct p9_attr *a);
int p9_rstatfs(const uint8_t *r, uint32_t len, uint16_t tag, struct p9_statfs *s);
/* Rread/Rreaddir: the data and its count (at most asked). */
int p9_rdata(const uint8_t *r, uint32_t len, uint8_t ttype, uint16_t tag, uint32_t asked, const uint8_t **data,
             uint32_t *count);
int p9_rwrite(const uint8_t *r, uint32_t len, uint16_t tag, uint32_t asked, uint32_t *count);
int p9_rreadlink(const uint8_t *r, uint32_t len, uint16_t tag, const char **target, uint16_t *tlen);
/* The next directory entry from Rreaddir data at *pos: 1 and *e (pos
 * moved), 0 at the end, C2O_EIO if an entry runs past it. */
int p9_dirent_next(const uint8_t *data, uint32_t count, uint32_t *pos, struct p9_dirent *e);
/* A Linux errno from Rlerror → a C2O error (C2O_EIO for unknown ones). */
int p9_error(uint32_t ecode);

#ifdef C2O_KERNEL
/* ---- the kernel side ---- */
/* A transport (drivers/virtio_9p.cpp): request slots with a T buffer and
 * an R buffer of cap bytes each; the slot's index is its tag. */
struct p9_link;
struct p9_slot {
    uint8_t *t, *r;
    uint32_t cap;
    uint16_t tag;
};
struct p9_slot *p9_slot_get(struct p9_link *l);          /* sleeps for a free one; 0 if the device is dead */
void p9_slot_put(struct p9_link *l, struct p9_slot *s);
/* Send the slot's T-message (tlen bytes), wait for the answer: 0 and
 * *rlen (the reply's own size field, at most cap), or C2O_EIO. */
int p9_call(struct p9_link *l, struct p9_slot *s, uint32_t tlen, uint32_t *rlen);
uint32_t p9_link_cap(const struct p9_link *l);
int virtio_9p_start_all(void);                            /* mounts each at /host, /host1...; how many */

/* The file system (fs/p9fs.c): version, attach, mount at path. 0 or an error. */
int p9fs_mount(struct p9_link *l, const char *path);
#endif

#ifdef __cplusplus
}
#endif
#endif
