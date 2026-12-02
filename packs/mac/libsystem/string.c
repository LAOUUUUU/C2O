/* libSystem v0 (Mac track M2): <string.h> and the fortified variants.
 *
 * Knowledge: the C standard and POSIX descriptions of each function; the
 * public macOS SDK headers (string.h, secure/_string.h) for names and
 * prototypes only; and behaviour observed by running small programs on
 * macOS (strerror texts, strerror_r results, that strcmp returns -1/0/1
 * while strcasecmp returns the byte difference, that unknown errors set
 * errno to EINVAL). Our own code.
 *
 * Plain English: byte loops for the str* functions, word-at-a-time for
 * memcpy, memmove and memset. The dylib is built with -fno-builtin, so no
 * function here may call itself through the compiler. The _chk functions
 * are what programs built with Apple's fortify call: if the write would
 * pass the end of the destination, they stop the program. */
#include "ls.h"

/* ---- helpers ---- */

/* Unaligned 8-byte access without undefined behaviour. */
typedef struct { uint64_t v; } __attribute__((packed, may_alias)) word_t;
#define W 8

static int sign(int d) { return (d > 0) - (d < 0); }

static unsigned char lower(unsigned char c) { return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c; }

/* ---- memory ---- */

static void copy_forward(unsigned char *d, const unsigned char *s, size_t n) {
    while (n >= W) {
        ((word_t *)d)->v = ((const word_t *)s)->v;
        d += W; s += W; n -= W;
    }
    while (n--) *d++ = *s++;
}

static void copy_backward(unsigned char *d, const unsigned char *s, size_t n) {
    d += n; s += n;
    while (n >= W) {
        d -= W; s -= W; n -= W;
        ((word_t *)d)->v = ((const word_t *)s)->v;
    }
    while (n--) *--d = *--s;
}

LS_API void *LS(memcpy)(void *d, const void *s, size_t n) {
    copy_forward(d, s, n);
    return d;
}

LS_API void *LS(memmove)(void *d, const void *s, size_t n) {
    unsigned char *a = d;
    const unsigned char *b = s;
    if (a <= b || a >= b + n) copy_forward(a, b, n);
    else copy_backward(a, b, n);
    return d;
}

LS_API void *LS(memset)(void *d, int c, size_t n) {
    unsigned char *p = d;
    uint64_t pat = (unsigned char)c * 0x0101010101010101ull;
    while (n >= W) { ((word_t *)p)->v = pat; p += W; n -= W; }
    while (n--) *p++ = (unsigned char)c;
    return d;
}

LS_API int LS(memcmp)(const void *x, const void *y, size_t n) {
    const unsigned char *a = x, *b = y;
    for (; n; n--, a++, b++)
        if (*a != *b) return *a < *b ? -1 : 1;
    return 0;
}

LS_API int LS(bcmp)(const void *x, const void *y, size_t n) { return LS(memcmp)(x, y, n) != 0; }

LS_API void LS(bzero)(void *d, size_t n) { LS(memset)(d, 0, n); }

LS_API void *LS(memchr)(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    for (; n; n--, p++)
        if (*p == (unsigned char)c) return (void *)p;
    return 0;
}

LS_API void *LS(memccpy)(void *d, const void *s, int c, size_t n) {
    unsigned char *a = d;
    const unsigned char *b = s;
    for (; n; n--) {
        unsigned char ch = *b++;
        *a++ = ch;
        if (ch == (unsigned char)c) return a;
    }
    return 0;
}

LS_API void *LS(memmem)(const void *h, size_t hl, const void *nd, size_t nl) {
    const unsigned char *p = h, *q = nd;
    if (nl == 0 || hl < nl) return 0;       /* observed: macOS finds nothing for an empty needle */
    for (size_t i = 0; i + nl <= hl; i++)
        if (p[i] == q[0] && LS(memcmp)(p + i, q, nl) == 0) return (void *)(p + i);
    return 0;
}

/* ---- length, copy, concatenate ---- */

