/* Packet buffers and checksums. Our own code. */
#include "net_test.h"

static void test_pbuf(void)
{
    struct tenv e;
    tenv_init(&e);
    struct net_pool p;
    pb_pool_init(&p, &e.env, 4096);
    struct pbuf *b = pb_alloc(&p, 16, 100, 8);
    CHECK(b != NULL);
    CHECK(b->len == 100 && pb_headroom(b) == 16 && pb_tailroom(b) == 8);
    CHECK(!b->next && !b->frag);
    int zero = 1;
    for (int i = -16; i < 108; i++)
        zero &= b->data[i] == 0;
    CHECK(zero);
    CHECK(p.live == 1 && p.used == pb_charge(b) && p.used >= 124);

    CHECK(pb_push(b, 17) == NULL);
    CHECK(b->len == 100);
    uint8_t *h = pb_push(b, 16);
    CHECK(h == b->data && b->len == 116 && pb_headroom(b) == 0);
    CHECK(pb_push(b, 1) == NULL);
    CHECK(pb_put(b, 9) == NULL);
    uint8_t *t = pb_put(b, 8);
    CHECK(t == b->data + 116 && b->len == 124 && pb_tailroom(b) == 0);
    CHECK(pb_pull(b, 125) != 0 && b->len == 124);
    CHECK(pb_pull(b, 24) == 0 && b->len == 100 && pb_headroom(b) == 24);
    CHECK(pb_trim(b, 101) != 0 && b->len == 100);
    CHECK(pb_trim(b, 90) == 0 && b->len == 90 && pb_tailroom(b) == 10);
    CHECK(pb_put(b, UINT32_MAX) == NULL && pb_push(b, UINT32_MAX) == NULL);

    b->data[0] = 7;
    struct pbuf *c = pb_clone(b);
    CHECK(c && c->data == b->data && c->len == 90);
    CHECK(pb_shared(b) && pb_shared(c));
    CHECK(pb_push(b, 1) == NULL && pb_put(c, 1) == NULL);       /* shared: read only */
    CHECK(pb_pull(c, 10) == 0 && b->len == 90);                 /* views are apart */
    CHECK(p.live == 2);

    struct pbuf *d = pb_copy(&p, b, 4);
    CHECK(d && d->data != b->data && d->len == 90 && d->data[0] == 7 && pb_headroom(d) == 4);
    CHECK(!pb_shared(d));
    pb_free(b);
    CHECK(!pb_shared(c) && c->data[0] == 0 && pb_push(c, 10) != NULL && c->data[0] == 7);
    pb_free(c);
    pb_free(d);
    pb_free(NULL);
    CHECK(p.live == 0 && p.used == 0 && e.blocks == 0);

    /* The limit, the largest buffer, sums that would wrap, a refusing allocator. */
    CHECK(pb_alloc(&p, 0, 4096, 0) == NULL);
    CHECK(pb_alloc(&p, 0xffffffffu, 2, 0) == NULL);
    CHECK(pb_alloc(&p, 1, 0xffffffffu, 0) == NULL);
    CHECK(pb_alloc(&p, 0, 0, 0xffffffffu) == NULL);
    CHECK(p.failed == 4);
    p.limit = 10u << 20;
    b = pb_alloc(&p, 0, PB_MAX, 0);
    CHECK(b != NULL);
    pb_free(b);
    CHECK(pb_alloc(&p, 0, PB_MAX + 1, 0) == NULL);
    CHECK(pb_alloc(&p, 1, PB_MAX, 0) == NULL);
    for (int f = 0; f < 2; f++) {
        e.fail_after = f;
        CHECK(pb_alloc(&p, 0, 10, 0) == NULL);
        CHECK(p.used == 0 && p.live == 0 && e.blocks == 0);
    }
    e.fail_after = -1;
    b = pb_alloc(&p, 0, 10, 0);
    e.fail_after = 0;
    CHECK(pb_clone(b) == NULL && !pb_shared(b));
    CHECK(pb_copy(&p, b, 0) == NULL);
    e.fail_after = -1;
    p.limit = p.used + sizeof(*b) - 1;          /* not quite room for one more view */
    CHECK(pb_clone(b) == NULL && !pb_shared(b));
    p.limit = 10u << 20;
    struct pbuf *f1 = pb_alloc(&p, 0, 1, 0);
    b->frag = f1;
    pb_free_chain(b);
    CHECK(p.used == 0 && e.blocks == 0);
}

