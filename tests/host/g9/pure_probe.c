/* What pure.sh has to refuse: a system call, and a call to somewhere else. Our
 * own code. */
#include <c2o.h>      /* user/lib's, not the one beside this file */

void probe(int fd);
void elsewhere(int fd);
#ifdef PROBE_CALL
void probe(int fd) { sys_close(fd); }
#else
void probe(int fd) { elsewhere(fd); }
#endif