LS_API size_t LS(strlen)(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

LS_API size_t LS(strnlen)(const char *s, size_t max) {
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

LS_API char *LS(stpcpy)(char *d, const char *s) {
    while ((*d = *s++) != 0) d++;
    return d;
}

LS_API char *LS(strcpy)(char *d, const char *s) {
    LS(stpcpy)(d, s);
    return d;
}

LS_API char *LS(stpncpy)(char *d, const char *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) { d[i] = s[i]; i++; }
    char *end = d + i;
    for (; i < n; i++) d[i] = 0;
    return end;
}

LS_API char *LS(strncpy)(char *d, const char *s, size_t n) {
    LS(stpncpy)(d, s, n);
    return d;
}

LS_API char *LS(strcat)(char *d, const char *s) {
    LS(stpcpy)(d + LS(strlen)(d), s);
    return d;
}

LS_API char *LS(strncat)(char *d, const char *s, size_t n) {
    char *e = d + LS(strlen)(d);
    size_t i = 0;
    while (i < n && s[i]) { e[i] = s[i]; i++; }
    e[i] = 0;
    return d;
}

LS_API size_t LS(strlcpy)(char *d, const char *s, size_t n) {
    size_t sl = LS(strlen)(s);
    if (n) {
        size_t c = sl < n - 1 ? sl : n - 1;
        LS(memcpy)(d, s, c);
        d[c] = 0;
    }
    return sl;
}

LS_API size_t LS(strlcat)(char *d, const char *s, size_t n) {
    size_t dl = LS(strnlen)(d, n);
    size_t sl = LS(strlen)(s);
    if (dl == n) return n + sl;          /* no NUL in the first n bytes: nothing written */
    LS(strlcpy)(d + dl, s, n - dl);
    return dl + sl;
}

LS_API char *LS(strdup)(const char *s) {
    size_t n = LS(strlen)(s) + 1;
    char *p = LS(malloc)(n);
    if (p) LS(memcpy)(p, s, n);
    return p;
}

LS_API char *LS(strndup)(const char *s, size_t max) {
    size_t n = LS(strnlen)(s, max);
    char *p = LS(malloc)(n + 1);
    if (p) { LS(memcpy)(p, s, n); p[n] = 0; }
    return p;
}

/* ---- compare ---- */

LS_API int LS(strcmp)(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return sign((unsigned char)*a - (unsigned char)*b);
}

LS_API int LS(strncmp)(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return sign((unsigned char)*a - (unsigned char)*b);
        if (!*a) break;
    }
    return 0;
}

/* The case-blind compares return the difference of the lowered bytes (as macOS does). */
LS_API int LS(strcasecmp)(const char *a, const char *b) {
    for (;; a++, b++) {
        int d = lower((unsigned char)*a) - lower((unsigned char)*b);
        if (d || !*a) return d;
    }
}

LS_API int LS(strncasecmp)(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        int d = lower((unsigned char)*a) - lower((unsigned char)*b);
        if (d || !*a) return d;
    }
    return 0;
}

/* ---- search ---- */

LS_API char *LS(strchr)(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return 0;
    }
}

LS_API char *LS(strrchr)(const char *s, int c) {
    const char *last = 0;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char *)last;
    }
}

LS_API char *LS(strstr)(const char *h, const char *n) {
    size_t nl = LS(strlen)(n);
    if (nl == 0) return (char *)h;
    for (; *h; h++)
        if (*h == *n && LS(strncmp)(h, n, nl) == 0) return (char *)h;
    return 0;
}

LS_API char *LS(strcasestr)(const char *h, const char *n) {
    size_t nl = LS(strlen)(n);
    if (nl == 0) return (char *)h;
    for (; *h; h++)
        if (LS(strncasecmp)(h, n, nl) == 0) return (char *)h;
    return 0;
}

static int in_set(char c, const char *set) {
    for (; *set; set++)
        if (*set == c) return 1;
    return 0;
}

LS_API size_t LS(strspn)(const char *s, const char *accept) {
    size_t n = 0;
    while (s[n] && in_set(s[n], accept)) n++;
    return n;
}

LS_API size_t LS(strcspn)(const char *s, const char *reject) {
    size_t n = 0;
    while (s[n] && !in_set(s[n], reject)) n++;
    return n;
}

