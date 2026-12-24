/* Packet buffers (N0, decision 031): a view on a reference-counted store,
 * taken from a pool with a byte limit. What counts is what the host's
 * allocator really gives up for a block (net_env.size), so the limit bounds
 * memory and not wishes. The counts are atomic, so a driver may free a
 * buffer outside the stack's lock. Our own code. */
#include "internal.h"

struct pb_store {
    struct net_pool *pool;
    uint32_t refs, cap;
    uint8_t bytes[];
};

void pb_pool_init(struct net_pool *p, const struct net_env *env, size_t limit)
{
    p->env = env;
    p->limit = limit;
    p->used = 0;
    p->live = 0;
    p->failed = 0;
}

static size_t cost(const struct net_pool *p, size_t n) { return p->env->size ? p->env->size(p->env->ctx, n) : n; }

/* n bytes from the pool, or NULL when the limit (less what is to stay
 * free) or the allocator says no. */
static void *take(struct net_pool *p, size_t n, size_t keep)
{
    void *m = NULL;
    size_t limit = keep < p->limit ? p->limit - keep : 0;
    size_t c = cost(p, n);
    size_t before = __atomic_fetch_add(&p->used, c, __ATOMIC_RELAXED);
    if (before <= limit && c <= limit - before)
        m = p->env->alloc(p->env->ctx, n);
    if (!m) {
        __atomic_fetch_sub(&p->used, c, __ATOMIC_RELAXED);
        __atomic_fetch_add(&p->failed, 1, __ATOMIC_RELAXED);
    }
    return m;
}

static void give(struct net_pool *p, void *m, size_t n)
{
    p->env->free(p->env->ctx, m, n);
    __atomic_fetch_sub(&p->used, cost(p, n), __ATOMIC_RELAXED);
}

#ifdef C2O_NET_TCP
void *pb_raw_take(struct net_pool *p, size_t n, size_t keep) { return take(p, n, keep); }
void pb_raw_give(struct net_pool *p, void *m, size_t n) { give(p, m, n); }
size_t pb_raw_cost(const struct net_pool *p, size_t n) { return cost(p, n); }
#endif

static struct pbuf *view(struct net_pool *p, struct pb_store *s)
{
    struct pbuf *b = take(p, sizeof(*b), 0);
    if (!b)
        return NULL;
    memset(b, 0, sizeof(*b));
    b->store = s;
    __atomic_fetch_add(&p->live, 1, __ATOMIC_RELAXED);
    return b;
}

struct pbuf *pb_alloc_keep(struct net_pool *p, uint32_t headroom, uint32_t len, uint32_t tailroom, size_t keep)
{
    if (headroom > PB_MAX || len > PB_MAX - headroom || tailroom > PB_MAX - headroom - len) {
        __atomic_fetch_add(&p->failed, 1, __ATOMIC_RELAXED);
        return NULL;
    }
    uint32_t cap = headroom + len + tailroom;
    struct pb_store *s = take(p, sizeof(*s) + cap, keep);
    if (!s)
        return NULL;
    memset(s, 0, sizeof(*s) + cap);
    s->pool = p;
    s->refs = 1;
    s->cap = cap;
    struct pbuf *b = view(p, s);
    if (!b) {
        give(p, s, sizeof(*s) + cap);
        return NULL;
    }
    b->data = s->bytes + headroom;
    b->len = len;
    return b;
}

struct pbuf *pb_alloc(struct net_pool *p, uint32_t headroom, uint32_t len, uint32_t tailroom)
{
    return pb_alloc_keep(p, headroom, len, tailroom, 0);
}

struct pbuf *pb_clone(struct pbuf *b)
{
    struct pbuf *c = view(b->store->pool, b->store);
    if (!c)
        return NULL;
    __atomic_fetch_add(&b->store->refs, 1, __ATOMIC_RELAXED);
    c->data = b->data;
    c->len = b->len;
    return c;
}

struct pbuf *pb_carve(struct pbuf *b, const void *from, uint32_t n)
{
    struct pbuf *c = n <= pb_tailroom(b) ? view(b->store->pool, b->store) : NULL;
    if (!c)
        return NULL;
    __atomic_fetch_add(&b->store->refs, 1, __ATOMIC_RELAXED);
    c->data = b->data + b->len;
    c->len = n;
    b->len += n;
    memcpy(c->data, from, n);
    return c;
}

struct pbuf *pb_copy(struct net_pool *p, const struct pbuf *b, uint32_t headroom)
{
    struct pbuf *c = pb_alloc(p, headroom, b->len, 0);
    if (c && b->len)
        memcpy(c->data, b->data, b->len);
    return c;
}

void pb_free(struct pbuf *b)
{
    if (!b)
        return;
    struct pb_store *s = b->store;
    struct net_pool *p = s->pool;
    give(p, b, sizeof(*b));
    __atomic_fetch_sub(&p->live, 1, __ATOMIC_RELAXED);
    if (__atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL) == 0)
        give(p, s, sizeof(*s) + s->cap);
}

void pb_free_chain(struct pbuf *b)
{
    while (b) {
        struct pbuf *next = b->frag;
        pb_free(b);
        b = next;
    }
}

int pb_shared(const struct pbuf *b) { return __atomic_load_n(&b->store->refs, __ATOMIC_ACQUIRE) > 1; }
uint32_t pb_headroom(const struct pbuf *b) { return (uint32_t)(b->data - b->store->bytes); }
uint32_t pb_tailroom(const struct pbuf *b) { return b->store->cap - pb_headroom(b) - b->len; }
size_t pb_view_cost(const struct net_pool *p) { return cost(p, sizeof(struct pbuf)); }
size_t pb_cost(const struct net_pool *p, uint32_t cap)
{
    return pb_view_cost(p) + cost(p, sizeof(struct pb_store) + cap);
}
size_t pb_charge(const struct pbuf *b) { return pb_cost(b->store->pool, b->store->cap); }

uint8_t *pb_push(struct pbuf *b, uint32_t n)
{
    if (pb_shared(b) || n > pb_headroom(b))
        return NULL;
    b->data -= n;
    b->len += n;
    return b->data;
}

uint8_t *pb_put(struct pbuf *b, uint32_t n)
{
    if (pb_shared(b) || n > pb_tailroom(b))
        return NULL;
    uint8_t *end = b->data + b->len;
    b->len += n;
    return end;
}

int pb_pull(struct pbuf *b, uint32_t n)
{
    if (n > b->len)
        return NET_EINVAL;
    b->data += n;
    b->len -= n;
    return NET_OK;
}

int pb_trim(struct pbuf *b, uint32_t len)
{
    if (len > b->len)
        return NET_EINVAL;
    b->len = len;
    return NET_OK;
}
