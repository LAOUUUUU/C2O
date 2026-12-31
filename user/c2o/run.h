/* Inside /bin/c2o only: what its commands share. Our own code. */
#ifndef C2O_RUN_H
#define C2O_RUN_H
#include "cmd.h"

extern const struct cmd_table c2o_table;

/* The commands: net.c, disk.c, packs.c, main.c. */
int run_all(struct cmd_run *r);
int run_help(struct cmd_run *r);
int run_version(struct cmd_run *r);
int run_net(struct cmd_run *r);
int run_ping(struct cmd_run *r);
int run_connect(struct cmd_run *r);
int run_listen(struct cmd_run *r);
int run_disk(struct cmd_run *r);
int run_mount(struct cmd_run *r);
int run_unmount(struct cmd_run *r);
int run_sync(struct cmd_run *r);
int run_packs(struct cmd_run *r);
int run_install(struct cmd_run *r);
int run_remove(struct cmd_run *r);

/* The short names: they take and print what the programs of these names
 * always did, also their errors (on fd 1, as "nc: connect: ..."). */
int old_netinfo(struct cmd_run *r, int argc, char **argv);
int old_ping(struct cmd_run *r, int argc, char **argv);
int old_nc(struct cmd_run *r, int argc, char **argv);
int old_df(struct cmd_run *r, int argc, char **argv);
int old_mount(struct cmd_run *r, int argc, char **argv);
int old_umount(struct cmd_run *r, int argc, char **argv);
int old_sync(struct cmd_run *r, int argc, char **argv);
int old_hub(struct cmd_run *r, int argc, char **argv);

/* Is it a terminal, open for reading? */
int is_terminal(int fd);
/* "<what>: <the error>" (what 0: the error alone) as r's name says it: the
 * exit code. */
int trouble(struct cmd_run *r, enum cmd_area area, const char *what, long e);
#endif
