/* Choosing a password, checking a login, and slowing down guesses. Our own
 * code: the policy follows NIST SP 800-63B-4 (length in code points, no
 * composition rules, a blocklist compared with the whole password), the
 * delays and the lock follow research/system-services/RESEARCH.md 2.2. */
#include "internal.h"

/* ---- choosing ---- */
enum auth_pw auth_policy(const char *pw, size_t n, auth_blocked_fn *blocked, void *ctx) {
    size_t chars = 0;
    if (n > AUTH_PW_BYTES) return AUTH_PW_LONG;
    for (size_t i = 0, len; i < n; i += len, chars++) {
        uint32_t c;
        len = auth_i_utf8(pw + i, n - i, &c);
        /* No keyboard line can hold a control character. */
        if (!len || c < 0x20 || (c >= 0x7F && c < 0xA0)) return AUTH_PW_TEXT;
    }
    if (chars < AUTH_PW_MIN) return AUTH_PW_SHORT;
    if (chars > AUTH_PW_MAX) return AUTH_PW_LONG;
    int on_list = blocked ? blocked(ctx, pw, n) : -1;
    return on_list < 0 ? AUTH_PW_NO_LIST : on_list ? AUTH_PW_BLOCKED : AUTH_PW_OK;
}

static int hash(const struct auth_phc *h, const char *pw, size_t n, struct auth_block *mem, size_t nblocks, uint8_t *out) {
    const struct auth_argon2 in = { .pw = pw, .pwlen = (uint32_t)n, .salt = h->salt, .saltlen = h->saltlen, .cost = h->cost };
    return auth_argon2id(&in, mem, nblocks, out, h->hashlen);
}

int auth_password_set(const struct auth_params *cost, const char *pw, size_t n, const uint8_t salt[AUTH_SALT_LEN],
                      struct auth_block *mem, size_t nblocks, struct auth_phc *out) {
    char text[AUTH_PHC_MAX];
    size_t len;
    memset(out, 0, sizeof *out);
    out->cost = *cost;
    out->saltlen = AUTH_SALT_LEN;
    out->hashlen = AUTH_HASH_LEN;
    memcpy(out->salt, salt, AUTH_SALT_LEN);
    /* Never make a record that couldn't be read back. */
    int r = n > AUTH_PW_BYTES ? AUTH_EINVAL : auth_phc_format(out, text, sizeof text, &len);
    if (!r) r = hash(out, pw, n, mem, nblocks, out->hash);
    if (r) auth_wipe(out, sizeof *out);
    return r;
}

/* ---- checking ---- */
/* Less memory, or less filled in all, than C2O's smallest cost. */
static int below_small(const struct auth_params *c) {
    const struct auth_params *s = &auth_params_small;
    return c->m < s->m || (uint64_t)c->m * c->t < (uint64_t)s->m * s->t;
}
int auth_needs_rehash(const struct auth_phc *h, const struct auth_params *now) {
    int stronger = now->m >= h->cost.m && now->t >= h->cost.t;
    if (!stronger && !(below_small(&h->cost) && !below_small(now))) return 0;
    return h->cost.m != now->m || h->cost.t != now->t || h->cost.p != now->p ||
           h->saltlen < AUTH_SALT_LEN || h->hashlen < AUTH_HASH_LEN;
}

size_t auth_login_blocks(const struct auth_db *db, const struct auth_params *now) {
    size_t most = auth_argon2_blocks(now);
    for (uint32_t i = 0; i < db->n; i++) {
        size_t n = db->user[i].has_hash ? auth_argon2_blocks(&db->user[i].hash.cost) : 0;
        if (n > most) most = n;
    }
    return most;
}

int auth_login(const struct auth_db *db, const struct auth_params *now, const char *name, size_t namelen,
               const char *pw, size_t n, struct auth_block *mem, size_t nblocks, int *rehash) {
    *rehash = 0;
    if (db->kind != AUTH_DB_FULL || db->unread || !auth_argon2_blocks(now)) return AUTH_EINVAL;
    if (nblocks < auth_login_blocks(db, now)) return AUTH_ESPACE;
    if (n > AUTH_PW_BYTES) return 0;
    /* Without a password to compare with, the same work is done on a
     * stand-in, so the time doesn't say who exists. */
    const struct auth_user *u = auth_db_by_name(db, name, namelen);
    struct auth_phc stand_in = { .cost = *now, .saltlen = AUTH_SALT_LEN, .hashlen = AUTH_HASH_LEN };
    int real = u && u->has_hash && !u->disabled;
    const struct auth_phc *h = real ? &u->hash : &stand_in;
    uint8_t got[AUTH_HASH_MAX];
    int r = hash(h, pw, n, mem, nblocks, got);
    int yes = auth_equal(got, h->hash, h->hashlen) & real;
    auth_wipe(got, sizeof got);
    if (r) return r;
    if (yes) *rehash = auth_needs_rehash(h, now);
    return yes;
}

/* ---- slowing down guesses ----
 * A pair (account, source) has the delay; a source has the lock. So a
 * program that guesses in one session never delays or locks out another. */
int auth_throttle_init(struct auth_throttle *t, struct auth_try *pair, uint32_t npair,
                       struct auth_try *source, uint32_t nsource) {
    if (!npair || nsource < 2) return AUTH_EINVAL;
    memset(pair, 0, npair * sizeof *pair);
    memset(source, 0, nsource * sizeof *source);
    source[0].used = 1;                  /* always the console's */
    source[0].source = AUTH_CONSOLE;
    *t = (struct auth_throttle){ pair, source, npair, nsource, 0 };
    return AUTH_OK;
}

