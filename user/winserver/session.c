/* One program's side of the protocol (ws.h): its packets are checked and
 * acted on, its objects made, kept and destroyed, its surfaces' states kept.
 * Knows nothing of other programs or of the screen's contents. Our own code.
 *
 * What no part here acts on yet (window states, places, drags, capture, offers
 * and so on) is checked, kept if it is a setting, and passed on (WS_SET,
 * WS_ASK) for the step that does it.
 *
 * Ids. A request about an object that is gone does nothing; one about an id
 * never made ends the connection. All we remember is the highest id used, so an
 * id that was skipped counts as gone too. A thing made of or on something
 * that is gone is gone from the start (a window whose owner is gone just has
 * none). */
#include "ws.h"

static size_t length(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

void session_fail(struct ws *w, struct ws_client *c, uint32_t code, uint32_t op, uint32_t id, const char *why) {
    struct win_fatal f = { .code = code, .op = op, .id = id };
    out_put(w, c, WIN_FATAL, &f, why, length(why), -1);
    c->reading = 0;
    c->over = 1;
}

void session_refuse(struct ws *w, int32_t ch, uint32_t code, const char *why) {
    uint8_t buf[256];
    struct win_writer o;
    struct win_fatal f = { .code = code };
    struct win_piece p = { why, length(why) };
    win_writer_init(&o, buf, sizeof buf, WIN_DIR_EVENT);
    if (win_put(&o, WIN_FATAL, &f, &p, 1, 0, 0) == WIN_C_OK) w->sys->send(w->sys->u, ch, buf, o.len, 0, 0);
}

/* ---- ids and slots ---- */
#define NONE 0xffffffffu

static void ids_init(struct ws_ids *t, struct ws_ref *ref, uint16_t *free, uint16_t max) {
    *t = (struct ws_ids){ .max = max, .ref = ref, .free = free };
}
#define IDS_INIT(t, ref, free) ids_init(t, ref, free, sizeof (ref) / sizeof (ref)[0])

/* Where in t->ref the id is or would be. */
static uint32_t ids_at(const struct ws_ids *t, uint32_t id) {
    uint32_t lo = 0, hi = t->n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (t->ref[mid].id < id) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static uint32_t ids_find(const struct ws_ids *t, uint32_t id) {
    uint32_t i = ids_at(t, id);
    return i < t->n && t->ref[i].id == id ? t->ref[i].slot : NONE;
}

/* The id names nothing any more. Its slot stays taken. */
static void ids_drop(struct ws_ids *t, uint32_t id) {
    uint32_t i = ids_at(t, id);
    for (t->n--; i < t->n; i++) t->ref[i] = t->ref[i + 1];
}

/* ---- all programs together ----
 * What all have of one kind, and of memory, is limited too. The first few of
 * each program (`sure`) are kept for it and never refused; what goes beyond
 * comes from one store for all (`shared`). So one that takes all there is can't
 * keep the others from having a few windows. */
#define SURE_BYTES   (64u << 10)
#define SHARED_BYTES ((16u << 20) - WS_MAX_CLIENTS * SURE_BYTES)
static const struct share { size_t at; uint32_t sure, shared; } shares[] = {
    { offsetof(struct ws_client, surfaces), 16, 4096 - WS_MAX_CLIENTS * 16 },
    { offsetof(struct ws_client, buffers), 32, 8192 - WS_MAX_CLIENTS * 32 },
    { offsetof(struct ws_client, pools), 16, 2048 - WS_MAX_CLIENTS * 16 },   /* mappings: one process may have 4,096 */
    { offsetof(struct ws_client, offers), 1, 64 - WS_MAX_CLIENTS * 1 },
};
static uint32_t beyond(size_t n, uint32_t sure) { return n > sure ? (uint32_t)n - sure : 0; }

/* Whether c, whose t this is, may not have one more in it. */
static int all_taken(const struct ws *w, const struct ws_client *c, const struct ws_ids *t) {
    const struct share *s = shares;
    while ((const uint8_t *)c + s->at != (const uint8_t *)t) s++;
    if (ids_held(t) < s->sure) return 0;
    uint32_t n = 0;
    for (int i = 0; i < w->nclients; i++)
        n += beyond(ids_held((const struct ws_ids *)(const void *)((const uint8_t *)w->client[i] + s->at)), s->sure);
    return n >= s->shared;
}

/* The memory a program's objects, lists and titles have touched. It goes back
 * only with the program: free slots and blocks are used again, by itself. */
static size_t bytes_of(const struct ws_client *c) {
    return c->pools.made * sizeof c->pool[0] + c->buffers.made * sizeof c->buffer[0] +
           c->surfaces.made * sizeof c->surface[0] + c->room.used;
}
/* Whether c may not have more than it ever had. */
static int memory_taken(const struct ws *w, const struct ws_client *c) {
    if (bytes_of(c) < SURE_BYTES) return 0;
    size_t n = 0;
    for (int i = 0; i < w->nclients; i++) n += beyond(bytes_of(w->client[i]), SURE_BYTES);
    return n >= SHARED_BYTES;
}

static void slot_free(struct ws_ids *t, uint32_t slot) { t->free[t->nfree++] = (uint16_t)slot; }

/* A slot for a new object, as the id's; NONE: the program broke a rule. */
static uint32_t ids_new(struct ws *w, struct ws_client *c, struct ws_ids *t, uint32_t op, uint32_t id) {
    if (id <= t->last) {
        session_fail(w, c, WIN_E_ID, op, id, "an id must be higher than those before it");
        return NONE;
    }
    if (ids_held(t) == t->max) {
        session_fail(w, c, WIN_E_LIMIT, op, id, "too many");
        return NONE;
    }
    if (all_taken(w, c, t) || (!t->nfree && memory_taken(w, c))) {
        session_fail(w, c, WIN_E_MEMORY, op, id, "too much for all programs together");
        return NONE;
    }
    uint32_t slot = t->nfree ? t->free[--t->nfree] : t->made++;
    t->last = id;
    t->ref[t->n++] = (struct ws_ref){ id, slot };
    return slot;
}

/* The slot of an object a request names; NONE: there is nothing to do, or it is
 * over with the program. */
static uint32_t look(struct ws *w, struct ws_client *c, const struct ws_ids *t, uint32_t op, uint32_t id) {
    uint32_t slot = ids_find(t, id);
    if (slot == NONE && id > t->last) session_fail(w, c, WIN_E_ID, op, id, "that was never made");
    return slot;
}

struct ws_surface *session_surface(struct ws_client *c, uint32_t id) {
    uint32_t slot = ids_find(&c->surfaces, id);
    return slot == NONE ? 0 : &c->surface[slot];
}

/* ---- a program's room ---- */
void *session_room(struct ws *w, struct ws_client *c, size_t n, uint32_t op, uint32_t id) {
    size_t used = c->room.used;
    void *p = heap_alloc(n, &c->room);
    if (!p) {
        session_fail(w, c, WIN_E_MEMORY, op, id, "too much for one program");
        return 0;
    }
    if (c->room.used != used && memory_taken(w, c)) {
        heap_free(p, &c->room);
        session_fail(w, c, WIN_E_MEMORY, op, id, "too much for all programs together");
        return 0;
    }
    return p;
}

/* *at becomes a copy of these n bytes (none: NULL), what it was is given back.
 * 0: no room left, and it is over with the program. */
static int keep(struct ws *w, struct ws_client *c, uint32_t op, uint32_t id, void **at, const void *from, size_t n) {
    void *p = 0;
    if (n && !(p = session_room(w, c, n, op, id))) return 0;
    if (n) __builtin_memcpy(p, from, n);
    heap_free(*at, &c->room);
    *at = p;
    return 1;
}

/* ---- pools and buffers: who still needs them ---- */
static void pool_unuse(struct ws *w, struct ws_client *c, struct ws_pool *p) {
    if (--p->uses) return;
    w->sys->pool_unmap(w->sys->u, p->at, p->bytes);
    c->pool_bytes -= p->bytes;
    p->at = 0;
    slot_free(&c->pools, (uint32_t)(p - c->pool));
}

static struct ws_buffer *use(struct ws_buffer *b) {
    if (b) b->uses++;
    return b;
}

/* One surface fewer has b. With the last one it is the program's again: it is
 * told once, however often it was committed (decision 035). */
static void unuse(struct ws *w, struct ws_client *c, struct ws_buffer *b) {
    if (!b || --b->uses || !b->owed) return;
    b->owed = 0;
    if (b == c->dying || c->over) return;       /* nobody there who would want to know */
    struct win_id e = { .id = b->id };
    out_put(w, c, WIN_BUFFER_RELEASE, &e, 0, 0, -1);
}

/* ---- the tree of surfaces ---- */
static void link_last(struct ws_surface *s, struct ws_surface *parent) {
    s->parent = parent;
    s->sibling = 0;
    s->prev = parent ? parent->last : 0;
    if (!parent) return;
    if (s->prev) s->prev->sibling = s;
    else parent->child = s;
    parent->last = s;
}

static void unlink(struct ws_surface *s) {
    struct ws_surface *p = s->parent;
    if (!p) return;
    if (s->prev) s->prev->sibling = s->sibling;
    else p->child = s->sibling;
    if (s->sibling) s->sibling->prev = s->prev;
    else p->last = s->prev;
    s->parent = s->prev = s->sibling = 0;
}

/* s, which is linked nowhere, goes in front of `next` on this parent; NULL: at
 * the end. */
static void link_before(struct ws_surface *s, struct ws_surface *parent, struct ws_surface *next) {
    if (!next) {
        link_last(s, parent);
        return;
    }
    s->parent = parent;
    s->sibling = next;
    s->prev = next->prev;
    if (s->prev) s->prev->sibling = s;
    else parent->child = s;
    next->prev = s;
}

/* ---- the end of a surface or a buffer, one change at a time ---- */
static void surface_free(struct ws *w, struct ws_client *c, struct ws_surface *s) {
    void *lists[] = { s->cur.opaque.r, s->cur.input.r, s->cur.damage.r, s->cur.glass.r, s->next.opaque.r, s->next.input.r,
                      s->next.damage.r, s->next.glass.r, s->title, s->areas };
    for (size_t i = 0; i < sizeof lists / sizeof lists[0]; i++) heap_free(lists[i], &c->room);
    unlink(s);
    ids_drop(&c->surfaces, s->id);
    slot_free(&c->surfaces, (uint32_t)(s - c->surface));
    unuse(w, c, s->cur.buffer);
    unuse(w, c, s->next.buffer);
    unuse(w, c, s->cur.glass.mask);
    unuse(w, c, s->next.glass.mask);
    unuse(w, c, s->cursor.buffer);
}

/* c->doomed goes, after everything on it, the deepest first. Windows it owns
 * stay, without an owner. */
static int doom_step(struct ws *w, struct ws_client *c, struct ws_change *ch) {
    if (c->gone) {                              /* everybody has forgotten it by now */
        surface_free(w, c, c->gone);
        if (c->gone == c->doomed) c->doomed = 0;
        c->gone = 0;
    }
    struct ws_surface *s = c->doomed;
    if (!s) return 0;
    while (s->child) {
        s = s->child;
        if (s->role != WIN_ROLE_WINDOW) continue;
        unlink(s);
        s->owner_flags = 0;
        *ch = (struct ws_change){ .kind = WS_SET, .op = WIN_WINDOW_OWNER, .c = c, .s = s };
        return 1;
    }
    c->gone = s;
    *ch = (struct ws_change){ .kind = WS_GONE_SURFACE, .op = c->over ? 0 : WIN_SURFACE_DESTROY, .c = c, .s = s };
    return 1;
}

/* s no longer has b. 1: that is a change to pass on (and there may be more). */
static int take_off(struct ws *w, struct ws_client *c, struct ws_surface *s, struct ws_buffer *b, struct ws_change *ch) {
    struct ws_content *u = &s->cur, *n = &s->next;
    if (n->buffer == b) n->buffer = 0, unuse(w, c, b);           /* what was asked for is now "nothing" */
    if (n->glass.mask == b) n->glass.mask = 0, unuse(w, c, b);
    uint32_t what = 0;
    if (u->buffer == b) u->buffer = 0, unuse(w, c, b), what |= WS_HAS_BUFFER;
    if (u->glass.mask == b) u->glass.mask = 0, unuse(w, c, b), what |= WS_HAS_GLASS;
    if (what) {
        heap_free(u->damage.r, &c->room);
        u->damage = (struct ws_rects){ .all = 1 };
        u->what = what;
        u->configure = 0;
        *ch = (struct ws_change){ .kind = WS_COMMIT, .op = WIN_BUFFER_DESTROY, .c = c, .s = s };
        return 1;
    }
    if (s->cursor.buffer != b) return 0;
    s->cursor.buffer = 0;
    unuse(w, c, b);
    *ch = (struct ws_change){ .kind = WS_SET, .op = WIN_CURSOR_IMAGE, .c = c, .s = s };
    return 1;
}

static int dying_step(struct ws *w, struct ws_client *c, struct ws_change *ch) {
    struct ws_buffer *b = c->dying;
    if (!b) return 0;
    while (b->uses) {                           /* so there is a surface that has it, further on */
        if (take_off(w, c, &c->surface[c->surfaces.ref[c->dying_at].slot], b, ch)) return 1;
        c->dying_at++;
    }
    pool_unuse(w, c, b->pool);
    slot_free(&c->buffers, (uint32_t)(b - c->buffer));
    c->dying = 0;
    return 0;
}

/* ---- a program comes and goes ---- */
struct ws_client *session_new(struct ws *w, int32_t ch, int32_t pid) {
    struct ws_client *c = w->sys->pages(w->sys->u, WS_CLIENT_BYTES);
    if (!c) return 0;
    c->ch = ch;
    c->pid = pid;
    IDS_INIT(&c->pools, c->pool_ref, c->pool_free);
    IDS_INIT(&c->buffers, c->buffer_ref, c->buffer_free);
    IDS_INIT(&c->surfaces, c->surface_ref, c->surface_free);
    IDS_INIT(&c->offers, c->offer_ref, c->offer_free);
    size_t used = (sizeof *c + 15) & ~(size_t)15;
    heap_init(&c->room, (uint8_t *)c + used, WS_CLIENT_BYTES - used);
    out_init(c);
    return c;
}

int session_unmake(struct ws *w, struct ws_client *c, struct ws_change *ch) {
    c->reading = 0;
    c->over = 1;
    while (!doom_step(w, c, ch)) {
        if (!c->surfaces.n) return 0;
        c->doomed = &c->surface[c->surfaces.ref[c->surfaces.n - 1].slot];
    }
    return 1;
}

void session_free(struct ws *w, struct ws_client *c) {
    const struct ws_sys *s = w->sys;
    out_drop(w, c);
    for (uint32_t i = 0; i < c->pools.made; i++)
        if (c->pool[i].at) s->pool_unmap(s->u, c->pool[i].at, c->pool[i].bytes);
    if (c->state) s->state_free(s->u, c->state);
    s->close(s->u, c->ch);
    s->pages_free(s->u, c, WS_CLIENT_BYTES);
}

/* ---- requests: the connection ---- */
static void hello(struct ws *w, struct ws_client *c, const struct win_record *rec) {
    const struct win_hello *q = &rec->f.hello;
    if (c->hello) {
        session_fail(w, c, WIN_E_ORDER, WIN_HELLO, 0, "HELLO comes once");
        return;
    }
    if (q->version_min > WIN_VERSION) {         /* 1 is the lowest there is, so max can't be too low */
        session_fail(w, c, WIN_E_VERSION, WIN_HELLO, 0, "this server speaks version 1");
        return;
    }
    int32_t fd;
    if (w->sys->state_new(w->sys->u, &c->state, &fd) != WS_OK) {
        c->state = 0;
        session_fail(w, c, WIN_E_MEMORY, WIN_HELLO, 0, "no memory");
        return;
    }
    c->hello = 1;
    c->activation = q->activation;
    __builtin_memcpy(c->app, rec->tail, rec->tail_len);          /* at most WIN_MAX_NAME; the NUL is there */
    struct win_welcome a = { .version = WIN_VERSION, .state_bytes = sizeof(struct win_state),
                             .max_surfaces = WIN_MAX_SURFACES, .max_buffers = WIN_MAX_BUFFERS,
                             .max_pools = WIN_MAX_POOLS, .max_offers = WIN_MAX_OFFERS,
                             .max_pool_bytes = WS_MAX_POOL_BYTES };
    out_put(w, c, WIN_WELCOME, &a, 0, 0, fd);
    out_put(w, c, WIN_SETTINGS, &w->settings, 0, 0, -1);
    out_put(w, c, WIN_OUTPUT, &w->output, w->screen.name, length(w->screen.name), -1);
}

/* ---- requests: memory ---- */
static void pool_create(struct ws *w, struct ws_client *c, const struct win_pool_create *q, int32_t fd) {
    if (q->bytes > WS_MAX_POOL_BYTES - c->pool_bytes) {
        session_fail(w, c, WIN_E_LIMIT, WIN_POOL_CREATE, q->id, "too much shared memory");
        return;
    }
    uint32_t slot = ids_new(w, c, &c->pools, WIN_POOL_CREATE, q->id);
    if (slot == NONE) return;
    struct ws_pool *p = &c->pool[slot];
    *p = (struct ws_pool){ .bytes = q->bytes, .uses = 1 };
    int r = w->sys->pool_map(w->sys->u, fd, q->bytes, &p->at);
    if (r != WS_OK) {
        p->at = 0;
        session_fail(w, c, r == WS_NOMEM ? WIN_E_MEMORY : WIN_E_FORMAT, WIN_POOL_CREATE, q->id,
                     r == WS_NOMEM ? "no memory" : "not a shared-memory object of that size");
        return;
    }
    c->pool_bytes += q->bytes;
}

static void pool_destroy(struct ws *w, struct ws_client *c, uint32_t id) {
    uint32_t slot = look(w, c, &c->pools, WIN_POOL_DESTROY, id);
    if (slot == NONE) return;
    ids_drop(&c->pools, id);
    pool_unuse(w, c, &c->pool[slot]);
}

static void buffer_create(struct ws *w, struct ws_client *c, const struct win_buffer_create *q) {
    uint32_t slot = ids_new(w, c, &c->buffers, WIN_BUFFER_CREATE, q->id);
    if (slot == NONE) return;
    uint32_t at = look(w, c, &c->pools, WIN_BUFFER_CREATE, q->pool);
    if (at == NONE) {                           /* gone from the start */
        ids_drop(&c->buffers, q->id);
        slot_free(&c->buffers, slot);
        return;
    }
    struct ws_pool *p = &c->pool[at];
    if (!win_buffer_fits(q->offset, q->stride, q->h_px, p->bytes)) {
        session_fail(w, c, WIN_E_FORMAT, WIN_BUFFER_CREATE, q->id, "the buffer is not inside its pool");
        return;
    }
    p->uses++;
    c->buffer[slot] = (struct ws_buffer){ .id = q->id, .w = q->w, .h = q->h_px, .stride = q->stride, .format = q->format,
                                          .at = p->at + q->offset, .pool = p };
}

static void buffer_destroy(struct ws *w, struct ws_client *c, uint32_t id) {
    uint32_t slot = look(w, c, &c->buffers, WIN_BUFFER_DESTROY, id);
    if (slot == NONE) return;
    ids_drop(&c->buffers, id);
    c->dying = &c->buffer[slot];                /* dying_step does the rest */
    c->dying_at = 0;
}

/* The buffer a request names (0: none). 0: there is nothing to do. */
static int buffer_named(struct ws *w, struct ws_client *c, uint32_t op, uint32_t id, struct ws_buffer **b) {
    *b = 0;
    if (!id) return 1;
    uint32_t slot = look(w, c, &c->buffers, op, id);
    if (slot == NONE) return 0;
    *b = &c->buffer[slot];
    return 1;
}

/* ---- requests: surfaces ---- */
uint32_t session_serial(struct ws_client *c) {
    if (!++c->serial) c->serial = 1;            /* 0 says "none" */
    return c->serial;
}

void session_configure(struct ws *w, struct ws_surface *s) {
    const struct ws_edges *f = &s->want.frame;
    if (!++s->configure) s->configure = 1;
    struct win_configure e = { .surface = s->id, .serial = s->configure, .r = s->want.r, .states = s->want.states,
                               .scale = w->scene.scale, .output = WS_OUTPUT_ID,
                               .left = f->left, .top = f->top, .right = f->right, .bottom = f->bottom };
    out_put(w, s->client, WIN_CONFIGURE, &e, 0, 0, -1);
}

static struct ws_surface *surface_create(struct ws *w, struct ws_client *c, const struct win_surface_create *q) {
    struct ws_surface *parent = 0;
    if (q->parent) {
        uint32_t at = look(w, c, &c->surfaces, WIN_SURFACE_CREATE, q->parent);
        if (at != NONE) parent = &c->surface[at];
        if (parent && (parent->role == WIN_ROLE_ICON || (q->role == WIN_ROLE_WINDOW && parent->role != WIN_ROLE_WINDOW)))
            session_fail(w, c, WIN_E_ROLE, WIN_SURFACE_CREATE, q->parent, "that can't be on this kind of surface");
        if (c->over) return 0;
    }
    uint32_t slot = ids_new(w, c, &c->surfaces, WIN_SURFACE_CREATE, q->id);
    if (slot == NONE) return 0;
    struct ws_surface *s = &c->surface[slot];
    if (q->parent && !parent && q->role != WIN_ROLE_WINDOW) {   /* gone from the start */
        ids_drop(&c->surfaces, q->id);
        slot_free(&c->surfaces, slot);
        return 0;
    }
    *s = (struct ws_surface){ .id = q->id, .role = q->role, .client = c, .cur.input.all = 1 };
    s->set.level = WIN_LEVEL_NORMAL;
    s->set.opacity = 65535;
    s->set.frame = WIN_FRAME_FULL;
    link_last(s, parent);
    return s;
}

static void attach(struct ws *w, struct ws_client *c, struct ws_surface *s, const struct win_attach *q) {
    struct ws_content *n = &s->next;
    struct ws_buffer *b;
    if (!buffer_named(w, c, WIN_ATTACH, q->buffer, &b)) return;
    use(b);
    unuse(w, c, n->buffer);                     /* one asked for before, and never committed */
    n->buffer = b;
    n->scale = q->scale;
    n->src = q->src;
    n->dst_w = q->dst_w;
    n->dst_h = q->dst_h;
    n->what |= WS_HAS_BUFFER;
}

/* `to` becomes the request's list, or gets it added. More than one request may
 * hold isn't worth keeping apart: that is the whole surface. */
static void rects(struct ws *w, struct ws_client *c, struct ws_rects *to, int add) {
    const struct win_record *rec = &c->rec;
    const struct win_rects *q = &rec->f.rects;
    uint32_t had = add ? to->n : 0;
    int all = q->all || (add && to->all) || had + q->count > WIN_MAX_RECTS;
    uint32_t n = all ? 0 : had + q->count;
    struct win_rect r[WIN_MAX_RECTS];
    if (n && had) __builtin_memcpy(r, to->r, had * sizeof r[0]);
    if (n && q->count) __builtin_memcpy(r + had, rec->tail, q->count * sizeof r[0]);
    void *at = to->r;
    if (!keep(w, c, rec->op, q->surface, &at, r, n * sizeof r[0])) return;
    *to = (struct ws_rects){ at, n, all };
}

static void glass(struct ws *w, struct ws_client *c, struct ws_surface *s) {
    const struct win_glass_set *q = &c->rec.f.glass_set;
    struct ws_glass *g = &s->next.glass;
    struct ws_buffer *b;
    if (!buffer_named(w, c, WIN_GLASS, q->mask, &b)) return;
    if (b && b->format != WIN_A8) {
        session_fail(w, c, WIN_E_FORMAT, WIN_GLASS, q->mask, "a mask is an A8 buffer");
        return;
    }
    void *at = g->r;
    if (!keep(w, c, WIN_GLASS, s->id, &at, c->rec.tail, q->count * sizeof g->r[0])) return;
    use(b);
    unuse(w, c, g->mask);
    *g = (struct ws_glass){ at, q->count, b };
    s->next.what |= WS_HAS_GLASS;
}

/* Next to `above`: a sibling, or the parent itself. */
static void sub_place(struct ws *w, struct ws_client *c, struct ws_surface *s, const struct win_sub_place *q) {
    uint32_t slot = look(w, c, &c->surfaces, WIN_SUB_PLACE, q->above);
    if (slot == NONE) return;
    struct ws_surface *t = &c->surface[slot], *p = s->parent, *next;
    if (t == s || (t != p && (t->parent != p || t->role != WIN_ROLE_SUB))) {
        session_fail(w, c, WIN_E_ROLE, WIN_SUB_PLACE, q->above, "not a surface beside it");
        return;
    }
    s->next_x = q->x;
    s->next_y = q->y;
    unlink(s);
    if (t != p) {
        s->under = t->under;
        next = q->below ? t : t->sibling;
    } else {                                    /* between those under the parent and those above it */
        s->under = q->below != 0;
        next = p->child;
        while (next && next->under) next = next->sibling;
    }
    link_before(s, p, next);
}

static void frame(struct ws *w, struct ws_client *c, struct ws_surface *s, const struct win_frame *q) {
    uint32_t n = s->nframes + s->nasked;
    if (n == WIN_MAX_FRAMES) {
        session_fail(w, c, WIN_E_LIMIT, WIN_FRAME, s->id, "too many frames asked for");
        return;
    }
    s->frame[n] = (struct ws_token){ q->token, q->want, 0 };
    s->nasked++;
}

void session_answered(struct ws_surface *s, uint32_t i) {
    uint32_t n = s->nframes-- + s->nasked - 1;
    for (; i < n; i++) s->frame[i] = s->frame[i + 1];
}

static void move_rects(struct ws_client *c, struct ws_rects *to, struct ws_rects *from) {
    heap_free(to->r, &c->room);
    *to = *from;
    *from = (struct ws_rects){ 0 };
}

static void commit(struct ws *w, struct ws_client *c, struct ws_surface *s, const struct win_commit *q) {
    struct ws_content *u = &s->cur, *n = &s->next;
    struct ws_buffer *shown = 0, *mask = 0;
    s->commits++;
    u->what = n->what;
    n->what = 0;
    if (u->what & WS_HAS_BUFFER) {
        shown = u->buffer;
        u->buffer = n->buffer;
        u->scale = n->scale;
        u->src = n->src;
        u->dst_w = n->dst_w;
        u->dst_h = n->dst_h;
        n->buffer = 0;
        if (u->buffer) u->buffer->owed = 1;
    }
    if (u->what & WS_HAS_OPAQUE) move_rects(c, &u->opaque, &n->opaque);
    if (u->what & WS_HAS_INPUT) move_rects(c, &u->input, &n->input);
    if (u->what & WS_HAS_GLASS) {
        heap_free(u->glass.r, &c->room);
        mask = u->glass.mask;
        u->glass = n->glass;
        n->glass = (struct ws_glass){ 0 };
        if (u->glass.mask) u->glass.mask->owed = 1;
    }
    move_rects(c, &u->damage, &n->damage);
    /* Only one this surface was sent, and none from before its last answer. */
    u->configure = (int32_t)(q->configure - s->configure) <= 0 && (int32_t)(q->configure - s->answered) >= 0 ? q->configure : 0;
    if (u->configure) s->answered = u->configure;
    for (; s->nasked; s->nasked--) s->frame[s->nframes++].commit = s->commits;
    /* The places of the subs on it. */
    int32_t z = 0;                              /* those under it come first in the list */
    for (struct ws_surface *k = s->child; k; k = k->sibling) z -= k->role == WIN_ROLE_SUB && k->under;
    for (struct ws_surface *k = s->child; k; k = k->sibling) {
        if (k->role != WIN_ROLE_SUB) continue;
        k->x = k->next_x;
        k->y = k->next_y;
        k->z = k->under ? z++ : ++z;
    }
    /* The ones it replaces are never read again: composing reads `cur` only, and
     * has finished whenever a packet is handled. */
    unuse(w, c, shown);
    unuse(w, c, mask);
}

/* ---- requests: settings ---- */
/* The smaller limit gives way to the one set last. */
static void window_set(struct ws_surface *s, const struct win_window_set *q) {
    struct win_window_set *t = &s->set;
    if (q->what & WIN_SET_MIN) {
        t->min_w = q->min_w, t->min_h = q->min_h;
        if (t->max_w && t->max_w < t->min_w) t->max_w = t->min_w;
        if (t->max_h && t->max_h < t->min_h) t->max_h = t->min_h;
    }
    if (q->what & WIN_SET_MAX) {
        t->max_w = q->max_w, t->max_h = q->max_h;
        if (t->max_w && t->min_w > t->max_w) t->min_w = t->max_w;
        if (t->max_h && t->min_h > t->max_h) t->min_h = t->max_h;
    }
    if (q->what & WIN_SET_LEVEL) t->level = q->level;
    if (q->what & WIN_SET_OPACITY) t->opacity = q->opacity;
    if (q->what & WIN_SET_FLAGS) t->flags = q->flags;
    if (q->what & WIN_SET_FRAME) t->frame = q->frame;
}

static int owner(struct ws *w, struct ws_client *c, struct ws_surface *s, const struct win_window_owner *q) {
    struct ws_surface *o = 0;
    if (q->owner) {
        uint32_t slot = look(w, c, &c->surfaces, WIN_WINDOW_OWNER, q->owner);
        if (slot == NONE) return 0;
        o = &c->surface[slot];
        if (o->role != WIN_ROLE_WINDOW) {
            session_fail(w, c, WIN_E_ROLE, WIN_WINDOW_OWNER, q->owner, "an owner is a window");
            return 0;
        }
        for (const struct ws_surface *k = o; k; k = k->parent)
            if (k == s) {
                session_fail(w, c, WIN_E_FORMAT, WIN_WINDOW_OWNER, q->owner, "a circle of owners");
                return 0;
            }
    }
    unlink(s);
    link_last(s, o);
    s->owner_flags = o ? q->flags : 0;
    return 1;
}

static int cursor_image(struct ws *w, struct ws_client *c, struct ws_surface *s, const struct win_cursor_image *q) {
    struct ws_buffer *b, *old = s->cursor.buffer;
    if (!buffer_named(w, c, WIN_CURSOR_IMAGE, q->buffer, &b)) return 0;
    if (use(b)) b->owed = 1;                    /* there is no COMMIT for it: it is in use at once */
    s->cursor.buffer = b;
    s->cursor.scale = q->scale;
    s->cursor.hot_x = q->hot_x;
    s->cursor.hot_y = q->hot_y;
    unuse(w, c, old);
    return 1;
}

/* A setting of s: 1: it holds, and the others are told. */
static int setting(struct ws *w, struct ws_client *c, struct ws_surface *s) {
    const struct win_record *rec = &c->rec;
    const union win_fixed *f = &rec->f;
    void *at;
    switch (rec->op) {
    case WIN_WINDOW_SET: window_set(s, &f->window_set); return 1;
    case WIN_WINDOW_TITLE:
        at = s->title;
        if (!keep(w, c, rec->op, s->id, &at, rec->tail, rec->tail_len)) return 0;
        s->title = at;
        s->title_len = rec->tail_len;
        return 1;
    case WIN_WINDOW_AREAS:
        at = s->areas;
        if (!keep(w, c, rec->op, s->id, &at, rec->tail, f->areas.count * sizeof s->areas[0])) return 0;
        s->areas = at;
        s->nareas = f->areas.count;
        return 1;
    case WIN_WINDOW_OWNER: return owner(w, c, s, &f->window_owner);
    case WIN_POPUP_PLACE: s->popup = f->popup_place; return 1;
    case WIN_CURSOR: s->cursor.shape = f->cursor.shape; return 1;
    default: return cursor_image(w, c, s, &f->cursor_image);
    }
}

/* ---- packets ---- */
/* Requests that name a surface first. role: what it has to be, or 0. kind: what
 * the other parts get; 0: this file does it. */
static const struct about { uint16_t op; uint8_t role, kind; } about[] = {
    { WIN_SURFACE_DESTROY, 0, 0 }, { WIN_ATTACH, 0, 0 }, { WIN_DAMAGE, 0, 0 }, { WIN_OPAQUE, 0, 0 },
    { WIN_INPUT_AREA, 0, 0 }, { WIN_GLASS, 0, 0 }, { WIN_SUB_PLACE, WIN_ROLE_SUB, 0 }, { WIN_COMMIT, 0, WS_COMMIT },
    { WIN_FRAME, 0, 0 },
    { WIN_WINDOW_SET, WIN_ROLE_WINDOW, WS_SET }, { WIN_WINDOW_TITLE, WIN_ROLE_WINDOW, WS_SET },
    { WIN_WINDOW_AREAS, WIN_ROLE_WINDOW, WS_SET }, { WIN_WINDOW_OWNER, WIN_ROLE_WINDOW, WS_SET },
    { WIN_POPUP_PLACE, WIN_ROLE_POPUP, WS_SET }, { WIN_CURSOR, 0, WS_SET }, { WIN_CURSOR_IMAGE, 0, WS_SET },
    { WIN_WINDOW_STATE, WIN_ROLE_WINDOW, WS_ASK }, { WIN_WINDOW_PLACE, WIN_ROLE_WINDOW, WS_ASK },
    { WIN_WINDOW_ORDER, WIN_ROLE_WINDOW, WS_ASK }, { WIN_WINDOW_DRAG, WIN_ROLE_WINDOW, WS_ASK },
    { WIN_WINDOW_ACTIVATE, WIN_ROLE_WINDOW, WS_ASK }, { WIN_WINDOW_ICON, WIN_ROLE_WINDOW, WS_ASK },
    { WIN_WINDOW_ATTENTION, WIN_ROLE_WINDOW, WS_ASK }, { WIN_MENU, WIN_ROLE_WINDOW, WS_ASK },
    { WIN_POINTER_CAPTURE, 0, WS_ASK }, { WIN_POINTER_LOCK, 0, WS_ASK }, { WIN_POINTER_WARP, 0, WS_ASK },
    { WIN_TEXT_STATE, 0, WS_ASK }, { WIN_DRAG_BEGIN, 0, WS_ASK },
};

/* The second surface a request names. 0: there is nothing to do. */
static int other(struct ws *w, struct ws_client *c, uint32_t id, uint32_t role, struct ws_surface **o) {
    if (!id) return 1;
    uint32_t slot = look(w, c, &c->surfaces, c->rec.op, id);
    if (slot == NONE) return 0;
    *o = &c->surface[slot];
    if ((*o)->role == role) return 1;
    session_fail(w, c, WIN_E_ROLE, c->rec.op, id, "a surface of another kind");
    return 0;
}

/* A request about a surface: 1: *ch is to be passed on. */
static int about_surface(struct ws *w, struct ws_client *c, const struct about *a, struct ws_change *ch) {
    const union win_fixed *f = &c->rec.f;
    struct ws_surface *s = 0;
    if (f->id.id || a->op != WIN_MENU) {        /* a MENU may be for all windows */
        uint32_t slot = look(w, c, &c->surfaces, a->op, f->id.id);
        if (slot == NONE) return 0;
        s = &c->surface[slot];
        if (a->role && s->role != a->role) {
            session_fail(w, c, WIN_E_ROLE, a->op, s->id, "a surface of another kind");
            return 0;
        }
    }
    *ch = (struct ws_change){ .kind = a->kind, .op = a->op, .c = c, .s = s, .rec = &c->rec };
    switch (a->op) {
    case WIN_SURFACE_DESTROY: c->doomed = s; break;
    case WIN_ATTACH: attach(w, c, s, &f->attach); break;
    case WIN_DAMAGE: rects(w, c, &s->next.damage, 1); break;
    case WIN_OPAQUE: rects(w, c, &s->next.opaque, 0); s->next.what |= WS_HAS_OPAQUE; break;
    case WIN_INPUT_AREA: rects(w, c, &s->next.input, 0); s->next.what |= WS_HAS_INPUT; break;
    case WIN_GLASS: glass(w, c, s); break;
    case WIN_SUB_PLACE: sub_place(w, c, s, &f->sub_place); break;
    case WIN_COMMIT: commit(w, c, s, &f->commit); return 1;
    case WIN_FRAME: frame(w, c, s, &f->frame); break;
    case WIN_WINDOW_ORDER: return other(w, c, f->window_order.other, WIN_ROLE_WINDOW, &ch->other);
    case WIN_DRAG_BEGIN:
        return look(w, c, &c->offers, a->op, f->drag_begin.offer) != NONE &&
               other(w, c, f->drag_begin.icon, WIN_ROLE_ICON, &ch->other);
    default: return a->kind == WS_ASK || setting(w, c, s);
    }
    return 0;
}

void session_packet(struct ws *w, struct ws_client *c) {
    const struct ws_msg *m = &w->msg;
    c->reading = 0;
    if (m->pid != c->pid) {
        session_fail(w, c, WIN_E_ORDER, 0, 0, "a packet from another process");
        return;
    }
    win_reader_init(&c->in, WIN_DIR_REQUEST, m->buf, m->len, m->fds, m->nfds);
    int r = win_check_packet(&c->in);
    if (r != WIN_C_OK) session_fail(w, c, (uint32_t)r, c->in.err_op, c->in.err_id, "a packet that breaks the rules");
    else c->reading = 1;
}

int32_t session_take_fd(struct ws *w, const struct win_record *rec) {
    if (!rec->nfds) return -1;
    int32_t *at = &w->msg.fds[rec->fds - w->msg.fds], fd = *at;
    *at = -1;
    return fd;
}

/* Of an offer this file knows the id alone. 1: the request is to be passed on. */
static int offer(struct ws *w, struct ws_client *c, uint32_t op, uint32_t id) {
    if (op == WIN_OFFER_CREATE) return ids_new(w, c, &c->offers, op, id) != NONE;
    if (!id) return 1;                          /* CLIPBOARD_SET: nothing in it */
    uint32_t slot = look(w, c, &c->offers, op, id);
    if (slot == NONE) return 0;
    if (op == WIN_OFFER_DESTROY) {
        ids_drop(&c->offers, id);
        slot_free(&c->offers, slot);
    }
    return 1;
}

/* One request: 1: *ch is to be passed on. */
static int request(struct ws *w, struct ws_client *c, struct ws_change *ch) {
    const struct win_record *rec = &c->rec;
    const union win_fixed *f = &rec->f;
    switch (rec->op) {
    case WIN_HELLO: hello(w, c, rec); return 0;
    case WIN_SYNC: out_put(w, c, WIN_DONE, &f->token, 0, 0, -1); return 0;
    case WIN_PONG: c->pong = f->token.token; return 0;
    case WIN_POOL_CREATE: pool_create(w, c, &f->pool_create, rec->fds[0]); return 0;
    case WIN_POOL_DESTROY: pool_destroy(w, c, f->id.id); return 0;
    case WIN_BUFFER_CREATE: buffer_create(w, c, &f->buffer_create); return 0;
    case WIN_BUFFER_DESTROY: buffer_destroy(w, c, f->id.id); return 0;
    case WIN_SURFACE_CREATE:
        *ch = (struct ws_change){ .kind = WS_NEW, .op = rec->op, .c = c, .s = surface_create(w, c, &f->surface_create) };
        return ch->s != 0;
    }
    for (size_t i = 0; i < sizeof about / sizeof about[0]; i++)
        if (about[i].op == rec->op) return about_surface(w, c, &about[i], ch);
    *ch = (struct ws_change){ .kind = WS_ASK, .op = rec->op, .c = c, .rec = rec };
    if (rec->op == WIN_OFFER_CREATE || rec->op == WIN_OFFER_DESTROY || rec->op == WIN_CLIPBOARD_SET)
        return offer(w, c, rec->op, f->id.id);
    return 1;                                   /* the others name the server's own ids */
}

int session_step(struct ws *w, struct ws_client *c, struct ws_change *ch) {
    for (;;) {
        if (doom_step(w, c, ch) || dying_step(w, c, ch)) return 1;
        if (!c->reading || c->over) return 0;
        if (win_next(&c->in, &c->rec) != WIN_C_OK) {
            c->reading = 0;                     /* the end: it was checked before */
            return 0;
        }
        if (!c->hello && c->rec.op != WIN_HELLO) {
            session_fail(w, c, WIN_E_ORDER, c->rec.op, 0, "HELLO comes first");
            return 0;
        }
        if (request(w, c, ch)) return 1;
    }
}
