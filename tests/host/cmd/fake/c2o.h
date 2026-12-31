/* Stands in for user/lib/c2o.h on the host: the calls /bin/c2o makes, which
 * test_c2o_run.c answers. Our own code. */
#ifndef C2O_USER_H
#define C2O_USER_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "c2o_abi.h"
#define P(s) (s), sizeof(s) - 1
long sys_socket(long family, long type, long proto, long flags);
long sys_connect(long fd, const struct c2o_sockaddr *a, size_t len);
long sys_connect_until(long fd, const struct c2o_sockaddr *a, size_t len, long flags, uint64_t deadline);
long sys_bind(long fd, const struct c2o_sockaddr *a, size_t len);
long sys_listen(long fd, long backlog);
long sys_accept(long fd, struct c2o_sockaddr *peer, size_t len, long flags, uint64_t deadline);
long sys_shutdown(long fd, long how);
long sys_send_batch(long fd, struct c2o_sockmsg *m, long n, long flags);
long sys_recv_batch(long fd, struct c2o_sockmsg *m, long n, long flags);
long sys_net_config(long op, void *arg, size_t len);
long sys_wait_many(const struct c2o_wait *w, long n, uint64_t deadline, long flags);
long sys_clock_ns(long clock);
long sys_open(const char *path, size_t len, long flags);
long sys_close(long fd);
long sys_read(int fd, void *b, size_t n);
long sys_write(int fd, const void *b, size_t n);
long sys_fstatx(long fd, struct c2o_statx *st);
long sys_statx(const char *path, size_t len, long flags, struct c2o_statx *st);
long sys_devctl(long fd, uint32_t op, void *arg, size_t len);
long sys_statfs(const char *path, size_t len, struct c2o_statfs *st);
long sys_mount(const char *src, size_t sl, const char *path, size_t pl, long kind, long flags);
long sys_umount(const char *path, size_t len, long flags);
long sys_sync(void);
long sys_pack_list(struct c2o_packinfo *p, long max);
long sys_pack_install(const char *path, size_t len);
long sys_pack_remove(const char *name, size_t len);
#endif
