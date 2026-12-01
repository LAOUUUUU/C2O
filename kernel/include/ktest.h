/* Boot-time test hooks (c2o.test=...). */
#ifndef C2O_KTEST_H
#define C2O_KTEST_H
void ktest_sched(const char *name);
void ktest_user(const char *name);
void ktest_fs(const char *name);
void run_init(void);   /* main.c: /bin/sh as init, until it ends */
#endif
