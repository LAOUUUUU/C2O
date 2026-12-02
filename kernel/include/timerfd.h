/* Timer descriptors (K11b, decision 026; c2o_abi.h for the rules). */
#ifndef C2O_TIMERFD_H
#define C2O_TIMERFD_H
#include <stdint.h>
struct process;
long timerfd_create(struct process *p, uint64_t flags);   /* an fd or an error */
long timerfd_set(struct process *p, long fd, uint64_t deadline, uint64_t period, uint64_t flags);
#endif