LS_API char *LS(strpbrk)(const char *s, const char *set) {
    s += LS(strcspn)(s, set);
    return *s ? (char *)s : 0;
}

/* ---- tokens ---- */

LS_API char *LS(strsep)(char **sp, const char *delim) {
    char *s = *sp;
    if (!s) return 0;
    char *e = s + LS(strcspn)(s, delim);
    if (*e) { *e = 0; *sp = e + 1; }
    else *sp = 0;
    return s;
}

LS_API char *LS(strtok_r)(char *s, const char *delim, char **save) {
    if (!s) s = *save;
    if (!s) return 0;
    s += LS(strspn)(s, delim);
    if (!*s) { *save = 0; return 0; }
    char *e = s + LS(strcspn)(s, delim);
    if (*e) { *e = 0; *save = e + 1; }
    else *save = 0;
    return s;
}

LS_API char *LS(strtok)(char *s, const char *delim) {
    static char *state;
    return LS(strtok_r)(s, delim, &state);
}

/* ---- error texts (what macOS prints; 0..106, then 107 on this macOS) ---- */

static const char *const errtext[] = {
    "Undefined error: 0", "Operation not permitted", "No such file or directory", "No such process",
    "Interrupted system call", "Input/output error", "Device not configured", "Argument list too long",
    "Exec format error", "Bad file descriptor", "No child processes", "Resource deadlock avoided",
    "Cannot allocate memory", "Permission denied", "Bad address", "Block device required",
    "Resource busy", "File exists", "Cross-device link", "Operation not supported by device",
    "Not a directory", "Is a directory", "Invalid argument", "Too many open files in system",
    "Too many open files", "Inappropriate ioctl for device", "Text file busy", "File too large",
    "No space left on device", "Illegal seek", "Read-only file system", "Too many links",
    "Broken pipe", "Numerical argument out of domain", "Result too large", "Resource temporarily unavailable",
    "Operation now in progress", "Operation already in progress", "Socket operation on non-socket",
    "Destination address required", "Message too long", "Protocol wrong type for socket",
    "Protocol not available", "Protocol not supported", "Socket type not supported", "Operation not supported",
    "Protocol family not supported", "Address family not supported by protocol family",
    "Address already in use", "Can't assign requested address", "Network is down", "Network is unreachable",
    "Network dropped connection on reset", "Software caused connection abort", "Connection reset by peer",
    "No buffer space available", "Socket is already connected", "Socket is not connected",
    "Can't send after socket shutdown", "Too many references: can't splice", "Operation timed out",
    "Connection refused", "Too many levels of symbolic links", "File name too long", "Host is down",
    "No route to host", "Directory not empty", "Too many processes", "Too many users",
    "Disc quota exceeded", "Stale NFS file handle", "Too many levels of remote in path", "RPC struct is bad",
    "RPC version wrong", "RPC prog. not avail", "Program version wrong", "Bad procedure for program",
    "No locks available", "Function not implemented", "Inappropriate file type or format",
    "Authentication error", "Need authenticator", "Device power is off", "Device error",
    "Value too large to be stored in data type", "Bad executable (or shared library)",
    "Bad CPU type in executable", "Shared library version mismatch", "Malformed Mach-o file",
    "Operation canceled", "Identifier removed", "No message of desired type", "Illegal byte sequence",
    "Attribute not found", "Bad message", "EMULTIHOP (Reserved)", "No message available on STREAM",
    "ENOLINK (Reserved)", "No STREAM resources", "Not a STREAM", "Protocol error", "STREAM ioctl timeout",
    "Operation not supported on socket", "Policy not found", "State not recoverable", "Previous owner died",
    "Interface output queue is full", "Capabilities insufficient",
};
#define NERR ((int)(sizeof errtext / sizeof errtext[0]))

