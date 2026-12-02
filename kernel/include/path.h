/* Path names (K6). Every path the kernel works with is first turned into
 * one canonical absolute form: "/" or "/a/b", no empty, "." or ".."
 * components, no trailing slash. With no symbolic links this lexical form
 * names exactly the file the path walk would reach, so ".." needs no
 * parent pointers and the working directory is just a canonical string.
 * One consequence: "file/.." is "." lexically, so "/etc/motd/.." resolves
 * to "/etc" without checking that motd is a directory (a walk would say
 * ENOTDIR). Symbolic links, when they come, need a real walk. */
#ifndef C2O_PATH_H
#define C2O_PATH_H
#include <stddef.h>

/* Join cwd (canonical) and path (len bytes, absolute or relative) into
 * out[C2O_PATH_MAX]. Returns the length of out, or C2O_EINVAL (empty, or
 * a NUL inside), C2O_ENAMETOOLONG (path too long, a component over
 * C2O_NAME_MAX, or a result that doesn't fit). ".." at the root stays at
 * the root. */
int path_resolve(const char *cwd, const char *path, size_t len, char *out);

/* Split a canonical path other than "/" into its parent (written to
 * parent[C2O_PATH_MAX]) and its last component (a pointer into abs).
 * Returns the last component's length, or C2O_EINVAL for "/". */
int path_split(const char *abs, char *parent, const char **name);
/* K10: a buffer of C2O_PATH_MAX bytes (one page) for a path, so 4 KiB
 * paths never sit on a 16 KiB kernel stack. 0 when out of memory;
 * path_put(0) does nothing. */
char *path_get(void);
void path_put(char *p);
#endif
