/* libSystem v0 (Mac track M2): the memory allocator (malloc, free, calloc,
 * realloc, reallocf, posix_memalign, aligned_alloc, valloc, malloc_size,
 * malloc_good_size).
 *
 * Knowledge: the C standard and POSIX for the contracts, the public SDK
 * headers (stdlib.h, malloc/malloc.h) for prototypes, and behaviour seen
 * by running small programs on macOS (16-byte alignment, malloc(0) gives a
 * unique pointer, posix_memalign returns EINVAL for a bad alignment).
 * Our own code.
 *
 * Design:
 *   - Every block has a 16-byte header just before the user pointer. Its
 *     tag mixes the header's own address with a state, so a pointer that
 *     is not ours, or a block freed twice, is caught cheaply.
 *   - Blocks up to 128 KiB come from size classes (16-byte steps up to
 *     128 bytes, then four steps per doubling). Classes up to 2 KiB are
 *     carved from 64 KiB chunks, bigger ones from 1 MiB chunks, by a bump
 *     pointer; each class has a free list. Pooled memory is never given
 *     back to the system.
 *   - Bigger blocks get their own mapping and are unmapped on free.
 *   - Alignments above 16 over-allocate and put a small "aligned" header
 *     in front of the user pointer that points at the real block.
 *
 *   - Every mapping the allocator owns (chunks and large blocks) is in a
 *     sorted table of address ranges, so free and malloc_size never read
 *     a "header" outside memory we own: a foreign pointer is reported (free)
 *     or gives 0 (malloc_size), as on macOS, instead of faulting.
 *
 * One thread only until M5: there are no locks anywhere in this file. */
#include "ls.h"

#define HDR 16
#define ST_LIVE 1                         /* pooled block in use */
#define ST_FREE 2                         /* pooled block on a free list */
#define ST_LARGE 3                        /* own mapping */
#define ST_ALIGNED 4                      /* points at the real block */

#define POOL_MAX 131072                   /* largest pooled request */
#define SMALL_MAX 2048
#define NCLASS 48
#define NSMALL 24                         /* classes 0..23 are <= SMALL_MAX */
#define SMALL_CHUNK (64 * 1024)
#define MED_CHUNK (1024 * 1024)

typedef struct hdr {
    uint64_t tag;
    uint64_t info;                        /* class / mapping length / real block */
} hdr;

typedef struct { unsigned char *cur, *end; } region;

static void *free_list[NCLASS];
static region small_reg, med_reg;

/* ---- the mappings we own: sorted [lo, hi) ranges in a growing table ---- */
typedef struct { uintptr_t lo, hi; } span;
static span *spans;
static size_t nspans, capspans;