static uint64_t later(uint64_t now, uint64_t by) { return now > UINT64_MAX - by ? UINT64_MAX : now + by; }

/* Names of any kind and length, known or not, count alike. */
static uint64_t account_key(const char *name, size_t n) {
    struct auth_sha256 c;
    uint8_t d[AUTH_SHA256_LEN];
    uint64_t key = 0;
    auth_sha256_init(&c);
    auth_sha256_update(&c, name, n);
    auth_sha256_final(&c, d);
    for (int i = 0; i < 8; i++) key = key << 8 | d[i];
    return key;
}

static struct auth_try *find(struct auth_try *a, uint32_t n, uint64_t source, uint64_t account, uint64_t now) {
    for (uint32_t i = 0; i < n; i++)
        if (a[i].used && a[i].source == source && a[i].account == account) {
            if (now >= a[i].forget) a[i].fails = 0;
            return &a[i];
        }
    return NULL;
}
static int locked(const struct auth_try *s, uint64_t now) { return s->fails >= AUTH_LOCK_FAILS && now < s->until; }

/* A place for a new entry: a free one, else the one with the fewest
 * failures, the oldest of those. Never a locked source's: NULL then. */
static struct auth_try *place(struct auth_try *a, uint32_t n, uint64_t source, uint64_t account, uint64_t now, int sources) {
    struct auth_try *best = NULL;
    for (uint32_t i = sources ? 1 : 0; i < n; i++) {
        if (!a[i].used || now >= a[i].forget) memset(&a[i], 0, sizeof a[i]);
        if (sources && locked(&a[i], now)) continue;
        if (!best || a[i].fails < best->fails || (a[i].fails == best->fails && a[i].forget < best->forget)) best = &a[i];
    }
    if (best) *best = (struct auth_try){ .source = source, .account = account, .used = 1 };
    return best;
}

static uint64_t clock_on(struct auth_throttle *t, uint64_t now) {
    if (now > t->now) t->now = now;      /* never back */
    return t->now;
}

void auth_throttle_end(struct auth_throttle *t, uint64_t source) {
    if (source == AUTH_CONSOLE) return;
    for (uint32_t i = 0; i < t->npair; i++)
        if (t->pair[i].source == source) memset(&t->pair[i], 0, sizeof t->pair[i]);
    for (uint32_t i = 1; i < t->nsource; i++)
        if (t->source[i].source == source) memset(&t->source[i], 0, sizeof t->source[i]);
}

enum auth_gate auth_throttle_ask(struct auth_throttle *t, uint64_t source, const char *name, size_t n,
                                 uint64_t now, uint64_t *wait) {
    now = clock_on(t, now);
    *wait = 0;
    const struct auth_try *s = find(t->source, t->nsource, source, 0, now);
    if (!s) {
        /* A new source while every place is locked waits for the first. */
        uint64_t first = UINT64_MAX;
        for (uint32_t i = 1; i < t->nsource; i++) {
            if (!t->source[i].used || !locked(&t->source[i], now)) first = 0;
            else if (t->source[i].until < first) first = t->source[i].until;
        }
        if (first) {
            *wait = first - now;
            return AUTH_LOCKED;
        }
    } else if (locked(s, now)) {
        *wait = s->until - now;
        return AUTH_LOCKED;
    }
    const struct auth_try *p = find(t->pair, t->npair, source, account_key(name, n), now);
    if (!p || !p->fails || now >= p->until) return AUTH_GO;
    *wait = p->until - now;
    return AUTH_WAIT;
}

void auth_throttle_tell(struct auth_throttle *t, uint64_t source, const char *name, size_t n, uint64_t now, int yes) {
    uint64_t account = account_key(name, n);
    now = clock_on(t, now);
    struct auth_try *p = find(t->pair, t->npair, source, account, now);
    struct auth_try *s = find(t->source, t->nsource, source, 0, now);
    if (yes) {
        /* Forgives this account's failures only: a yes for the guesser's
         * own account must not hide the guesses at others. */
        if (p && s) s->fails -= p->fails < s->fails ? p->fails : s->fails;
        if (p) p->used = p->fails = 0;
        return;
    }
    if (!p) p = place(t->pair, t->npair, source, account, now, 0);
    if (!s) s = place(t->source, t->nsource, source, 0, now, 1);
    p->fails++;
    uint64_t delay = p->fails > 5 ? AUTH_DELAY_MAX : AUTH_SECOND << (p->fails - 1);
    p->until = later(now, delay);
    p->forget = later(p->until, AUTH_FORGET_TIME);
    if (!s) return;
    s->fails++;
    if (s->fails < AUTH_LOCK_FAILS) {
        if (s->forget < p->forget) s->forget = p->forget;    /* the longest delay counts */
        return;
    }
    s->until = s->forget = later(now, AUTH_LOCK_TIME);
    /* After the lock the source starts afresh, and so do its accounts: an
     * older count would let a yes take back failures that came after. */
    for (uint32_t i = 0; i < t->npair; i++)
        if (t->pair[i].used && t->pair[i].source == source && t->pair[i].forget > s->until) t->pair[i].forget = s->until;
}
