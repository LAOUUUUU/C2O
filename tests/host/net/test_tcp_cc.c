/* Congestion control by itself (N2a): CUBIC against a model in floating
 * point written from RFC 9438's formulas, PRR against the two examples of
 * RFC 9937, HyStart++ step by step. Our own code. */
#include <math.h>
#include "tcp_check.h"

static void cube_roots(void)
{
    for (uint64_t i = 0; i < 2000; i++) {
        CHECK(cc_cbrt(i * i * i) == i);
        if (i)
            CHECK(cc_cbrt(i * i * i - 1) == i - 1);
    }
    CHECK(cc_cbrt(UINT64_MAX) == 2642245);
    uint64_t rng = 1;
    for (int i = 0; i < 100000; i++) {
        uint64_t v = t_next(&rng) >> (t_next(&rng) % 64), r = cc_cbrt(v);
        CHECK(r * r * r <= v && (r == 2642245 || (r + 1) * (r + 1) * (r + 1) > v));
    }
}

/* RFC 9438 4, windows in segments, times in seconds. */
struct model {
    double cwnd, ssthresh, prior, wmax, k, west, epoch;
    int on;
};
static void m_ack(struct model *m, double acked, double rtt, double now)
{
    if (m->cwnd < m->ssthresh) {
        m->cwnd += acked < 1 ? acked : 1;
        return;
    }
    if (!m->on) {
        m->on = 1;
        m->epoch = now;
        m->west = m->cwnd;
        m->k = m->cwnd < m->wmax ? cbrt((m->wmax - m->cwnd) / 0.4) : 0;
        if (m->cwnd >= m->wmax)
            m->wmax = m->cwnd;
    }
    double t = now - m->epoch, w = 0.4 * pow(t - m->k, 3) + m->wmax;
    double alpha = m->west >= m->prior ? 1 : 3 * (1 - 0.7) / (1 + 0.7);
    m->west += alpha * acked / m->cwnd;
    if (w < m->west) {
        if (m->west > m->cwnd)
            m->cwnd = m->west;
        return;
    }
    double target = 0.4 * pow(t + rtt - m->k, 3) + m->wmax;
    target = target < m->cwnd ? m->cwnd : target > 1.5 * m->cwnd ? 1.5 * m->cwnd : target;
    m->cwnd += (target - m->cwnd) / m->cwnd * acked;
}
static void m_loss(struct model *m)
{
    m->wmax = m->cwnd < m->wmax ? m->cwnd * (1 + 0.7) / 2 : m->cwnd;
    m->prior = m->cwnd;
    m->ssthresh = m->cwnd * 0.7 > 2 ? m->cwnd * 0.7 : 2;
    m->cwnd = m->ssthresh;
    m->on = 0;
}

