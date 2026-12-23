/* Credentials and the permission rules (U1, decision 033, from the users
 * plan research/system-services 2.1). Who a process is: a user, a group,
 * more groups, a set of privileges and a login session. A credential never
 * changes once a process has it; a child gets its parent's, or others only
 * from a holder of C2O_PRIV_SETCRED.
 *
 * The rules below are pure (cred.c, host-tested against a model). A null
 * credential is the kernel itself: everything is allowed. User 0 owns the
 * system's files and has no other special right: privileges decide. Our
 * own code. */
#ifndef C2O_CRED_H
#define C2O_CRED_H
#include <stdint.h>
#include "c2o_abi.h"

struct cred {
    uint32_t refs;
    uint32_t uid, gid;
    uint32_t ngroups;
    uint32_t groups[C2O_GROUPS_MAX];
    uint64_t privs;                /* C2O_PRIV_* */
    uint64_t session;              /* 0: started by the system, not by a login */
};

/* What a file says about itself. */
struct cred_file {
    uint32_t uid, gid, mode;       /* mode: permission bits, 07777 */
    uint32_t flags;                /* C2O_ATTR_* */
    int dir;
};

#define CRED_R 4u
#define CRED_W 2u
#define CRED_X 1u                  /* run a file, or look names up in a directory */

static inline int cred_has(const struct cred *c, uint64_t priv) { return !c || (c->privs & priv) == priv; }
int cred_in_group(const struct cred *c, uint32_t gid);
/* All of `want` on f: 0 or C2O_EACCES. The first class that fits decides:
 * owner, then group, then everyone else. FILES_ANY reads and writes all,
 * and runs what someone may run. */
int cred_access(const struct cred *c, const struct cred_file *f, unsigned want);
/* Open f for writing with these C2O_O_* flags: an append-only file takes
 * only appends (C2O_EPRIV), except from a holder of AUDIT, who alone may
 * make one (cred_setattr). */
int cred_write_open(const struct cred *c, const struct cred_file *f, unsigned oflags);
/* Take a name for victim out of dir (remove, rename away, or be replaced):
 * write and search on dir; in a sticky one only the file's or the
 * directory's owner; never an append-only file. */
int cred_remove(const struct cred *c, const struct cred_file *dir, const struct cred_file *victim);
/* Change f as a says: 0, C2O_EPRIV (not the owner, or a change only a
 * privilege allows), C2O_EACCES (times set to now without write access), or
 * C2O_EINVAL (set-user-id and set-group-id bits, which C2O doesn't have). */
int cred_setattr(const struct cred *c, const struct cred_file *f, const struct c2o_setattr *a);
/* Signal, end or inspect a process: PROC_ANY, or the same user and no
 * privilege the caller lacks. 0 or C2O_EPRIV. */
int cred_control(const struct cred *c, const struct cred *target);
/* Start a child with these instead: SETCRED, and no privilege the caller
 * lacks; as user 0 only with FILES_ANY too. 0, C2O_EPRIV or C2O_EINVAL (too many groups, unknown privileges). */
int cred_grant(const struct cred *c, const struct c2o_cred *want);

/* Kernel side. */
struct cred *cred_make(const struct c2o_cred *from);   /* one reference, or 0 (no memory) */
struct cred *cred_get(struct cred *c);                 /* 0 stays 0 */
void cred_put(struct cred *c);
void cred_describe(const struct cred *c, struct c2o_cred *out);

/* Do the current thread's file work as c from now on (cred_kernel: as the
 * kernel itself; 0: as its process again): for a program being built for
 * someone else, and the pack store. Returns what was set before, to put
 * back. The caller keeps c alive. process.c. */
extern const struct cred cred_kernel;
const struct cred *cred_act_as(const struct cred *c);
#endif
