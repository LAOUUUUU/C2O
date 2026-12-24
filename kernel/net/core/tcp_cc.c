/* TCP's congestion control (N2a, decision 036): CUBIC (RFC 9438), HyStart++
 * for the first slow start (RFC 9406) and Proportional Rate Reduction during
 * recovery (RFC 9937, which replaced RFC 6937 in December 2025). Whole
 * numbers only: windows in bytes, times in ms, C = 0.4, beta = 0.7. No
 * connection and no clock in here. Our own code. */
#include "tcp_int.h"

#define HY_NONE 0xffffffffu

void cc_init(struct tcp_cc *c, uint32_t mss, uint32_t iw, uint32_t nxt)
{
    memset(c, 0, sizeof(*c));
    c->cwnd = max32(iw, mss);
    c->ssthresh = CC_INF;
    c->hy_end = nxt;
    c->hy_last = c->hy_cur = c->hy_base = HY_NONE;
}

/* The largest whole number whose cube is at most v. */
uint32_t cc_cbrt(uint64_t v)
{
    uint64_t r = 0;
    for (int b = 21; b >= 0; b--) {     /* 2^21 cubed is 2^63, and r stays under 2^22 */
        uint64_t t = r | 1ull << b;
        if (t < 2642246 && t * t * t <= v)
            r = t;
    }
    return (uint32_t)r;
}

/* W_cubic(t) = C (t - K)^3 + W_max (RFC 9438 figure 1), in bytes. */
uint32_t cc_cubic(const struct tcp_cc *c, uint32_t mss, uint32_t t_ms)
{
    int neg = t_ms < c->k_ms;
    uint64_t d = neg ? c->k_ms - t_ms : t_ms - c->k_ms;
    if (d > 200000)
        d = 200000;             /* 3.2e9 segments: beyond any window, and no overflow below */
    /* ms^3 are 1e-9 s^3; 0.4 * 1e-9 = 1 / 2.5e9, taken in two steps */
    uint64_t delta = d * d * d / 50000 * mss / 50000;
    if (neg)
        return delta < c->wmax ? c->wmax - (uint32_t)delta : 0;
    return delta < CC_INF - min32(c->wmax, CC_INF) ? c->wmax + (uint32_t)delta : CC_INF;
}

static void grow(struct tcp_cc *c, uint32_t to)
{
    c->cwnd = max32(c->cwnd, min32(to, CC_INF / 2));
}

void cc_ack(struct tcp_cc *c, uint32_t mss, uint32_t acked, uint32_t srtt_us, uint32_t now, int limited)
{
    if (!acked)
        return;
    if (!limited) {
        /* The program, not the window, set the pace: the window proves
         * nothing, and CUBIC's clock stands still (RFC 9438 5.8). */
        if (c->in_epoch)
            c->epoch += now - c->last;
        c->last = now;
        return;
    }
    c->last = now;
    if (c->cwnd < c->ssthresh) {
        if (c->ssthresh != CC_INF)
            grow(c, c->cwnd + min32(acked, mss));       /* RFC 5681 (2) */
        else if (c->hy_css)
            grow(c, c->cwnd + min32(acked, 8 * mss) / 4);
        else
            grow(c, c->cwnd + min32(acked, 8 * mss));
        return;
    }
    if (!c->in_epoch) {
        c->in_epoch = 1;
        c->epoch = now;
        c->est_rem = c->inc_rem = 0;
        c->w_est = c->cwnd;
        c->k_ms = 0;
        if (c->cwnd < c->wmax)  /* K = cbrt((W_max - cwnd) / C) s, in segments; 1e9 / 0.4 for ms */
            c->k_ms = cc_cbrt((uint64_t)(c->wmax - c->cwnd) * 2500000000ull / mss);
        else
            c->wmax = c->cwnd;
    }
    acked = min32(acked, c->cwnd);
    uint32_t t = now - c->epoch, w = cc_cubic(c, mss, t);
    /* What Reno would have by now (figure 4): alpha is 3 (1 - beta) / (1 +
     * beta) = 9/17, and 1 once it is back where the last loss was. */
    uint32_t num = c->w_est >= c->cwnd_prior ? 17 : 9;
    c->est_rem += (uint64_t)acked * mss * num;
    uint64_t den = 17ull * c->cwnd;
    c->w_est = min32(c->w_est + (uint32_t)(c->est_rem / den), CC_INF / 2);
    c->est_rem %= den;
    if (w < c->w_est) {
        grow(c, c->w_est);
        return;
    }
    uint32_t target = cc_cubic(c, mss, t + srtt_us / 1000);
    target = min32(max32(target, c->cwnd), c->cwnd + c->cwnd / 2);
    /* (target - cwnd) / cwnd for each segment acknowledged. On the plateau
     * of a large window that is less than a byte: the rest is kept. */
    c->inc_rem += (uint64_t)(target - c->cwnd) * acked;
    uint32_t inc = (uint32_t)(c->inc_rem / c->cwnd);
    c->inc_rem %= c->cwnd;
    grow(c, c->cwnd + inc);
}