/* Many views packed into one store. */
static void test_carve(void)
{
    struct tenv e;
    struct net_pool p;
    tenv_init(&e);
    pb_pool_init(&p, &e.env, 1000);
    struct pbuf *b = pb_alloc(&p, 0, 0, 10);
    CHECK(p.used == pb_cost(&p, 10));
    struct pbuf *a = pb_carve(b, "abcd", 4), *c = pb_carve(b, "efghij", 6);
    CHECK(a && c && a->len == 4 && c->len == 6 && c->data == a->data + 4 && b->len == 10);
    CHECK(!memcmp(b->data, "abcdefghij", 10) && !memcmp(c->data, "efghij", 6));
    CHECK(p.used == pb_cost(&p, 10) + 2 * pb_view_cost(&p));
    CHECK(pb_carve(b, "k", 1) == NULL);             /* full */
    CHECK(!pb_put(c, 0) && pb_shared(c));           /* nobody else's to grow */
    pb_free(b);
    pb_free(a);
    CHECK(!memcmp(c->data, "efghij", 6) && !pb_shared(c));
    pb_free(c);
    b = pb_alloc(&p, 0, 0, 10);
    e.fail_after = 0;                               /* no view: nothing changed */
    CHECK(pb_carve(b, "abcd", 4) == NULL && !b->len && !pb_shared(b));
    pb_free(b);
    CHECK(p.used == 0 && p.live == 0 && e.blocks == 0);
}

static void test_checksum(void)
{
    /* RFC 1071 section 3's example: the sum is 0xddf2. */
    uint8_t ex[8] = { 0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7 };
    CHECK(ck_of(ex, 8) == (uint16_t)~0xddf2);
    CHECK(ck_finish(0x0001ffff) == 0xfffe);                    /* the carry carries again */
    CHECK(ck_finish(0xffffffff) == 0x0000);
    CHECK(ck_of(ex, 0) == 0xffff);
    CHECK(ck_finish(ck_add(ck_add(0, ex, 4), ex + 4, 4)) == ck_of(ex, 8));
    CHECK(ck_of(ex, 3) == (uint16_t)~(0x0001 + 0xf200));       /* odd: padded with 0 */
    /* RFC 1624 section 4: HC 0xdd2f, a word 0x5555 becomes 0x3285: 0x0000. */
    CHECK(ck_update16(0xdd2f, 0x5555, 0x3285) == 0x0000);
    uint64_t r = 5;
    static uint8_t m[70000];
    for (int it = 0; it < 3000; it++) {
        size_t n = 8 + t_next(&r) % (it < 2990 ? 80 : 60000);
        for (size_t i = 0; i < n; i++)
            m[i] = (it % 7) ? (uint8_t)t_next(&r) : 0xff;       /* many carries */
        CHECK(ck_of(m, n) == t_cksum(m, n, 0));
        size_t at = (t_next(&r) % (n / 2 - 2)) * 2;
        uint16_t old = ck_of(m, n);
        uint16_t ow = (uint16_t)r16(m + at), nw = (uint16_t)t_next(&r);
        uint32_t ov = r32(m + at), nv = (uint32_t)t_next(&r);
        if (it & 1) {
            w16(m + at, nw);
            CHECK(ck_update16(old, ow, nw) == ck_of(m, n));
        } else {
            w32(m + at, nv);
            CHECK(ck_update32(old, ov, nv) == ck_of(m, n));
        }
    }
    uint8_t ph[12] = { 10, 0, 0, 1, 10, 0, 0, 2, 0, 17, 0x12, 0x34 };
    CHECK(ck_finish(ck_pseudo4(OUR, PEER, 17, 0x1234)) == t_cksum(ph, 12, 0));
}

/* A driver that hands up a chain (the core takes one buffer): all of it is freed. */
static void test_input_chain(void)
{
    static struct rig r;
    rig_init(&r);
    struct pbuf *a = pb_alloc(net_pool(r.s), 0, 60, 0), *b = pb_alloc(net_pool(r.s), 0, 60, 0);
    a->frag = b;
    net_input(r.s, r.ifi, a, r.now);
    CHECK(rig_stats(&r).rx_bad_frame == 1);
    a = pb_alloc(net_pool(r.s), 0, 60, 0);
    b = pb_alloc(net_pool(r.s), 0, 60, 0);
    a->frag = b;
    net_input(r.s, 7, a, r.now);                /* no such interface */
    struct net_usage u;
    net_usage_get(r.s, &u);
    CHECK(u.pool_used == 0);
    rig_done(&r);
}

int main(void)
{
    test_input_chain();
    test_pbuf();
    test_carve();
    test_checksum();
    CHECK_DONE("test_net_basic");
}
