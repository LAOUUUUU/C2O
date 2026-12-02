/* Host tests for kernel/drivers/virtio_ring.cpp (G2): the split virtqueue
 * against a simulated device that checks every descriptor chain the driver
 * publishes, out-of-order completions, full rings, 16-bit index wrap, and
 * a hostile device (unknown heads, repeated heads, over-long lengths, a
 * used index running ahead) which must mark the queue broken without the
 * driver touching memory it doesn't own. 400,000 random operations under
 * ASan/UBSan. Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "virtio.h"

struct sim {               /* the device's view */
    struct virtq *q;
    uint16_t seen;         /* avail entries consumed */
    uint16_t used_idx;
    int bad;               /* chains that broke the rules */
};

static void *qmem(unsigned n) {
    size_t b = virtq_bytes(n);
    void *m = aligned_alloc(4096, b);
    memset(m, 0, b);
    return m;
}

/* Take the next published chain: head, total writable bytes. -1 if none. */
static int sim_take(struct sim *s, uint32_t *wbytes, int *nbufs) {
    struct virtq *q = s->q;
    uint16_t avail_idx = q->avail[1];
    if (s->seen == avail_idx) return -1;
    uint16_t head = q->avail[2 + s->seen % q->size];
    s->seen++;
    uint16_t d = head;
    int writing = 0, count = 0;
    *wbytes = 0;
    for (;;) {
        if (d >= q->size || ++count > q->size) { s->bad++; return head; }
        volatile struct vring_desc *e = &q->desc[d];
        if (e->flags & VRING_DESC_F_WRITE) { writing = 1; *wbytes += e->len; }
        else if (writing) s->bad++;              /* readable after writable */
        if (!e->len || !e->addr) s->bad++;
        if (!(e->flags & VRING_DESC_F_NEXT)) break;
        d = e->next;
    }
    *nbufs = count;
    return head;
}

static void sim_complete(struct sim *s, uint32_t id, uint32_t len) {
    struct virtq *q = s->q;
    volatile uint32_t *ring = (volatile uint32_t *)(q->used + 2);
    uint16_t slot = s->used_idx % q->size;
    ring[slot * 2] = id;
    ring[slot * 2 + 1] = len;
    s->used_idx++;
    q->used[1] = s->used_idx;
}

static void test_layout(void) {
    CHECK(virtq_bytes(0) == 0 && virtq_bytes(3) == 0 && virtq_bytes(512) == 0 && virtq_bytes(257) == 0);
    for (unsigned n = 1; n <= VQ_MAX; n *= 2) {
        CHECK(virtq_avail_off(n) == 16 * n);
        CHECK(virtq_used_off(n) % VQ_ALIGN == 0 && virtq_used_off(n) >= 16 * n + 6 + 2 * n);
        CHECK(virtq_bytes(n) >= virtq_used_off(n) + 6 + 8 * n && virtq_bytes(n) % 4096 == 0);
    }
    CHECK(virtq_bytes(128) == 8192);
    struct virtq q;
    void *m = qmem(8);
    CHECK(virtq_init(&q, 6, m, 0x1000) == -1);
    CHECK(virtq_init(&q, 8, 0, 0x1000) == -1);
    CHECK(virtq_init(&q, 8, m, 0x1001) == -1);   /* not page aligned */
    CHECK(virtq_init(&q, 8, m, 0x1000) == 0 && q.num_free == 8 && q.size == 8);
    free(m);
}

