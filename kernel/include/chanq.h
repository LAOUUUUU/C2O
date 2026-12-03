/* Channel queues (K11b, decision 026): the rules, as plain data. Two ends,
 * each with a queue of messages sent to it. Pure; the caller locks (one
 * lock for every channel: the rules look across them). Host-tested.
 *
 * A message may carry channel ends, so ends could sit in each other's
 * queues with nobody holding any: a leak. Two rules make that impossible:
 * a message with ends never enters the queue of an end that is itself in a
 * queue ("in flight"), and an end whose queue holds ends is never sent. So
 * the queue of an end in flight holds no ends: chains stop at depth one. */
#ifndef C2O_CHANQ_H
#define C2O_CHANQ_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"

struct chan_end;
struct file;

struct chan_msg {
    struct chan_msg *next;
    uint32_t len, nfds;
    struct c2o_sender from;
    struct file *file[C2O_CHAN_FDS];
    struct chan_end *end[C2O_CHAN_FDS];   /* the channel end file[i] is, or 0 */
    uint8_t data[];
};

struct chan_end {
    struct chan_end *peer;
    struct chan_msg *head, **tail;
    uint32_t msgs;
    uint64_t bytes;
    int closed;                  /* nobody holds it any more */
    uint32_t inflight;           /* times it is carried by a queued message */
    uint32_t ends_queued;        /* channel ends carried by its own queue */
};

void chanq_init(struct chan_end *a, struct chan_end *b);
/* Queue m for to (written at to->peer): 0, or C2O_EPIPE (to is closed),
 * C2O_EINVAL (it carries one of this channel's own ends), C2O_EBUSY (it
 * carries an end whose queue holds ends), C2O_EAGAIN (no room, or it
 * carries ends and to is in flight); nothing changes on an error. */
int chanq_push(struct chan_end *to, struct chan_msg *m);
int chanq_room(const struct chan_end *to);   /* 1 if a message of any size fits */
/* Take the first message out (its ends aren't in flight any more), or 0. */
struct chan_msg *chanq_pop(struct chan_end *e);
/* Nobody holds e any more: later pushes to it are C2O_EPIPE. The caller
 * pops what is left. */
void chanq_close(struct chan_end *e);
#endif
