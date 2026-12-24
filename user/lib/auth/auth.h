/* c2o-auth: passwords, the user database and the audit log, as pure
 * functions. Our own code. Freestanding: only memset and memcpy from
 * outside, no allocation (the caller gives every buffer), no clock (the
 * caller gives the time) and no random numbers (the caller gives the salt).
 *
 * Written from RFC 7693 (BLAKE2b), RFC 9106 (Argon2), FIPS 180-4 (SHA-256),
 * the PHC string format (c2sp.org/phc-strings), NIST SP 800-63B-4 and
 * C2O's plan for users (research/system-services/RESEARCH.md, section 2).
 * The formats are described in docs/modules/auth.md. */
#ifndef C2O_AUTH_H
#define C2O_AUTH_H
#include <stddef.h>
#include <stdint.h>

enum {
    AUTH_OK = 0,
    AUTH_EINVAL = -1,      /* the caller's arguments make no sense */
    AUTH_ESPACE = -2,      /* the caller's buffer or memory is too small */
    AUTH_EFORMAT = -3,     /* the text isn't in the format */
    AUTH_ELIMIT = -4,      /* well-formed, but over a limit below */
    AUTH_EDAMAGED = -5,    /* a user database with damage in it */
};

/* ---- memory that holds secrets ---- */
/* Clears memory; the compiler can't leave it out. */
void auth_wipe(void *p, size_t n);
/* 1 when equal. The time depends on n only. */
int auth_equal(const void *a, const void *b, size_t n);

/* ---- hashes ---- */
struct auth_blake2b {
    uint64_t h[8], t[2];
    uint8_t buf[128];
    uint32_t fill, outlen;
};
/* outlen 1..64, keylen 0..64; else AUTH_EINVAL. */
int auth_blake2b_init(struct auth_blake2b *c, size_t outlen, const void *key, size_t keylen);
void auth_blake2b_update(struct auth_blake2b *c, const void *data, size_t n);
void auth_blake2b_final(struct auth_blake2b *c, void *out);   /* wipes c */

#define AUTH_SHA256_LEN 32
struct auth_sha256 {
    uint32_t h[8], fill;
    uint64_t len;
    uint8_t buf[64];
};
void auth_sha256_init(struct auth_sha256 *c);
void auth_sha256_update(struct auth_sha256 *c, const void *data, size_t n);
void auth_sha256_final(struct auth_sha256 *c, uint8_t out[AUTH_SHA256_LEN]);   /* wipes c */

/* ---- Argon2id, version 0x13 ---- */
struct auth_block { uint64_t w[128]; };   /* 1 KiB of the work memory */

struct auth_params { uint32_t m, t, p; };   /* KiB, passes, lanes */
extern const struct auth_params auth_params_large;   /* 64 MiB, 3, 4 */
extern const struct auth_params auth_params_small;   /* 19 MiB, 2, 1 */
/* large from 1 GiB of RAM, small below. */
const struct auth_params *auth_params_for(uint64_t ram_bytes);

struct auth_argon2 {
    const void *pw, *salt, *secret, *ad;   /* NULL when the length is 0 */
    uint32_t pwlen, saltlen, secretlen, adlen;
    struct auth_params cost;
};
/* The number of blocks a cost needs. 0: the cost isn't allowed (RFC 9106:
 * m >= 8p, t >= 1, p from 1 to 2^24 - 1). */
size_t auth_argon2_blocks(const struct auth_params *cost);
/* outlen from 4. The memory is wiped before it returns. */
int auth_argon2id(const struct auth_argon2 *in, struct auth_block *mem, size_t nblocks,
                  void *out, uint32_t outlen);

/* ---- PHC strings: $argon2id$v=19$m=..,t=..,p=..$salt$hash ---- */
#define AUTH_SALT_LEN 16         /* what we make */
#define AUTH_HASH_LEN 32
#define AUTH_SALT_MIN 8          /* what we read (the PHC text's limits) */
#define AUTH_SALT_MAX 48
#define AUTH_HASH_MIN 12
#define AUTH_HASH_MAX 64
/* A stored cost over any of these is refused before any work is done. */
#define AUTH_M_MAX 131072u       /* 128 MiB */
#define AUTH_T_MAX 16u
#define AUTH_P_MAX 16u
#define AUTH_WORK_MAX 524288u    /* m * t: 512 MiB filled in all */
#define AUTH_PHC_MAX 200         /* no string is longer */

struct auth_phc {
    struct auth_params cost;
    uint8_t saltlen, hashlen;
    uint8_t salt[AUTH_SALT_MAX], hash[AUTH_HASH_MAX];
};
/* Only the one spelling the format allows. *out is all zero on an error. */
int auth_phc_parse(const char *s, size_t n, struct auth_phc *out);
int auth_phc_format(const struct auth_phc *h, char *buf, size_t cap, size_t *len);

/* Unpadded base64, constant time for the bytes (not for the length). */
int auth_b64_encode(const void *data, size_t n, char *buf, size_t cap, size_t *len);
int auth_b64_decode(const char *s, size_t n, void *buf, size_t cap, size_t *len);

