/* The user database. Our own code and our own format:
 *
 *   c2o-users 1 full
 *   user name=.. uid=.. gid=.. groups=.. display=.. home=.. shell=.. disabled=.. hash=.. sum=..
 *   end next=.. file=.. sum=..
 *
 * One user per line, every field always there and in this order, values
 * escaped so that they hold no space or newline. `sum` is 16 hex digits of
 * SHA-256 over the line before it, `file` the same over everything before
 * it. `next` is the uid the next new person gets. The sums find damage, not attackers: who can write the file can
 * make the sums too. The rules and the reasons are in
 * docs/modules/auth.md. */
#include "internal.h"

enum { SUM_BYTES = 8, SUM_TEXT = 5 + 2 * SUM_BYTES };   /* " sum=" and the digits */

/* ---- the rules ---- */
int auth_name_ok(const char *s, size_t n) {
    static const char *const taken[] = { "root", "admin", "system", "nobody" };
    if (!n || n > AUTH_NAME_MAX || s[0] < 'a' || s[0] > 'z') return 0;
    for (size_t i = 1; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-' || s[i] == '_')) return 0;
    for (size_t i = 0; i < sizeof taken / sizeof taken[0]; i++)
        if (auth_i_same(s, n, taken[i], auth_i_strlen(taken[i]))) return 0;
    return 1;
}

/* 65534 and 65535 mean "nobody" and "none" to foreign programs. */
static int id_ok(uint32_t id) { return id && id <= AUTH_UID_MAX && id != 65534 && id != 65535; }

/* The length of a string with its final 0 inside `size` bytes, or size. */
static size_t bounded(const char *s, size_t size) {
    size_t n = 0;
    while (n < size && s[n]) n++;
    return n;
}

/* Characters nobody sees, or that turn the text around them: Unicode
 * 18.0.0's Bidi_Control and Default_Ignorable_Code_Point, and its general
 * categories Cc, Zl, Zp and Cf. Not here: the Cf that are visible (number
 * and end signs), and what names need: U+200C, U+200D (Persian, Indic,
 * emoji) and the variation selectors. */
static const uint32_t hidden[][2] = {
    { 0, 0x1F }, { 0x7F, 0x9F }, { 0xAD, 0xAD }, { 0x34F, 0x34F }, { 0x61C, 0x61C }, { 0x115F, 0x1160 },
    { 0x17B4, 0x17B5 }, { 0x180E, 0x180E }, { 0x200B, 0x200B }, { 0x200E, 0x200F }, { 0x2028, 0x202E },
    { 0x2060, 0x206F }, { 0x3164, 0x3164 }, { 0xFEFF, 0xFEFF }, { 0xFFA0, 0xFFA0 }, { 0xFFF0, 0xFFFB },
    { 0x13430, 0x1343F }, { 0x1BCA0, 0x1BCA3 }, { 0x1D173, 0x1D17A }, { 0xE0000, 0xE00FF }, { 0xE01F0, 0xE0FFF },
};
static int visible(uint32_t c) {
    for (size_t i = 0; i < sizeof hidden / sizeof hidden[0]; i++)
        if (c >= hidden[i][0] && c <= hidden[i][1]) return 0;
    return 1;
}

/* Text that can go on any screen. */
static int text_ok(const char *s, size_t n) {
    for (size_t i = 0, len; i < n; i += len) {
        uint32_t c;
        len = auth_i_utf8(s + i, n - i, &c);
        if (!len || !visible(c)) return 0;
    }
    return 1;
}

/* An absolute path in its simplest form. */
static int path_ok(const char *s, size_t n) {
    if (!n || s[0] != '/' || !text_ok(s, n)) return 0;
    if (n == 1) return 1;
    for (size_t i = 1; i <= n;) {
        size_t e = i;
        while (e < n && s[e] != '/') e++;
        size_t part = e - i;
        if (!part || (part == 1 && s[i] == '.') || (part == 2 && s[i] == '.' && s[i + 1] == '.')) return 0;
        i = e + 1;
    }
    return 1;
}

int auth_in_group(const struct auth_user *u, uint32_t gid) {
    if (u->gid == gid) return 1;
    for (uint32_t i = 0; i < u->ngroups; i++)
        if (u->groups[i] == gid) return 1;
    return 0;
}

int auth_user_ok(const struct auth_user *u) {
    size_t name = bounded(u->name, sizeof u->name), display = bounded(u->display, sizeof u->display);
    size_t home = bounded(u->home, sizeof u->home), shell = bounded(u->shell, sizeof u->shell);
    if (display == sizeof u->display || home == sizeof u->home || shell == sizeof u->shell) return 0;
    if (!auth_name_ok(u->name, name) || !text_ok(u->display, display)) return 0;
    if (!path_ok(u->home, home) || !path_ok(u->shell, shell)) return 0;
    /* Everybody's first group is their own, so it can't be a way into
     * another one. */
    if (!id_ok(u->uid) || u->gid != u->uid || u->ngroups > AUTH_GROUPS_MAX) return 0;
    for (uint32_t i = 0; i < u->ngroups; i++)
        if (!id_ok(u->groups[i]) || u->groups[i] == u->gid || (i && u->groups[i] <= u->groups[i - 1])) return 0;
    if (u->disabled > 1) return 0;
    /* Also refuses uid 10: its own group would be the admin group. */
    if (u->uid < AUTH_UID_PEOPLE && (u->has_hash || auth_in_group(u, AUTH_GID_ADMIN))) return 0;
    if (u->has_hash) {
        char s[AUTH_PHC_MAX];
        size_t n;
        int r = auth_phc_format(&u->hash, s, sizeof s, &n);
        auth_wipe(s, sizeof s);
        if (r) return 0;
    }
    return 1;
}

/* ---- sums ---- */
static void sum_hex(const char *p, size_t n, char out[2 * SUM_BYTES]) {
    struct auth_sha256 c;
    uint8_t d[AUTH_SHA256_LEN];
    struct auth_out o = { out, 2 * SUM_BYTES, 0 };
    auth_sha256_init(&c);
    auth_sha256_update(&c, p, n);
    auth_sha256_final(&c, d);
    auth_i_hex(&o, d, SUM_BYTES);
}
static int sum_ok(const char *p, size_t n, struct auth_span sum) {
    char want[2 * SUM_BYTES];
    sum_hex(p, n, want);
    return auth_i_same(want, sizeof want, sum.p, sum.n);
}
/* Checks a line's own sum; *in is then the line without it. */
static int summed_line(struct auth_span line, struct auth_in *in) {
    if (line.n < SUM_TEXT) return 0;
    struct auth_in tail = { line.p + line.n - SUM_TEXT, line.p + line.n };
    *in = (struct auth_in){ line.p, tail.p };
    return auth_i_skip(&tail, " sum=") && sum_ok(line.p, line.n - SUM_TEXT, (struct auth_span){ tail.p, 2 * SUM_BYTES });
}

/* ---- reading ---- */
/* The value of the next field: `key` is " name=" and so on. */
static int field(struct auth_in *in, const char *key, struct auth_span *v) {
    if (!auth_i_skip(in, key)) return 0;
    *v = auth_i_until(in, ' ');
    return 1;
}
static int text_field(struct auth_in *in, const char *key, char *buf, size_t size) {
    struct auth_span v;
    size_t n;
    if (!field(in, key, &v) || auth_i_unescape(v.p, v.n, buf, size - 1, &n)) return 0;
    return bounded(buf, size) == n;      /* no 0 inside; the record began as all 0 */
}
static int id_text(struct auth_span v, uint32_t *id) {
    uint64_t x;
    if (auth_i_undec(v.p, v.n, UINT32_MAX, &x)) return 0;
    *id = (uint32_t)x;
    return 1;
}
static int groups_field(struct auth_in *in, struct auth_user *u) {
    struct auth_span v;
    if (!field(in, " groups=", &v)) return 0;
    struct auth_in g = { v.p, v.p + v.n };
    while (g.p < g.end) {
        if (u->ngroups == AUTH_GROUPS_MAX || !id_text(auth_i_until(&g, ','), &u->groups[u->ngroups])) return 0;
        u->ngroups++;
        if (g.p < g.end && ++g.p == g.end) return 0;   /* a comma at the end */
    }
    return 1;
}

static int read_user(struct auth_span line, uint32_t kind, struct auth_user *u) {
    struct auth_span v;
    memset(u, 0, sizeof *u);
    struct auth_in in;
    if (!summed_line(line, &in)) return 0;
    if (!auth_i_skip(&in, "user") || !text_field(&in, " name=", u->name, sizeof u->name)) return 0;
    if (!field(&in, " uid=", &v) || !id_text(v, &u->uid) || !field(&in, " gid=", &v) || !id_text(v, &u->gid)) return 0;
    if (!groups_field(&in, u) || !text_field(&in, " display=", u->display, sizeof u->display)) return 0;
    if (!text_field(&in, " home=", u->home, sizeof u->home)) return 0;
    if (!text_field(&in, " shell=", u->shell, sizeof u->shell)) return 0;
    if (!field(&in, " disabled=", &v)) return 0;
    u->disabled = auth_i_same(v.p, v.n, "yes", 3);
    if (!u->disabled && !auth_i_same(v.p, v.n, "no", 2)) return 0;
    if (kind == AUTH_DB_FULL) {
        if (!field(&in, " hash=", &v)) return 0;
        u->has_hash = !auth_i_same(v.p, v.n, "!", 1);
        if (u->has_hash && auth_phc_parse(v.p, v.n, &u->hash)) return 0;
    }
    return in.p == in.end && auth_user_ok(u);
}

/* What `next` may be: an id a person can have, or one more than the last. */
static int next_ok(uint32_t next) {
    return next >= AUTH_UID_PEOPLE && (id_ok(next) || next == AUTH_UID_NONE_LEFT);
}
/* *file_ok: the whole text before " file=" is what was written. */
static int read_end(struct auth_span line, const char *text, uint32_t *next, int *file_ok) {
    struct auth_in in;
    struct auth_span v;
    if (!summed_line(line, &in) || !auth_i_skip(&in, "end") || !field(&in, " next=", &v)) return 0;
    if (!id_text(v, next) || !next_ok(*next)) return 0;
    size_t before = (size_t)(in.p - text);
    if (!field(&in, " file=", &v) || in.p != in.end) return 0;
    *file_ok = sum_ok(text, before, v);
    return 1;
}

/* Every "uid=" in a refused line that is followed by a number a user could
 * have: a new user must not get the id, and the files, of a damaged one.
 * Only at the line's start or after a space: a value never holds one, so a
 * display name "uid=2147483646" can't use up every id. */
static void note_uids(struct auth_db *db, struct auth_span line) {
    struct auth_in in = { line.p, line.p + line.n };
    while (in.p < in.end) {
        if ((in.p != line.p && in.p[-1] != ' ') || !auth_i_skip(&in, "uid=")) {
            in.p++;
            continue;
        }
        struct auth_span d = { in.p, 0 };
        uint32_t id;
        while (in.p < in.end && *in.p >= '0' && *in.p <= '9') in.p++;
        d.n = (size_t)(in.p - d.p);
        if (id_text(d, &id) && id_ok(id) && id > db->max_uid) db->max_uid = id;
    }
}

static void bad_line(struct auth_db *db, uint32_t line) {
    db->bad_lines++;
    if (!db->first_bad || line < db->first_bad) db->first_bad = line;
}

static int clash(const struct auth_user *a, const struct auth_user *b) {
    return a->uid == b->uid || auth_i_same(a->name, auth_i_strlen(a->name), b->name, auth_i_strlen(b->name));
}

/* While a file is read, has_hash also holds the line number (from bit 2)
 * and whether the user clashes with another one (bit 1). */
enum { HAS = 1, CLASH = 2, LINE_SHIFT = 2, LINE_LAST = 0x3FFFFFFF };

/* Two users with one name or one id: nobody can tell which line is right,
 * and the wrong one would open the other's files. Neither counts. */
static void drop_clashes(struct auth_db *db) {
    struct auth_user *u = db->user;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < db->n; i++)
        for (uint32_t j = i + 1; j < db->n; j++)
            if (clash(&u[i], &u[j])) {
                u[i].has_hash |= CLASH;
                u[j].has_hash |= CLASH;
            }
    for (uint32_t i = 0; i < db->n; i++) {
        if (u[i].has_hash & CLASH) {
            bad_line(db, u[i].has_hash >> LINE_SHIFT);
            continue;
        }
        u[i].has_hash &= HAS;
        if (kept != i) memcpy(&u[kept], &u[i], sizeof u[i]);
        kept++;
    }
    auth_wipe(&u[kept], (db->n - kept) * sizeof u[0]);
    db->n = kept;
}

