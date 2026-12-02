/* memset, memcpy and memmove for our ntdll: clang lowers struct
 * initialisation and copies to these calls even in freestanding code, and
 * ntdll links with no library. Byte loops through volatile pointers, so the
 * compiler can't turn them back into calls to themselves. Our own code. */
#include <stddef.h>

void *memset(void *d, int c, size_t n) {
    volatile unsigned char *p = d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n) {
    volatile unsigned char *p = d;
    const volatile unsigned char *q = s;
    while (n--) *p++ = *q++;
    return d;
}

void *memmove(void *d, const void *s, size_t n) {
    volatile unsigned char *p = d;
    const volatile unsigned char *q = s;
    if (p < q) {
        while (n--) *p++ = *q++;
    } else {
        p += n;
        q += n;
        while (n--) *--p = *--q;
    }
    return d;
}