static void cubic(void)
{
    static const struct { uint32_t mss, rtt, start; } v[] = {
        { 1448, 100, 1000 }, { 1448, 20, 300 }, { 1448, 200, 60 }, { 536, 50, 100 }, { 8948, 100, 100 }, { 16000, 5, 40 },
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        uint32_t mss = v[i].mss, rtt = v[i].rtt, now = 5000;
        struct tcp_cc c;
        cc_init(&c, mss, v[i].start * mss, 0);
        struct model m = { .cwnd = v[i].start, .ssthresh = 1e9 };
        cc_reduce(&c, mss, c.cwnd);
        cc_recovery(&c, 1);
        cc_recovered(&c);
        m_loss(&m);
        CHECK(fabs((double)c.cwnd / mss - m.cwnd) < 0.01 && fabs((double)c.wmax / mss - m.wmax) < 0.01);
        uint64_t rng = i;
        double worst = 0;
        for (int round = 0; round < 4000; round++) {
            /* A round trip: the whole window acknowledged, two segments at a time. */
            uint32_t acks = (uint32_t)(m.cwnd / 2) + 1;
            for (uint32_t a = 0; a < acks; a++) {
                cc_ack(&c, mss, 2 * mss, rtt * 1000, now + a * rtt / acks, 1);
                m_ack(&m, 2, rtt / 1000.0, (now + a * rtt / acks) / 1000.0);
            }
            now += rtt;
            double off = fabs((double)c.cwnd / mss / m.cwnd - 1);
            worst = off > worst ? off : worst;
            if (m.cwnd > 30000 || t_next(&rng) % 150 == 0) {
                /* Fast convergence asks whether cwnd is under W_max. At the
                 * plateau they are equal but for rounding: then the model
                 * goes the stack's way. */
                if ((c.cwnd < c.wmax) != (m.cwnd < m.wmax) && fabs(m.cwnd / m.wmax - 1) < 0.001)
                    m.wmax = c.cwnd < c.wmax ? m.cwnd * 1.000001 : m.cwnd;
                cc_reduce(&c, mss, c.cwnd);
                cc_recovered(&c);
                m_loss(&m);
            }
        }
        printf("CUBIC, segments of %u, %u ms: at most %.2f %% from the model\n", mss, rtt, worst * 100);
        CHECK(worst < 0.005);
    }

    /* Back at W_max after K, flat around it, then faster and faster. */
    struct tcp_cc c;
    cc_init(&c, 1000, 1000000, 0);
    cc_reduce(&c, 1000, 1000000);
    cc_recovered(&c);
    CHECK(c.cwnd == 700000 && c.ssthresh == 700000 && c.wmax == 1000000 && c.cwnd_prior == 1000000);
    cc_ack(&c, 1000, 1000, 100000, 0, 1);
    CHECK(c.k_ms == 9085);              /* cbrt(300 / 0.4) s */
    CHECK(cc_cubic(&c, 1000, 9085) == 1000000);
    CHECK(cc_cubic(&c, 1000, 0) < 700300 && cc_cubic(&c, 1000, 0) > 699700);
    CHECK(cc_cubic(&c, 1000, 19085) == 1400000);
    CHECK(cc_cubic(&c, 1000, 0xffffffffu) == CC_INF);
    c.k_ms = 0xffffffffu;
    CHECK(cc_cubic(&c, 1000, 0) == 0);

    /* Time in which the program had nothing to say does not count (5.8). */
    struct tcp_cc a;
    cc_init(&a, 1000, 100000, 0);
    cc_reduce(&a, 1000, 100000);
    cc_recovered(&a);
    c = a;
    for (uint32_t t = 0; t < 3000; t += 10)
        cc_ack(&a, 1000, 2000, 50000, t, 1);
    for (uint32_t t = 0; t < 3000; t += 10) {
        cc_ack(&c, 1000, 2000, 50000, t < 1000 ? t : t + 600000, 1);
        if (t == 990) {
            uint32_t was = c.cwnd;
            for (uint32_t q = 1000; q <= 601000 - 10; q += 100)
                cc_ack(&c, 1000, 1000, 50000, q, 0);
            CHECK(c.cwnd == was);
            c.last = 600990;
        }
    }
    CHECK(a.cwnd > c.cwnd ? a.cwnd - c.cwnd < 3000 : c.cwnd - a.cwnd < 3000);

    /* A timeout: one segment, 7/10 of the flight; again: only the segment. */
    cc_timeout(&a, 1000, 50000, 0);
    CHECK(a.cwnd == 1000 && a.ssthresh == 35000);
    cc_timeout(&a, 1000, 1000, 1);
    CHECK(a.cwnd == 1000 && a.ssthresh == 35000);
    for (int i = 0; i < 34; i++)
        cc_ack(&a, 1000, 5000, 1000, 0, 1);     /* at most a segment for each ACK (RFC 5681 (2)) */
    CHECK(a.cwnd == 35000);
    cc_ack(&a, 1000, 1000, 1000, 5, 1);
    CHECK(a.k_ms == 0 && a.wmax == 35000);      /* 4.8 */
    /* Never under two segments for a loss, one for a mark. */
    cc_reduce(&a, 1000, 1000);
    CHECK(a.ssthresh == 2000);
    cc_ece(&a, 1000, 1000);
    CHECK(a.cwnd == 1000 && a.ssthresh == 2000);
    /* Fast convergence (4.7). */
    cc_init(&a, 1000, 100000, 0);
    cc_reduce(&a, 1000, 100000);
    cc_recovered(&a);
    cc_reduce(&a, 1000, 70000);
    CHECK(a.wmax == 59500);
}