int auth_db_parse(struct auth_db *db, struct auth_user *users, uint32_t cap, const char *text, size_t n) {
    struct auth_in in = { text, text + n };
    struct auth_span line;
    int whole, ended = 0;
    memset(db, 0, sizeof *db);
    db->user = users;
    db->cap = cap;
    db->unread = 1;                      /* stays on every error */
    if (!auth_i_line(&in, &line, &whole) || !whole) return AUTH_EFORMAT;
    if (auth_i_same(line.p, line.n, "c2o-users 1 full", 16)) db->kind = AUTH_DB_FULL;
    else if (auth_i_same(line.p, line.n, "c2o-users 1 public", 18)) db->kind = AUTH_DB_PUBLIC;
    else return AUTH_EFORMAT;
    db->bad_end = 1;                     /* until a good end line is seen */

    for (uint32_t nr = 2; auth_i_line(&in, &line, &whole); nr += nr < LINE_LAST) {
        int file_ok;
        uint32_t next;
        if (ended) {                     /* nothing counts after the end */
            bad_line(db, nr);
            note_uids(db, line);
        } else if (read_end(line, text, &next, &file_ok)) {
            ended = 1;
            db->bad_end = !whole || !file_ok;
            db->next = next;
        } else {
            struct auth_user u;
            int good = read_user(line, db->kind, &u), room = db->n < cap;
            if (!good) {
                bad_line(db, nr);
                note_uids(db, line);
            } else if (room) {
                if (u.uid > db->max_uid) db->max_uid = u.uid;
                u.has_hash |= nr << LINE_SHIFT;
                memcpy(&users[db->n++], &u, sizeof u);
            }
            auth_wipe(&u, sizeof u);
            if (good && !room) {         /* all of them or none */
                auth_wipe(users, cap * sizeof *users);
                memset(db, 0, sizeof *db);
                db->user = users;
                db->cap = cap;
                db->unread = 1;
                return AUTH_ESPACE;
            }
        }
    }
    drop_clashes(db);
    /* Not above every uid, refused ones too: then it can't be believed. */
    if (db->next && db->next <= db->max_uid) {
        db->next = 0;
        db->bad_end = 1;
    }
    db->next_read = db->next;
    db->unread = 0;
    return db->bad_lines || db->bad_end ? AUTH_EDAMAGED : AUTH_OK;
}

