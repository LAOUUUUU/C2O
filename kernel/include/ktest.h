/* Boot-time test hooks (c2o.test=...). */
#ifndef C2O_KTEST_H
#define C2O_KTEST_H
void ktest_sched(const char *name);
void ktest_user(const char *name);
void ktest_fs(const char *name);
void ktest_pack(const char *name);   /* K7: module-kernel, pack-kernel, pack-shell, pack-all */
void ktest_exec(const char *name);   /* K8: user-env, user-pie, k8-hooks, user-vm, k8-all */
void ktest_harden(const char *name); /* pan, pauth-cpus, pauth-ret */
void run_init(void);   /* main.c: /bin/sh as init, until it ends */
#endif