/* RFC 9937 8: ACK by ACK, windows in segments. */
static void prr(void)
{
    /* Figure 1: one of 20 lost. For ACK 19 the figure says 11, but inflight
     * is 10 there, no more than ssthresh, and the pseudocode of 6.2 then
     * gives 10. We follow the pseudocode. */
    static const uint8_t cw[] = { 19, 18, 18, 17, 17, 16, 16, 15, 15, 14, 14, 13, 13, 12, 12, 11, 10, 10, 10 };
    struct tcp_cc c;
    cc_init(&c, 1, 20, 0);
    c.ssthresh = 10;                    /* Reno's, as in the example */
    uint32_t nxt = 22, sacked = 3, lost = 1;
    cc_recovery(&c, nxt - sacked + 1);
    for (uint32_t ack = 3; ack <= 21; ack++) {
        uint32_t in = nxt - sacked - lost;
        cc_prr(&c, 1, 1, in, 0);
        CHECK(c.cwnd == cw[ack - 3]);
        uint32_t out = c.cwnd > in ? c.cwnd - in : 0;
        CHECK(out <= 1);
        c.prr_out += out;
        if (lost && out)
            lost = 0;
        else
            nxt += out;
        if (ack < 21)
            sacked++;
    }
    cc_recovered(&c);
    CHECK(c.cwnd == 10);
    /* Figure 2: the first 15 lost; 5 ACKs come back. */
    cc_init(&c, 1, 20, 0);
    c.ssthresh = 10;
    nxt = 22;
    lost = 15;
    sacked = 3;
    cc_recovery(&c, nxt - sacked + 1);
    for (int i = 0; i < 3; i++, sacked++) {
        uint32_t in = nxt - sacked - lost;
        CHECK(in == 4);
        cc_prr(&c, 1, 1, in, 0);
        CHECK(c.cwnd == 5);
        c.prr_out++;
        lost--;
    }
    /* Good progress: one more for each ACK, up to ssthresh. */
    cc_prr(&c, 1, 1, 4, 1);
    CHECK(c.cwnd == 6);
    cc_prr(&c, 1, 1, 9, 1);
    CHECK(c.cwnd == 10);
    cc_prr(&c, 1, 0, 3, 1);             /* nothing delivered: nothing changes */
    CHECK(c.cwnd == 10);
    /* What could have been sent and was not is made good (6.2, CRB). */
    cc_init(&c, 1, 100, 0);
    c.ssthresh = 50;
    cc_recovery(&c, 100);
    cc_prr(&c, 1, 20, 10, 0);
    cc_prr(&c, 1, 3, 10, 0);
    CHECK(c.cwnd == 33);
    c.prr_out = 40;                     /* too much was sent: still what arrives may go */
    cc_prr(&c, 1, 3, 10, 0);
    CHECK(c.cwnd == 13);
    /* What arrives is never overtaken by what is sent. */
    uint64_t rng = 3;
    for (int run = 0; run < 2000; run++) {
        cc_init(&c, 1000, 100000, 0);
        c.ssthresh = 2000 + (uint32_t)(t_next(&rng) % 100000);
        uint32_t fs = 1000 + (uint32_t)(t_next(&rng) % 200000), in = fs, got = 0;
        cc_recovery(&c, fs);
        for (int i = 0; i < 200 && got < fs; i++) {
            uint32_t d = 1 + (uint32_t)(t_next(&rng) % 3000);
            d = d < fs - got ? d : fs - got;
            got += d;
            uint32_t gone = d + (uint32_t)(t_next(&rng) % 4000);
            in -= gone < in ? gone : in;
            cc_prr(&c, 1000, d, in, 0);
            uint32_t out = c.cwnd > in ? c.cwnd - in : 0;
            c.prr_out += out;
            in += out;
            CHECK(c.prr_out <= c.prr_delivered + 1000 * (uint32_t)(i + 1));
        }
    }
}

/* RFC 9406: rounds of 10 samples each. */
static void round_of(struct tcp_cc *c, uint32_t *una, uint32_t us)
{
    uint32_t nxt = *una + 11;
    for (int i = 0; i < 10; i++)
        cc_rtt(c, us, ++*una, nxt + (uint32_t)i);
}
static void hystart(void)
{
    struct tcp_cc c;
    uint32_t una = 100;
    cc_init(&c, 1000, 10000, 100);
    for (int i = 0; i < 5; i++)
        round_of(&c, &una, 40000);
    CHECK(!c.hy_css && c.ssthresh == CC_INF);
    cc_ack(&c, 1000, 20000, 0, 0, 1);
    CHECK(c.cwnd == 18000);                     /* L = 8 segments for each ACK */
    round_of(&c, &una, 44900);                  /* under max(4 ms, 40/8 ms) */
    CHECK(!c.hy_css);
    round_of(&c, &una, 51000);                  /* over 44.9 + 5.6 */
    CHECK(c.hy_css == 5);
    cc_ack(&c, 1000, 4000, 0, 0, 1);
    CHECK(c.cwnd == 19000);                     /* a quarter of the pace */
    round_of(&c, &una, 41000);                  /* it was not our queue */
    CHECK(!c.hy_css && c.ssthresh == CC_INF);
    round_of(&c, &una, 60000);
    CHECK(c.hy_css == 5);
    for (int i = 0; i < 4; i++) {
        round_of(&c, &una, 60000);
        CHECK(c.ssthresh == CC_INF);
    }
    round_of(&c, &una, 60000);                  /* five rounds: that was the window */
    CHECK(c.ssthresh == c.cwnd && c.cwnd_prior == c.cwnd);
    /* Fewer than 8 samples in a round say nothing. */
    cc_init(&c, 1000, 10000, una);
    round_of(&c, &una, 40000);
    round_of(&c, &una, 40000);
    c.hy_end = una + 1;
    for (uint32_t i = 1; i < 8; i++)
        cc_rtt(&c, 90000, una + i, una + 100);
    CHECK(!c.hy_css);
    cc_rtt(&c, 90000, una + 8, una + 100);
    una += 100;
    CHECK(c.hy_css == 5);
    /* A short round trip needs 4 ms more, a long one no more than 16. */
    cc_init(&c, 1000, 10000, una);
    round_of(&c, &una, 1000);
    round_of(&c, &una, 1000);
    round_of(&c, &una, 4900);
    CHECK(!c.hy_css);
    cc_init(&c, 1000, 10000, una);
    round_of(&c, &una, 400000);
    round_of(&c, &una, 400000);
    round_of(&c, &una, 417000);
    CHECK(c.hy_css == 5);
}

int main(void)
{
    cube_roots();
    cubic();
    prr();
    hystart();
    CHECK_DONE("test_tcp_cc");
}