void auth_db_drop_damage(struct auth_db *db) { db->bad_lines = db->first_bad = db->bad_end = 0; }

/* ---- changing ---- */
void auth_db_new(struct auth_db *db, struct auth_user *users, uint32_t cap) {
    *db = (struct auth_db){ .user = users, .cap = cap, .next = AUTH_UID_PEOPLE, .next_read = AUTH_UID_PEOPLE };
}

int auth_db_add(struct auth_db *db, const struct auth_user *u, uint32_t *uid) {
    if (db->unread || db->kind != AUTH_DB_FULL) return AUTH_EINVAL;
    if (db->bad_lines || db->bad_end || !db->next) return AUTH_EDAMAGED;
    if (db->n >= db->cap) return AUTH_ESPACE;
    if (db->next > AUTH_UID_MAX) return AUTH_ELIMIT;
    struct auth_user *to = &db->user[db->n];
    memcpy(to, u, sizeof *to);
    to->uid = to->gid = db->next;
    int good = auth_user_ok(to);
    for (uint32_t i = 0; i < db->n; i++) good &= !clash(&db->user[i], to);
    if (!good) {
        auth_wipe(to, sizeof *to);
        return AUTH_EINVAL;
    }
    *uid = to->uid;
    db->n++;
    db->next++;
    while (!next_ok(db->next)) db->next++;   /* over 65534 and 65535 */
    db->next_read = db->next;
    return AUTH_OK;
}