/* ---- the user database ---- */
#define AUTH_NAME_MAX 32         /* bytes, without the final 0 */
#define AUTH_DISPLAY_MAX 128
#define AUTH_PATH_MAX 255
#define AUTH_GROUPS_MAX 32
#define AUTH_DB_LINE_MAX 4096    /* no line that is written is longer */
#define AUTH_GID_ADMIN 10u       /* who may elevate */
#define AUTH_UID_PEOPLE 1000u    /* 1..999 are system services, 0 is root */
#define AUTH_UID_MAX 0x7FFFFFFEu
#define AUTH_UID_NONE_LEFT (AUTH_UID_MAX + 1)   /* `next` when all are used */

struct auth_user {
    char name[AUTH_NAME_MAX + 1], display[AUTH_DISPLAY_MAX + 1];
    char home[AUTH_PATH_MAX + 1], shell[AUTH_PATH_MAX + 1];
    uint32_t uid, gid, ngroups, groups[AUTH_GROUPS_MAX];
    uint32_t disabled;           /* 1: no login, whatever the password */
    uint32_t has_hash;           /* 0: no password, so no login */
    struct auth_phc hash;
};
enum { AUTH_DB_FULL, AUTH_DB_PUBLIC };   /* with hashes, or the copy for everyone */
struct auth_db {
    struct auth_user *user;      /* the caller's array; wipe it after use */
    uint32_t cap, n;
    uint32_t kind;
    uint32_t bad_lines, first_bad;   /* lines refused; the first one, from 1 */
    uint32_t bad_end;            /* the end line is missing or doesn't match */
    uint32_t unread;             /* nothing was read: never to be written */
    uint32_t max_uid;            /* the highest uid read, refused lines included */
    uint32_t next;               /* the next person's uid; 0: not known */
    uint32_t next_read;          /* `next` may not go below this */
};
/* AUTH_OK: every line is good. AUTH_EDAMAGED: the users that are listed can
 * be trusted, and db says what was refused. Anything else: nothing was read,
 * and db can't be written or logged in with. */
int auth_db_parse(struct auth_db *db, struct auth_user *users, uint32_t cap, const char *text, size_t n);
/* An empty new one, for the first boot: the next uid is 1000. */
void auth_db_new(struct auth_db *db, struct auth_user *users, uint32_t cap);
/* Checks every user again. Refuses a damaged database, so damage is never
 * written away by accident; auth_db_drop_damage says to go on without the
 * refused lines. It doesn't help a database that wasn't read (AUTH_EINVAL)
 * or one that doesn't know its next uid (AUTH_EDAMAGED). */
int auth_db_write(const struct auth_db *db, int kind, char *buf, size_t cap, size_t *len);
void auth_db_drop_damage(struct auth_db *db);
/* Adds a person: a copy of u with the next uid, which goes to *uid and is
 * never given again. AUTH_EDAMAGED: refused lines, or the next uid isn't
 * known; AUTH_ESPACE: the array is full; AUTH_ELIMIT: no uid is left;
 * AUTH_EINVAL: a rule is broken or the name is taken. */
int auth_db_add(struct auth_db *db, const struct auth_user *u, uint32_t *uid);
/* `next` stays as it is. AUTH_EINVAL: no such user. */
int auth_db_remove(struct auth_db *db, uint32_t uid);
/* Only on purpose, and only when `next` isn't known: next has to be above
 * every uid that was ever used; see docs/modules/auth.md. */
int auth_db_repair_next(struct auth_db *db, uint32_t next);
/* Moves a known `next` up, never down: after going back to an older file,
 * above every uid given since. AUTH_EDAMAGED: drop the damage first. */
int auth_db_raise_next(struct auth_db *db, uint32_t next);
/* Somebody in the admin group can log in. */
int auth_db_has_admin(const struct auth_db *db);
int auth_name_ok(const char *name, size_t n);
int auth_user_ok(const struct auth_user *u);
const struct auth_user *auth_db_by_name(const struct auth_db *db, const char *name, size_t n);
const struct auth_user *auth_db_by_uid(const struct auth_db *db, uint32_t uid);
int auth_in_group(const struct auth_user *u, uint32_t gid);

/* ---- choosing and checking a password ---- */
#define AUTH_PW_MIN 8            /* characters */
#define AUTH_PW_MAX 256
#define AUTH_PW_BYTES 1024
enum auth_pw {
    AUTH_PW_OK, AUTH_PW_SHORT, AUTH_PW_LONG, AUTH_PW_TEXT, AUTH_PW_BLOCKED,
    AUTH_PW_NO_LIST              /* the list couldn't be read: refuse */
};
/* The list of common and leaked passwords: 1 on it, 0 not, < 0 can't tell.
 * Without a list (NULL) no password is accepted. */
typedef int auth_blocked_fn(void *ctx, const char *pw, size_t n);
enum auth_pw auth_policy(const char *pw, size_t n, auth_blocked_fn *blocked, void *ctx);

/* A new record for a password. The salt must be fresh random bytes. */
int auth_password_set(const struct auth_params *cost, const char *pw, size_t n,
                      const uint8_t salt[AUTH_SALT_LEN], struct auth_block *mem, size_t nblocks,
                      struct auth_phc *out);
