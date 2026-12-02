/* wait_many (K11b, decision 026; c2o_abi.h for the rules). */
#ifndef C2O_WAITMANY_H
#define C2O_WAITMANY_H
#include <stdint.h>
struct process;
/* items: user address of struct c2o_wait[n]. */
long wait_many(struct process *p, uint64_t items, uint64_t n, uint64_t deadline, uint64_t flags);
#endif