/* The first span whose hi is above a (binary search). */
static size_t span_find(uintptr_t a) {
    size_t lo = 0, hi = nspans;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (spans[mid].hi <= a) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* [a, a + n) lies inside one mapping we own. */
static int owned(uintptr_t a, size_t n) {
    size_t i = span_find(a);
    return i < nspans && spans[i].lo <= a && n <= spans[i].hi - a;
}

static int span_add(uintptr_t lo, uintptr_t hi) {
    if (nspans == capspans) {
        size_t cap = capspans ? capspans * 2 : LS_PAGE / sizeof(span);
        span *t = LS(mmap)(0, cap * sizeof(span), LS_PROT_READ | LS_PROT_WRITE, LS_MAP_ANON | LS_MAP_PRIVATE, -1, 0);
        if (t == LS_MAP_FAILED) return -1;
        if (nspans) LS(memcpy)(t, spans, nspans * sizeof(span));
        if (spans) LS(munmap)(spans, capspans * sizeof(span));
        spans = t;
        capspans = cap;
    }
    size_t i = span_find(lo);
    LS(memmove)(spans + i + 1, spans + i, (nspans - i) * sizeof(span));
    spans[i] = (span){ lo, hi };
    nspans++;
    return 0;
}

static void span_del(uintptr_t lo) {
    size_t i = span_find(lo);
    if (i < nspans && spans[i].lo == lo) {
        LS(memmove)(spans + i, spans + i + 1, (nspans - i - 1) * sizeof(span));
        nspans--;
    }
}

/* mmap'd memory the table knows about, or LS_MAP_FAILED (errno ENOMEM). */
static void *map_owned(size_t len) {
    void *m = LS(mmap)(0, len, LS_PROT_READ | LS_PROT_WRITE, LS_MAP_ANON | LS_MAP_PRIVATE, -1, 0);
    if (m != LS_MAP_FAILED && span_add((uintptr_t)m, (uintptr_t)m + len)) {
        LS(munmap)(m, len);
        m = LS_MAP_FAILED;
    }
    if (m == LS_MAP_FAILED) LS_ERRNO = LS_ENOMEM;
    return m;
}

static uint64_t make_tag(const hdr *h, int state) {
    return (((uint64_t)(uintptr_t)h * 0x9E3779B97F4A7C15ull) & ~7ull) | (uint64_t)state;
}

static int msb(size_t x) { return 63 - __builtin_clzl(x); }

/* ---- size classes ---- */
static int class_of(size_t n) {
    if (n <= 128) return n ? (int)((n + 15) / 16) - 1 : 0;
    int e = msb(n - 1);
    return 8 + (e - 7) * 4 + (int)((n - 1) >> (e - 2)) - 4;
}

static size_t class_size(int idx) {
    if (idx < 8) return (size_t)(idx + 1) * 16;
    int j = idx - 8, e = 7 + j / 4, q = 4 + j % 4;
    return (size_t)(q + 1) << (e - 2);
}

/* Look at the header of a user pointer. Returns 0 if it is not ours. */
static hdr *check_header(const void *p, int *state) {
    if (!p || ((uintptr_t)p & 15) || !owned((uintptr_t)p - HDR, HDR)) return 0;
    hdr *h = (hdr *)p - 1;
    int st = (int)(h->tag & 7);
    if (st < ST_LIVE || st > ST_ALIGNED || h->tag != make_tag(h, st)) return 0;
    *state = st;
    return h;
}

/* ---- pooled blocks ---- */
static void *pool_alloc(size_t n, int *fresh) {
    int idx = class_of(n);
    *fresh = 0;
    hdr *h = free_list[idx];
    if (h) {
        h = (hdr *)((unsigned char *)h - HDR);
        if (h->tag != make_tag(h, ST_FREE)) __ls_fatal("malloc: free list corrupted");
        free_list[idx] = *(void **)(h + 1);
    } else {
        size_t stride = class_size(idx) + HDR;
        region *r = idx < NSMALL ? &small_reg : &med_reg;
        if ((size_t)(r->end - r->cur) < stride) {
            size_t sz = idx < NSMALL ? SMALL_CHUNK : MED_CHUNK;
            void *m = map_owned(sz);
            if (m == LS_MAP_FAILED) return 0;
            r->cur = m;
            r->end = r->cur + sz;
        }
        h = (hdr *)r->cur;
        r->cur += stride;
        *fresh = 1;
    }
    h->tag = make_tag(h, ST_LIVE);
    h->info = (uint64_t)idx;
    return h + 1;
}

/* ---- the core: any size, any state; *fresh = memory known to be zero ---- */
static void *alloc_block(size_t n, int *fresh) {
    if (n > SIZE_MAX / 2) { LS_ERRNO = LS_ENOMEM; return 0; }
    if (n <= POOL_MAX) return pool_alloc(n, fresh);
    size_t len = (n + HDR + LS_PAGE - 1) & ~(size_t)(LS_PAGE - 1);
    void *m = map_owned(len);
    if (m == LS_MAP_FAILED) return 0;
    hdr *h = m;
    h->tag = make_tag(h, ST_LARGE);
    h->info = len;
    *fresh = 1;
    return h + 1;
}

/* Usable size of a block with a real (non-aligned) header. */
static size_t usable(const hdr *h, int state) {
    return state == ST_LARGE ? (size_t)h->info - HDR : class_size((int)h->info);
}

static void release(hdr *h, int state) {
    if (state == ST_LARGE) {
        span_del((uintptr_t)h);
        LS(munmap)(h, (size_t)h->info);
        return;
    }
    if (state == ST_FREE) __ls_fatal("free: pointer not allocated");
    int idx = (int)h->info;
    h->tag = make_tag(h, ST_FREE);
    *(void **)(h + 1) = free_list[idx];
    free_list[idx] = h + 1;
}

LS_API void *LS(malloc)(size_t n) {
    int fresh;
    return alloc_block(n, &fresh);
}

LS_API void LS(free)(void *p) {
    if (!p) return;
    int st;
    hdr *h = check_header(p, &st);
    if (!h) __ls_fatal("free: pointer not allocated");
    if (st == ST_ALIGNED) {
        p = (void *)(uintptr_t)h->info;
        h = check_header(p, &st);
        if (!h || st == ST_ALIGNED) __ls_fatal("free: pointer not allocated");
    }
    release(h, st);
}

LS_API void *LS(calloc)(size_t count, size_t size) {
    size_t n;
    if (__builtin_mul_overflow(count, size, &n)) { LS_ERRNO = LS_ENOMEM; return 0; }
    int fresh;
    void *p = alloc_block(n, &fresh);
    if (p && !fresh) LS(memset)(p, 0, n);
    return p;
}

LS_API size_t LS(malloc_size)(const void *p) {
    int st;
    hdr *h = check_header(p, &st);
    if (!h || st == ST_FREE) return 0;
    if (st == ST_ALIGNED) {
        const unsigned char *real = (const unsigned char *)(uintptr_t)h->info;
        int rs;
        hdr *rh = check_header(real, &rs);
        if (!rh || rs == ST_ALIGNED || rs == ST_FREE) return 0;
        return usable(rh, rs) - (size_t)((const unsigned char *)p - real);
    }
    return usable(h, st);
}

size_t LS(malloc_good_size)(size_t n);
LS_API size_t LS(malloc_good_size)(size_t n) {
    if (n <= POOL_MAX) return class_size(class_of(n));
    return (n + HDR + LS_PAGE - 1) / LS_PAGE * LS_PAGE - HDR;
}

/* Grow the newest block of a region in place by taking more of the chunk. */
static int grow_in_place(hdr *h, size_t n) {
    int old = (int)h->info, idx = class_of(n);
    region *r = old < NSMALL ? &small_reg : &med_reg;
    if ((idx < NSMALL) != (old < NSMALL)) return 0;
    unsigned char *end = (unsigned char *)h + HDR + class_size(old);
    if (end != r->cur) return 0;
    size_t extra = class_size(idx) - class_size(old);
    if ((size_t)(r->end - r->cur) < extra) return 0;
    r->cur += extra;
    h->tag = make_tag(h, ST_LIVE);
    h->info = (uint64_t)idx;
    return 1;
}

LS_API void *LS(realloc)(void *p, size_t n) {
    if (!p) return LS(malloc)(n);
    int st;
    hdr *h = check_header(p, &st);
    if (!h || st == ST_FREE) __ls_fatal("realloc: pointer not allocated");
    size_t have = LS(malloc_size)(p);
    if (n <= have && n >= have / 4) return p;           /* shrink (or fit) in place */
    if (n > have && st == ST_LIVE && n <= POOL_MAX && grow_in_place(h, n)) return p;
    int fresh;
    void *q = alloc_block(n, &fresh);
    if (!q) return 0;                                   /* errno set; p untouched */
    LS(memcpy)(q, p, n < have ? n : have);
    LS(free)(p);
    return q;
}

LS_API void *LS(reallocf)(void *p, size_t n) {
    void *q = LS(realloc)(p, n);
    if (!q && p) LS(free)(p);
    return q;
}

/* Alignments above 16: over-allocate, then point into the block. */
static void *aligned_block(size_t align, size_t n) {
    if (align <= 16) return LS(malloc)(n);
    if (n > SIZE_MAX / 2 || align > SIZE_MAX / 4) { LS_ERRNO = LS_ENOMEM; return 0; }
    int fresh;
    unsigned char *real = alloc_block(n + align, &fresh);
    if (!real) return 0;
    uintptr_t q = ((uintptr_t)real + align - 1) & ~(uintptr_t)(align - 1);
    if (q == (uintptr_t)real) return real;
    hdr *h = (hdr *)q - 1;                               /* lies inside the real block */
    h->tag = make_tag(h, ST_ALIGNED);
    h->info = (uint64_t)(uintptr_t)real;
    return (void *)q;
}

LS_API int LS(posix_memalign)(void **out, size_t align, size_t n) {
    if (align < sizeof(void *) || (align & (align - 1))) return LS_EINVAL;
    int saved = LS_ERRNO;
    void *p = aligned_block(align, n);
    if (!p) {
        int e = LS_ERRNO;
        LS_ERRNO = saved;
        return e ? e : LS_ENOMEM;
    }
    *out = p;
    return 0;
}

LS_API void *LS(aligned_alloc)(size_t align, size_t n) {
    if (!align || (align & (align - 1))) { LS_ERRNO = LS_EINVAL; return 0; }
    return aligned_block(align, n);
}

LS_API void *LS(valloc)(size_t n) { return aligned_block(LS_PAGE, n); }
