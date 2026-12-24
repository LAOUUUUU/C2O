/* Boot-time test hooks (c2o.test=...). */
#ifndef C2O_KTEST_H
#define C2O_KTEST_H
void ktest_sched(const char *name);
void ktest_user(const char *name);
void ktest_fs(const char *name);
void ktest_pack(const char *name);   /* K7: module-kernel, pack-kernel, pack-shell, pack-all */
void ktest_exec(const char *name);   /* K8: user-env, user-pie, k8-hooks, user-vm, k8-all */
void ktest_harden(const char *name); /* pan, pauth-cpus, pauth-ret */
void ktest_k9(const char *name);     /* K9: uthreads, futex, signals, pipes, k9-hooks, k9-stress, k9-all */
void ktest_k11a(const char *name);   /* K11a: shm-objects, shm-stress, k11a-all */
void ktest_u1(void);                /* U1: permissions */
void ktest_k10(const char *name);    /* K10: k10-fs, k10-time, k10-random, k10-place, k10-unseeded, k10-all */
void ktest_k11b(const char *name);
void ktest_k11b_strict(void);    /* c2o.timing=strict: timing limits fail the test */   /* K11b: deadlines, timer-fds */
void ktest_disk(const char *name);  /* disk lane D1: disk-write, disk-read, disk-rw, disk-ro, disk-two, disk-none, disk-pressure, disk-dead, disk-ioerr, disk-9p-rw, disk-9p-ro, disk-9p-none, disk-9p-two, disk-gpt-ok, disk-gpt-backup, disk-gpt-bad, disk-gpt-ro, disk-gpt-gap, disk-cache, disk-crash, disk-timeout, disk-c2fs-ro, disk-c2fs-fold */
struct fdt;
void ktest_net(const struct fdt *f, int once);   /* N1: c2o.test=net (net-once: one run) with c2o.nettest=WORD,WORD...: /bin/nettest's arguments */
void ktest_pci(const struct fdt *f, const char *name);  /* G-utm (decision 028): pci-observe, pci-enum */
void run_init(void);   /* main.c: /bin/sh as init, until it ends */
#endif