/* "Unknown error: N" into buf (size n, truncating, always NUL-ended when n > 0). */
static void unknown_text(int e, char *buf, size_t n) {
    char tmp[40];
    size_t i = 0;
    static const char pre[] = "Unknown error: ";
    for (; i < sizeof pre - 1; i++) tmp[i] = pre[i];
    unsigned int u = e < 0 ? 0u - (unsigned int)e : (unsigned int)e;
    char dig[12];
    int nd = 0;
    do { dig[nd++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (e < 0) tmp[i++] = '-';
    while (nd) tmp[i++] = dig[--nd];
    tmp[i] = 0;
    if (n == 0) return;
    size_t c = i < n - 1 ? i : n - 1;
    LS(memcpy)(buf, tmp, c);
    buf[c] = 0;
}

LS_API char *LS(strerror)(int e) {
    static char buf[40];
    if (e >= 0 && e < NERR) return (char *)errtext[e];
    unknown_text(e, buf, sizeof buf);
    LS_ERRNO = LS_EINVAL;
    return buf;
}

LS_API int LS(strerror_r)(int e, char *buf, size_t n) {
    if (e < 0 || e >= NERR) {
        unknown_text(e, buf, n);
        return LS_EINVAL;
    }
    size_t l = LS(strlen)(errtext[e]);
    if (n) {
        size_t c = l < n - 1 ? l : n - 1;
        LS(memcpy)(buf, errtext[e], c);
        buf[c] = 0;
    }
    return l < n ? 0 : LS_ERANGE;
}

/* ---- fortified variants: stop the program if the write would pass dstlen ---- */

static void overflow(void) { __ls_fatal("buffer overflow detected"); }

LS_API void *LS(__memcpy_chk)(void *d, const void *s, size_t n, size_t dl) {
    if (n > dl) overflow();
    return LS(memcpy)(d, s, n);
}

LS_API void *LS(__memmove_chk)(void *d, const void *s, size_t n, size_t dl) {
    if (n > dl) overflow();
    return LS(memmove)(d, s, n);
}

LS_API void *LS(__memset_chk)(void *d, int c, size_t n, size_t dl) {
    if (n > dl) overflow();
    return LS(memset)(d, c, n);
}

LS_API void *LS(__memccpy_chk)(void *d, const void *s, int c, size_t n, size_t dl) {
    if (n > dl) overflow();
    return LS(memccpy)(d, s, c, n);
}

LS_API char *LS(__strcpy_chk)(char *d, const char *s, size_t dl) {
    if (LS(strlen)(s) + 1 > dl) overflow();
    return LS(strcpy)(d, s);
}

LS_API char *LS(__stpcpy_chk)(char *d, const char *s, size_t dl) {
    if (LS(strlen)(s) + 1 > dl) overflow();
    return LS(stpcpy)(d, s);
}

LS_API char *LS(__strncpy_chk)(char *d, const char *s, size_t n, size_t dl) {
    if (n > dl) overflow();
    return LS(strncpy)(d, s, n);
}

LS_API char *LS(__stpncpy_chk)(char *d, const char *s, size_t n, size_t dl) {
    if (n > dl) overflow();
    return LS(stpncpy)(d, s, n);
}

LS_API char *LS(__strcat_chk)(char *d, const char *s, size_t dl) {
    if (LS(strlen)(d) + LS(strlen)(s) + 1 > dl) overflow();
    return LS(strcat)(d, s);
}

LS_API char *LS(__strncat_chk)(char *d, const char *s, size_t n, size_t dl) {
    if (LS(strlen)(d) + LS(strnlen)(s, n) + 1 > dl) overflow();
    return LS(strncat)(d, s, n);
}

LS_API size_t LS(__strlcpy_chk)(char *d, const char *s, size_t n, size_t dl) {
    size_t sl = LS(strlen)(s);
    size_t w = n ? (sl < n - 1 ? sl : n - 1) + 1 : 0;   /* bytes written, NUL included */
    if (w > dl) overflow();
    return LS(strlcpy)(d, s, n);
}

LS_API size_t LS(__strlcat_chk)(char *d, const char *s, size_t n, size_t dl) {
    size_t dlen = LS(strnlen)(d, n);
    if (dlen < n) {
        size_t sl = LS(strlen)(s);
        size_t room = n - dlen - 1;
        if (dlen + (sl < room ? sl : room) + 1 > dl) overflow();
    }
    return LS(strlcat)(d, s, n);
}
