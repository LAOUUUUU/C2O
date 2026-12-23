/* The console as a terminal (K6): input bytes from the UART's interrupt
 * go through the line discipline (ldisc.h); readers block until a line is
 * finished. */
#ifndef C2O_TTY_H
#define C2O_TTY_H
#include <stddef.h>
#include "vfs.h"

/* Block until a line (or an end of input) is ready, then copy at most n
 * bytes of it to io. Bytes, 0 at the end of input, or C2O_EFAULT (checked
 * before anything is taken). */
long tty_read(const struct iobuf *io, size_t n);
/* Console output from io, in pieces that each stay together. */
long tty_write(const struct iobuf *io, size_t n);
/* Device control: C2O_DEVCTL_TTY_FOREGROUND (c2o_abi.h). */
long tty_devctl(uint32_t op, const struct iobuf *io, uint64_t len);
/* K11b: as vnode_ops.ready (a write is always ready). */
unsigned tty_ready(struct waitq **q);
#endif