int auth_db_remove(struct auth_db *db, uint32_t uid) {
    for (uint32_t i = 0; i < db->n; i++) {
        if (db->user[i].uid != uid) continue;
        db->n--;
        for (; i < db->n; i++) memcpy(&db->user[i], &db->user[i + 1], sizeof db->user[i]);
        auth_wipe(&db->user[db->n], sizeof db->user[0]);
        return AUTH_OK;
    }
    return AUTH_EINVAL;
}

int auth_db_repair_next(struct auth_db *db, uint32_t next) {
    if (db->unread || db->next || !next_ok(next) || next <= db->max_uid) return AUTH_EINVAL;
    if (db->bad_lines || db->bad_end) return AUTH_EDAMAGED;
    db->next = db->next_read = next;
    return AUTH_OK;
}

int auth_db_raise_next(struct auth_db *db, uint32_t next) {
    if (db->unread || !db->next || !next_ok(next) || next < db->next) return AUTH_EINVAL;
    if (db->bad_lines || db->bad_end) return AUTH_EDAMAGED;
    db->next = db->next_read = next;
    return AUTH_OK;
}

/* ---- writing ---- */
static void put_text(struct auth_out *o, const char *key, const char *v) {
    auth_i_puts(o, key);
    auth_i_escape(o, v, auth_i_strlen(v));
}
static void put_id(struct auth_out *o, const char *key, uint32_t id) {
    auth_i_puts(o, key);
    auth_i_dec(o, id);
}
/* The sum of what was written from `from` on, if it all fitted. */
static void put_sum(struct auth_out *o, const char *key, size_t from) {
    char sum[2 * SUM_BYTES];
    if (o->n <= o->cap) sum_hex(o->p + from, o->n - from, sum);
    else memset(sum, 0, sizeof sum);     /* the answer is AUTH_ESPACE already */
    auth_i_puts(o, key);
    auth_i_putn(o, sum, sizeof sum);
}

