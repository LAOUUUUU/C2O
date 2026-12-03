/* Channels (K11b, decision 026; c2o_abi.h for the rules, chanq.h for the
 * queues). */
#ifndef C2O_CHAN_H
#define C2O_CHAN_H
#include <stdint.h>
struct process;
/* Each takes user addresses; 0 or an error. */
long chan_create(struct process *p, uint64_t fds);
long chan_write(struct process *p, long fd, uint64_t msg, uint64_t flags);
long chan_read(struct process *p, long fd, uint64_t msg, uint64_t flags);
/* Channels alive in the machine, and bytes queued in them (tests). */
void chan_totals(uint64_t *channels, uint64_t *bytes);
/* Makers with live channels (tests). */
uint64_t chan_makers(void);
#endif