static void test_basic(void) {
    struct virtq q;
    void *m = qmem(4);
    virtq_init(&q, 4, m, 0x40000);
    struct sim s = { &q, 0, 0, 0 };
    struct vbuf b[3] = { { 0x1000, 24, 0 }, { 0x2000, 8, 0 }, { 0x3000, 64, 1 } };
    int c1 = 1, c2 = 2;
    int h1 = virtq_add(&q, b, 3, &c1);
    CHECK(h1 >= 0 && q.num_free == 1 && virtq_in_flight(&q) == 1);
    CHECK(virtq_add(&q, b, 2, &c2) == -1);          /* only one descriptor left */
    struct vbuf bad[2] = { { 0x1000, 8, 1 }, { 0x2000, 8, 0 } };
    CHECK(virtq_add(&q, bad, 2, &c2) == -1);        /* readable after writable */
    struct vbuf zero[1] = { { 0x1000, 0, 0 } };
    CHECK(virtq_add(&q, zero, 1, &c2) == -1);
    CHECK(virtq_add(&q, b, 0, &c2) == -1);
    int h2 = virtq_add(&q, b + 2, 1, &c2);
    CHECK(h2 >= 0 && q.num_free == 0);
    void *ck;
    uint32_t len;
    CHECK(virtq_get_used(&q, &ck, &len) == 0);
    uint32_t wb;
    int nb;
    CHECK(sim_take(&s, &wb, &nb) == h1 && wb == 64 && nb == 3);
    CHECK(sim_take(&s, &wb, &nb) == h2 && wb == 64 && nb == 1);
    CHECK(s.bad == 0);
    sim_complete(&s, (uint32_t)h2, 10);             /* out of order */
    sim_complete(&s, (uint32_t)h1, 64);
    CHECK(virtq_get_used(&q, &ck, &len) == 1 && ck == &c2 && len == 10);
    CHECK(virtq_get_used(&q, &ck, &len) == 1 && ck == &c1 && len == 64);
    CHECK(virtq_get_used(&q, &ck, &len) == 0);
    CHECK(q.num_free == 4 && virtq_in_flight(&q) == 0 && !q.broken);
    free(m);
}

/* QEMU's virtio-input status queue reports the bytes it read (8) as the
 * used length of a read-only buffer; the spec says bytes written. A chain
 * with nothing writable has no meaningful length: accepted, reported as 0. */
static void test_readonly_len(void) {
    struct virtq q;
    void *m = qmem(8);
    virtq_init(&q, 8, m, 0x40000);
    struct sim s = { &q, 0, 0, 0 };
    struct vbuf b = { 0x1000, 8, 0 };
    int c = 0;
    int h = virtq_add(&q, &b, 1, &c);
    uint32_t wb;
    int nb;
    sim_take(&s, &wb, &nb);
    CHECK(wb == 0);
    sim_complete(&s, (uint32_t)h, 8);
    void *ck;
    uint32_t len = 99;
    CHECK(virtq_get_used(&q, &ck, &len) == 1 && ck == &c && len == 0 && !q.broken);
    free(m);
}

/* Mutation-check gaps: the order rule on a queue with room; a used index
 * running ahead of what is in flight is refused before anything is taken,
 * even when the entries look valid; head == 256 on a full-size queue. */
static void test_gaps(void) {
    struct virtq q;
    void *m = qmem(8);
    virtq_init(&q, 8, m, 0x40000);
    struct vbuf bad[2] = { { 0x1000, 8, 1 }, { 0x2000, 8, 0 } };
    int c = 0;
    CHECK(virtq_add(&q, bad, 2, &c) == -1 && q.num_free == 8);
    struct sim s = { &q, 0, 0, 0 };
    struct vbuf b[2] = { { 0x1000, 16, 0 }, { 0x2000, 32, 1 } };
    int h = virtq_add(&q, b, 2, &c);
    uint32_t wb;
    int nb;
    sim_take(&s, &wb, &nb);
    sim_complete(&s, (uint32_t)h, 4);
    sim_complete(&s, (uint32_t)h, 4);        /* index now 2 ahead, 1 in flight */
    void *ck;
    uint32_t len;
    CHECK(virtq_get_used(&q, &ck, &len) == -1 && q.broken);
    free(m);

    void *big = qmem(VQ_MAX);
    virtq_init(&q, VQ_MAX, big, 0x40000);
    struct sim s2 = { &q, 0, 0, 0 };
    h = virtq_add(&q, b, 2, &c);             /* head 0: wlen[0] = 32 */
    CHECK(h == 0);
    sim_take(&s2, &wb, &nb);
    sim_complete(&s2, VQ_MAX, 1);
    CHECK(virtq_get_used(&q, &ck, &len) == -1 && q.broken);
    free(big);
}