int auth_db_write(const struct auth_db *db, int kind, char *buf, size_t cap, size_t *len) {
    struct auth_out o = { buf, cap, 0 };
    *len = 0;
    if (kind != AUTH_DB_FULL && kind != AUTH_DB_PUBLIC) return AUTH_EINVAL;
    if (kind == AUTH_DB_FULL && db->kind != AUTH_DB_FULL) return AUTH_EINVAL;   /* its hashes are gone */
    if (db->unread) return AUTH_EINVAL;
    if (db->bad_lines || db->bad_end || !db->next) return AUTH_EDAMAGED;
    if (!next_ok(db->next) || db->next < db->next_read) return AUTH_EINVAL;
    for (uint32_t i = 0; i < db->n; i++) {
        if (!auth_user_ok(&db->user[i]) || db->user[i].uid >= db->next) return AUTH_EINVAL;
        for (uint32_t j = 0; j < i; j++)
            if (clash(&db->user[i], &db->user[j])) return AUTH_EINVAL;
    }
    auth_i_puts(&o, kind == AUTH_DB_FULL ? "c2o-users 1 full\n" : "c2o-users 1 public\n");
    for (uint32_t i = 0; i < db->n; i++) {
        const struct auth_user *u = &db->user[i];
        size_t start = o.n;
        put_text(&o, "user name=", u->name);
        put_id(&o, " uid=", u->uid);
        put_id(&o, " gid=", u->gid);
        auth_i_puts(&o, " groups=");
        for (uint32_t g = 0; g < u->ngroups; g++) put_id(&o, g ? "," : "", u->groups[g]);
        put_text(&o, " display=", u->display);
        put_text(&o, " home=", u->home);
        put_text(&o, " shell=", u->shell);
        auth_i_puts(&o, u->disabled ? " disabled=yes" : " disabled=no");
        if (kind == AUTH_DB_FULL) {
            char phc[AUTH_PHC_MAX];
            size_t n = 0;
            auth_i_puts(&o, " hash=");
            if (u->has_hash) auth_phc_format(&u->hash, phc, sizeof phc, &n);
            else phc[n++] = '!';
            auth_i_putn(&o, phc, n);
            auth_wipe(phc, sizeof phc);
        }
        put_sum(&o, " sum=", start);
        auth_i_putc(&o, '\n');
    }
    size_t end = o.n;
    put_id(&o, "end next=", db->next);
    put_sum(&o, " file=", 0);
    put_sum(&o, " sum=", end);
    auth_i_putc(&o, '\n');
    if (o.n > cap) return AUTH_ESPACE;
    *len = o.n;
    return AUTH_OK;
}

/* ---- looking up ---- */
const struct auth_user *auth_db_by_name(const struct auth_db *db, const char *name, size_t n) {
    for (uint32_t i = 0; i < db->n; i++)
        if (auth_i_same(db->user[i].name, auth_i_strlen(db->user[i].name), name, n)) return &db->user[i];
    return NULL;
}
const struct auth_user *auth_db_by_uid(const struct auth_db *db, uint32_t uid) {
    for (uint32_t i = 0; i < db->n; i++)
        if (db->user[i].uid == uid) return &db->user[i];
    return NULL;
}
int auth_db_has_admin(const struct auth_db *db) {
    for (uint32_t i = 0; i < db->n && !db->unread; i++) {
        const struct auth_user *u = &db->user[i];
        if (u->has_hash && !u->disabled && auth_in_group(u, AUTH_GID_ADMIN)) return 1;
    }
    return 0;
}
