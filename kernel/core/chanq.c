/* Channel queues (chanq.h). Our own code. */
#include "chanq.h"

void chanq_init(struct chan_end *a, struct chan_end *b) {
    *a = (struct chan_end){ .peer = b };
    *b = (struct chan_end){ .peer = a };
    a->tail = &a->head;
    b->tail = &b->head;
}

int chanq_room(const struct chan_end *to) {
    return to->msgs < C2O_CHAN_QUEUE_MSGS && to->bytes + C2O_CHAN_BYTES <= C2O_CHAN_QUEUE_BYTES;
}

int chanq_push(struct chan_end *to, struct chan_msg *m) {
    uint32_t ends = 0;
    if (to->closed) return C2O_EPIPE;
    for (uint32_t i = 0; i < m->nfds; i++) {
        struct chan_end *e = m->end[i];
        if (!e) continue;
        if (e == to || e == to->peer) return C2O_EINVAL;
        if (e->ends_queued) return C2O_EBUSY;
        ends++;
    }
    if (ends && to->inflight) return C2O_EAGAIN;
    if (to->msgs >= C2O_CHAN_QUEUE_MSGS || to->bytes + m->len > C2O_CHAN_QUEUE_BYTES) return C2O_EAGAIN;
    for (uint32_t i = 0; i < m->nfds; i++)
        if (m->end[i]) m->end[i]->inflight++;
    to->ends_queued += ends;
    to->msgs++;
    to->bytes += m->len;
    m->next = 0;
    *to->tail = m;
    to->tail = &m->next;
    return 0;
}

struct chan_msg *chanq_pop(struct chan_end *e) {
    struct chan_msg *m = e->head;
    if (!m) return 0;
    if (!(e->head = m->next)) e->tail = &e->head;
    m->next = 0;
    e->msgs--;
    e->bytes -= m->len;
    for (uint32_t i = 0; i < m->nfds; i++)
        if (m->end[i]) {
            m->end[i]->inflight--;
            e->ends_queued--;
        }
    return m;
}

void chanq_close(struct chan_end *e) { e->closed = 1; }