static void hostile(int kind) {
    struct virtq q;
    void *m = qmem(8);
    virtq_init(&q, 8, m, 0x40000);
    struct sim s = { &q, 0, 0, 0 };
    struct vbuf b[2] = { { 0x1000, 16, 0 }, { 0x2000, 32, 1 } };
    int c = 0;
    int h = virtq_add(&q, b, 2, &c);
    uint32_t wb;
    int nb;
    sim_take(&s, &wb, &nb);
    switch (kind) {
    case 0: sim_complete(&s, 8, 0); break;                     /* head out of range */
    case 1: sim_complete(&s, (uint32_t)h ^ 1, 0); break;        /* not a head in flight */
    case 2: sim_complete(&s, (uint32_t)h, 33); break;           /* longer than writable */
    case 3: s.used_idx += 9; q.used[1] = s.used_idx; break;     /* index runs ahead */
    case 4: sim_complete(&s, (uint32_t)h, 1); sim_complete(&s, (uint32_t)h, 1); break;   /* twice */
    case 5: sim_complete(&s, 0xffffffffu, 0); break;
    }
    void *ck;
    uint32_t len;
    int r = virtq_get_used(&q, &ck, &len);   /* kind 4: two entries, one request: refused at once */
    CHECK(r == -1 && q.broken);
    CHECK(virtq_get_used(&q, &ck, &len) == -1);
    CHECK(virtq_add(&q, b, 2, &c) == -1);
    free(m);
}

/* Random adds and completions against a model, indices wrapping many times. */
static void test_random(void) {
    srand(5);
    for (int round = 0; round < 40; round++) {
        unsigned n = 1u << (rand() % 9);
        struct virtq q;
        void *m = qmem(n);
        virtq_init(&q, n, m, 0x100000);
        struct sim s = { &q, 0, 0, 0 };
        int pending[VQ_MAX], npend = 0;     /* heads the device holds */
        uint32_t pw[VQ_MAX];
        int cookies[VQ_MAX];
        int inflight_model = 0;
        for (int op = 0; op < 10000; op++) {
            int what = rand() % 3;
            if (what == 0) {
                int k = 1 + rand() % 4;
                struct vbuf b[4];
                int w0 = rand() % (k + 1);
                for (int i = 0; i < k; i++) b[i] = (struct vbuf){ 0x1000u * (i + 1), 1 + rand() % 100, i >= w0 };
                int slot = rand() % VQ_MAX;
                int h = virtq_add(&q, b, k, &cookies[slot]);
                if ((unsigned)k > n - (unsigned)inflight_model * 0 && h < 0) continue;
                if (h >= 0) inflight_model++;
            } else if (what == 1) {
                uint32_t wb;
                int nb;
                int h = sim_take(&s, &wb, &nb);
                if (h >= 0) { pending[npend] = h; pw[npend++] = wb; }
            } else if (npend) {
                int i = rand() % npend;
                sim_complete(&s, (uint32_t)pending[i], pw[i] ? (uint32_t)rand() % (pw[i] + 1) : 0);
                pending[i] = pending[--npend];
                pw[i] = pw[npend];
                void *ck;
                uint32_t len;
                int r;
                while ((r = virtq_get_used(&q, &ck, &len)) == 1) inflight_model--;
                CHECK(r == 0);
            }
            CHECK((unsigned)q.num_free + 0 <= n);
        }
        CHECK(s.bad == 0 && !q.broken && (int)virtq_in_flight(&q) == inflight_model);
        free(m);
    }
    /* Garbage in the used ring: never crashes, only "none", items or broken. */
    for (int round = 0; round < 200000; round++) {
        unsigned n = 1u << (rand() % 5);
        struct virtq q;
        void *m = qmem(n);
        virtq_init(&q, n, m, 0x100000);
        struct vbuf b[2] = { { 0x1000, 8, 0 }, { 0x2000, 8, 1 } };
        int c;
        for (unsigned i = 0; i < n / 2 + 1; i++) virtq_add(&q, b, rand() % 2 + 1, &c);
        volatile uint32_t *ring = (volatile uint32_t *)(q.used + 2);
        for (unsigned i = 0; i < n; i++) { ring[i * 2] = (uint32_t)rand() % (n + 2); ring[i * 2 + 1] = (uint32_t)rand() % 12; }
        q.used[1] = (uint16_t)(rand() % (2 * n + 2));
        void *ck;
        uint32_t len;
        int r, got = 0;
        while ((r = virtq_get_used(&q, &ck, &len)) == 1) {
            CHECK(ck == &c && len <= 8);
            got++;
        }
        CHECK(r == 0 || (r == -1 && q.broken));
        CHECK(got <= (int)n);
        free(m);
    }
}

int main(void) {
    test_layout();
    test_basic();
    test_readonly_len();
    test_gaps();
    for (int k = 0; k < 6; k++) hostile(k);
    test_random();
    CHECK_DONE("test_virtq");
}
