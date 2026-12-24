/* Stands in for user/lib/c2o.h when user/lib/win/win_client.c is built for the
 * host: the same calls, answered by fake.c. Our own code. */
#ifndef C2O_USER_H
#define C2O_USER_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "c2o_abi.h"

long sys_close(long fd);
long sys_mmap(uint64_t addr, uint64_t len, long prot, long flags, long fd, uint64_t off);
long sys_munmap(uint64_t addr, uint64_t len);
long sys_shm_create(uint64_t size, long flags);
long sys_clock_ns(long clock);
long sys_channel_create(int32_t fds[2]);
long sys_channel_write(long fd, const struct c2o_msg *m, long flags);
long sys_channel_read(long fd, struct c2o_msg *m, long flags);
long sys_wait_many(const struct c2o_wait *w, long n, uint64_t deadline, long flags);
#endif