/* The blocks that a check of any user in db can need. */
size_t auth_login_blocks(const struct auth_db *db, const struct auth_params *now);
/* 1: yes. 0: no, whatever the reason. < 0: the call can't work for any
 * user. After a yes, *rehash is 1 when the record should be made again with
 * `now` and the same password. */
int auth_login(const struct auth_db *db, const struct auth_params *now, const char *name, size_t namelen,
               const char *pw, size_t n, struct auth_block *mem, size_t nblocks, int *rehash);
/* `now` differs from the record's cost and isn't weaker; a record below
 * auth_params_small is always worth making again. */
int auth_needs_rehash(const struct auth_phc *h, const struct auth_params *now);

/* ---- slowing down guesses ---- */
#define AUTH_SECOND 1000000000ull
#define AUTH_DELAY_MAX (30 * AUTH_SECOND)
#define AUTH_LOCK_FAILS 100
#define AUTH_LOCK_TIME (900 * AUTH_SECOND)
#define AUTH_FORGET_TIME (900 * AUTH_SECOND)   /* quiet for this long: forgotten */
#define AUTH_CONSOLE 0ull        /* the console's source number */

struct auth_try {                /* one account from one source, or one source */
    uint64_t source, account, until, forget;
    uint32_t fails, used;
};
struct auth_throttle {
    struct auth_try *pair, *source;
    uint32_t npair, nsource;
    uint64_t now;
};
enum auth_gate { AUTH_GO, AUTH_WAIT, AUTH_LOCKED };
/* The caller's arrays: at least 1 pair and 2 sources. */
int auth_throttle_init(struct auth_throttle *t, struct auth_try *pair, uint32_t npair,
                       struct auth_try *source, uint32_t nsource);
/* Before a check. wait: ns until the next try is allowed. A try that is
 * refused here must not be checked, and doesn't count as a failure. */
enum auth_gate auth_throttle_ask(struct auth_throttle *t, uint64_t source, const char *name, size_t n,
                                 uint64_t now, uint64_t *wait);
/* After it, before the same source may ask again. */
void auth_throttle_tell(struct auth_throttle *t, uint64_t source, const char *name, size_t n,
                        uint64_t now, int yes);
/* A login session is over: its places are free again. Its number must never
 * be used for another one. The console never ends. */
void auth_throttle_end(struct auth_throttle *t, uint64_t source);

/* ---- the audit log ---- */
enum auth_level { AUTH_INFO, AUTH_NOTICE, AUTH_WARN, AUTH_ERROR };
struct auth_field { const char *key; const void *value; size_t len; };
struct auth_event {
    uint64_t boot_ns, wall_ns;
    const char *src, *msg;
    enum auth_level level;
    const struct auth_field *field;
    size_t nfields;
};
/* How many records there are, and the last one's hash. */
struct auth_head { uint64_t count; uint8_t hash[AUTH_SHA256_LEN]; };

/* Each writes one line and moves the head on. On an error the head and the
 * log stay as they were. The first record of all is `start` on a zero head;
 * the first of a file after rotation is `continue`. */
int auth_audit_start(struct auth_head *h, const struct auth_event *when, char *buf, size_t cap, size_t *len);
int auth_audit_continue(struct auth_head *h, const struct auth_event *when, char *buf, size_t cap, size_t *len);
int auth_audit_append(struct auth_head *h, const struct auth_event *e, char *buf, size_t cap, size_t *len);

enum auth_verdict {
    AUTH_LOG_GOOD,
    AUTH_LOG_BAD,                /* line `line` is wrong: see `why` */
    AUTH_LOG_CUT,                /* good, but it ends before the stored head */
    AUTH_LOG_AHEAD,              /* good, with records after the stored head */
    AUTH_LOG_UNCOVERED,          /* the stored head is older than this file: verify the file before it */
};
enum auth_why {
    AUTH_WHY_NONE,
    AUTH_WHY_FORMAT,             /* not a record in its one spelling */
    AUTH_WHY_TORN,               /* the last line has no end */
    AUTH_WHY_FIRST,              /* the file doesn't begin where it should */
    AUTH_WHY_NUMBER,             /* a record is missing or repeated */
    AUTH_WHY_PREV,               /* it doesn't follow the line before it */
    AUTH_WHY_HASH,               /* it was changed */
    AUTH_WHY_HEAD,               /* not the record the stored head names */
};
struct auth_check {
    enum auth_verdict verdict;
    enum auth_why why;
    uint64_t line;               /* the first bad line, from 1 */
    uint64_t first;              /* the first record's number */
    struct auth_head end;        /* after the last good line: go on from here */
};
/* from: the head at the end of the file before this one, or NULL to take
 * the file's own word for it. stored: the head kept outside, or NULL. */
enum auth_verdict auth_audit_verify(const char *text, size_t n, const struct auth_head *from,
                                    const struct auth_head *stored, struct auth_check *out);
/* A field's bytes, from one line. AUTH_EINVAL: no such field. */
int auth_audit_get(const char *line, size_t n, const char *key, void *buf, size_t cap, size_t *len);
#endif