void cc_rtt(struct tcp_cc *c, uint32_t us, uint32_t una, uint32_t nxt)
{
    if (c->ssthresh != CC_INF)
        return;
    if (!before(una, c->hy_end)) {      /* a round is over */
        c->hy_end = nxt;
        c->hy_last = c->hy_cur;
        c->hy_cur = HY_NONE;
        c->hy_n = 0;
        if (c->hy_css && !--c->hy_css) {
            c->ssthresh = c->cwnd_prior = c->cwnd;      /* RFC 9438 4.10 */
            return;
        }
    }
    c->hy_cur = min32(c->hy_cur, us);
    if (c->hy_n < 255)
        c->hy_n++;
    if (c->hy_n < 8)
        return;
    if (c->hy_css) {
        if (c->hy_cur < c->hy_base)     /* it was not our queue: go on as before */
            c->hy_css = 0;
    } else if (c->hy_last != HY_NONE) {
        uint32_t thresh = max32(4000, min32(c->hy_last / 8, 16000));
        if (c->hy_cur >= c->hy_last + thresh) {
            c->hy_base = c->hy_cur;
            c->hy_css = 5;
        }
    }
}

void cc_reduce(struct tcp_cc *c, uint32_t mss, uint32_t flight)
{
    /* Fast convergence (4.7), then figure 5. */
    c->wmax = c->cwnd < c->wmax ? (uint32_t)((uint64_t)c->cwnd * 17 / 20) : c->cwnd;
    c->cwnd_prior = c->cwnd;
    c->ssthresh = max32((uint32_t)((uint64_t)min32(flight, c->cwnd) * 7 / 10), 2 * mss);
    c->in_epoch = 0;
    c->hy_css = 0;
}

void cc_timeout(struct tcp_cc *c, uint32_t mss, uint32_t flight, int again)
{
    if (!again)                 /* RFC 5681 3.1: held constant when the same segment times out again */
        cc_reduce(c, mss, flight);
    c->wmax = 0;                /* 4.8: K = 0 and W_max = cwnd when congestion avoidance begins */
    c->in_epoch = 0;
    c->cwnd = mss;
}

void cc_ece(struct tcp_cc *c, uint32_t mss, uint32_t flight)
{
    cc_reduce(c, mss, flight);
    c->cwnd = max32((uint32_t)((uint64_t)min32(flight, c->cwnd) * 7 / 10), mss);
}

void cc_recovery(struct tcp_cc *c, uint32_t recover_fs)
{
    c->prr_delivered = c->prr_out = 0;
    c->prr_fs = max32(recover_fs, 1);
}

void cc_prr(struct tcp_cc *c, uint32_t mss, uint32_t delivered, uint32_t inflight, int safe)
{
    if (!delivered)
        return;
    c->prr_delivered += delivered;
    int64_t snd;
    if (inflight > c->ssthresh) {
        snd = (int64_t)(((uint64_t)c->prr_delivered * c->ssthresh + c->prr_fs - 1) / c->prr_fs) - c->prr_out;
    } else {
        snd = (int64_t)c->prr_delivered - c->prr_out;
        if (snd < (int64_t)delivered)
            snd = delivered;
        if (safe)
            snd += mss;
        if (snd > (int64_t)c->ssthresh - inflight)
            snd = (int64_t)c->ssthresh - inflight;
    }
    if (snd < 0)
        snd = 0;
    if (!c->prr_out && !snd)
        snd = mss;              /* the fast retransmit itself */
    c->cwnd = max32(min32(inflight + (uint32_t)snd, CC_INF / 2), mss);
}

void cc_recovered(struct tcp_cc *c) { c->cwnd = c->ssthresh; }
