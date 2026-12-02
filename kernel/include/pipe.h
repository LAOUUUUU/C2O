/* Pipes (K9, kernel/fs/pipe.c): a 64 KiB ring between a read end and a
 * write end, each an open file of its own. */
#ifndef C2O_PIPE_H
#define C2O_PIPE_H
#include "vfs.h"

/* Two new open files: 0, or C2O_ENOMEM. */
int pipe_create(struct file **rd, struct file **wr);
#endif
