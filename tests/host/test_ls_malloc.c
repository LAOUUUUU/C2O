/* libSystem v0 host tests: the allocator (malloc.c). A randomized stress
 * of 1,000,000+ operations against a model: every live block is filled
 * with a pattern derived from its id and checked before it is freed or
 * resized, which catches overlap and corruption that ASan cannot see
 * inside our own mapped heap. Our own code. */
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "ls.h"

size_t c2o_malloc_good_size(size_t n);
void *c2o_valloc(size_t n);

static uint64_t rng_state = 0x1234567887654321ull;
static uint64_t rnd(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}

static size_t random_size(void) {
    unsigned k = (unsigned)(rnd() % 100);
    if (k < 80) return rnd() % 300;
    if (k < 95) return rnd() % 4096;
    if (k < 99) return rnd() % 4 ? rnd() % 20000 : rnd() % 140000;
    return rnd() % 40 ? rnd() % 300000 : rnd() % (1024 * 1024 + 1);
}

typedef struct { unsigned char *p; size_t n; uint32_t id; size_t align; } blk;
#define MAXLIVE 3000
static blk live[MAXLIVE];
static uint32_t next_id = 1;

static unsigned char pat(uint32_t id, size_t i) { return (unsigned char)(id * 131u + i * 7u + (i >> 8)); }
static void fill(unsigned char *p, size_t n, uint32_t id) { for (size_t i = 0; i < n; i++) p[i] = pat(id, i); }
static int verify(const unsigned char *p, size_t n, uint32_t id) {
    for (size_t i = 0; i < n; i++) if (p[i] != pat(id, i)) return 0;
    return 1;
}

static int misuse_status(int kind, char *msg, size_t msgsz) {
    int fd[2];
    if (pipe(fd)) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fd[1], 2);
        close(fd[0]);
        unsigned char *a = c2o_malloc(40);
        unsigned char *page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (kind == 0) c2o_free(page + 64);               /* not ours */
        if (kind == 1) { c2o_free(a); c2o_free(a); }      /* double free */
        if (kind == 2) c2o_free(a + 1);                   /* misaligned */
        if (kind == 3) c2o_free(a + 16);                  /* inside a block */
        if (kind == 4) { c2o_free(page + 4096 + 16); }    /* the start of a page whose page before isn't mapped */
        if (kind == 5) { unsigned char *big = c2o_malloc(1 << 20); c2o_free(big); c2o_free(big); }   /* large, twice */
        _exit(0);
    }
    close(fd[1]);
    /* until EOF: the message comes in three writes, and closing early
     * would kill the child with SIGPIPE */
    size_t n = 0;
    ssize_t k;
    while (n < msgsz - 1 && (k = read(fd[0], msg + n, msgsz - 1 - n)) > 0) n += (size_t)k;
    msg[n] = 0;
    close(fd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -2;
}

int main(void) {
    /* ---- basics ---- */
    void *a = c2o_malloc(0), *b = c2o_malloc(0);
    CHECK(a && b && a != b);
    CHECK(((uintptr_t)a & 15) == 0 && c2o_malloc_size(a) >= 16);
    c2o_free(a);
    c2o_free(b);
    c2o_free(0);
    CHECK(c2o_malloc_size(0) == 0);
    CHECK(c2o_malloc(SIZE_MAX) == 0 && *c2o___error() == LS_ENOMEM);
    CHECK(c2o_calloc(SIZE_MAX / 2, 4) == 0 && *c2o___error() == LS_ENOMEM);     /* overflow */
    CHECK(c2o_calloc(0, 5) != 0);
    CHECK(c2o_malloc_good_size(1) == 16 && c2o_malloc_good_size(17) == 32 && c2o_malloc_good_size(129) >= 129);
    for (size_t n = 0; n < 300000; n += 1 + n / 7) CHECK(c2o_malloc_good_size(n) >= n);
    {
        unsigned char *p = c2o_malloc(100);
        CHECK(c2o_malloc_size(p) == c2o_malloc_good_size(100));
        fill(p, 100, 9);
        unsigned char *q = c2o_realloc(p, 10);
        CHECK(verify(q, 10, 9));
        q = c2o_realloc(q, 100000);
        CHECK(q && verify(q, 10, 9));
        c2o_free(q);
        void *r = c2o_realloc(0, 33);
        CHECK(r && c2o_malloc_size(r) >= 33);
        CHECK(c2o_reallocf(r, 64) != 0);
        CHECK(c2o_reallocf(0, SIZE_MAX) == 0);
        void *keep = c2o_malloc(8);
        void *r2 = c2o_reallocf(keep, SIZE_MAX);          /* fails: frees keep */
        CHECK(r2 == 0 && *c2o___error() == LS_ENOMEM);
        void *k2 = c2o_malloc(8);
        void *r3 = c2o_realloc(k2, SIZE_MAX);             /* fails: keeps k2 */
        CHECK(r3 == 0 && c2o_malloc_size(k2) >= 8);
        c2o_free(k2);
    }
    {   /* aligned allocation */
        void *p = 0;
        CHECK(c2o_posix_memalign(&p, 3, 8) == LS_EINVAL);
        CHECK(c2o_posix_memalign(&p, 0, 8) == LS_EINVAL);
        CHECK(c2o_posix_memalign(&p, 4, 8) == LS_EINVAL);        /* below sizeof(void*) */
        CHECK(c2o_posix_memalign(&p, 24, 8) == LS_EINVAL);
        CHECK(c2o_posix_memalign(&p, 64, SIZE_MAX) == LS_ENOMEM);
        for (size_t al = 8; al <= (1u << 20); al <<= 1)
            for (size_t n = 0; n < 5000; n += 1 + n / 2) {
                p = 0;
                CHECK(c2o_posix_memalign(&p, al, n) == 0);
                CHECK(p && ((uintptr_t)p & (al - 1)) == 0);
                CHECK(c2o_malloc_size(p) >= n);
                if (n) memset(p, 0x5a, n);
                if (n && al >= 64) {                              /* realloc of an aligned block */
                    unsigned char *q = c2o_realloc(p, n * 3);
                    CHECK(q && q[0] == 0x5a && q[n - 1] == 0x5a);
                    p = q;
                }
                c2o_free(p);
            }
        CHECK(c2o_aligned_alloc(3, 8) == 0 && *c2o___error() == LS_EINVAL);
        void *v = c2o_valloc(100);
        CHECK(v && ((uintptr_t)v & (LS_PAGE - 1)) == 0);
        c2o_free(v);
        void *al = c2o_aligned_alloc(256, 1000);
        CHECK(al && ((uintptr_t)al & 255) == 0);
        c2o_free(al);
    }
    {   /* large blocks are really unmapped (msync fails on unmapped memory) */
        unsigned char *p = c2o_malloc(1000000);
        unsigned char *base = p - 16;
        CHECK(msync(base, 4096, MS_ASYNC) == 0);
        c2o_free(p);
        CHECK(msync(base, 4096, MS_ASYNC) == -1);
        /* growing a large block moves it and unmaps the old one */
        p = c2o_malloc(200000);
        fill(p, 200000, 5);
        base = p - 16;
        unsigned char *q = c2o_realloc(p, 900000);
        CHECK(q && verify(q, 200000, 5));
        if (q != p) CHECK(msync(base, 4096, MS_ASYNC) == -1);
        c2o_free(q);
    }
    {   /* calloc is zeroed after reuse of dirty memory */
        for (int round = 0; round < 3; round++)
            for (size_t n = 1; n < 200000; n = n * 3 + 1) {
                unsigned char *p = c2o_malloc(n);
                memset(p, 0xaa, n);
                c2o_free(p);
                unsigned char *z = c2o_calloc(1, n);
                int zero = 1;
                for (size_t i = 0; i < n; i++) zero &= z[i] == 0;
                CHECK(zero);
                c2o_free(z);
            }
    }

    /* ---- the stress ---- */
    long ops = 0, failures_before = check_failures;
    size_t nlive = 0;
    while (ops < 1200000) {
        ops++;
        unsigned r = (unsigned)(rnd() % 100);
        if (nlive == 0 || (r < 40 && nlive < MAXLIVE)) {
            blk *e = &live[nlive];
            size_t n = random_size(), mode = rnd() % 10;
            e->align = 16;
            if (mode == 0) { e->p = c2o_calloc(1, n); if (e->p) { for (size_t i = 0; i < n; i++) if (e->p[i]) { CHECK(0); break; } } }
            else if (mode == 1) { e->align = (size_t)16 << (rnd() % 12); void *q = 0; CHECK(c2o_posix_memalign(&q, e->align, n) == 0); e->p = q; }
            else if (mode == 2) { size_t k = rnd() % 8 + 1; e->p = c2o_calloc(k, n / k); n = (n / k) * k; if (e->p) { for (size_t i = 0; i < n; i++) if (e->p[i]) { CHECK(0); break; } } }
            else e->p = c2o_malloc(n);
            if (!e->p) { CHECK(0); break; }
            e->n = n;
            e->id = next_id++;
            CHECK(((uintptr_t)e->p & (e->align - 1)) == 0);
            CHECK(c2o_malloc_size(e->p) >= n);
            fill(e->p, n, e->id);
            nlive++;
        } else {
            size_t i = rnd() % nlive;
            blk *e = &live[i];
            if (!verify(e->p, e->n, e->id)) { CHECK(0); fprintf(stderr, "corruption in block %u (%zu bytes)\n", e->id, e->n); break; }
            if (r < 70) {
                c2o_free(e->p);
                live[i] = live[--nlive];
            } else {
                size_t n = rnd() % 4 == 0 ? e->n / 2 : random_size();
                unsigned char *q = c2o_realloc(e->p, n);
                if (!q) { CHECK(0); break; }
                size_t keep = n < e->n ? n : e->n;
                if (!verify(q, keep, e->id)) { CHECK(0); fprintf(stderr, "realloc lost contents\n"); break; }
                CHECK(c2o_malloc_size(q) >= n);
                if (e->align <= 16) CHECK(((uintptr_t)q & 15) == 0);
                e->p = q;
                e->n = n;
                e->align = 16;
                fill(q, n, e->id);
            }
        }
    }
    CHECK(ops >= 1000000);
    for (size_t i = 0; i < nlive; i++) {
        CHECK(verify(live[i].p, live[i].n, live[i].id));
        c2o_free(live[i].p);
    }
    printf("stress: %ld operations, %d failures\n", ops, check_failures - (int)failures_before);

    /* ---- misuse: each ends the process with 134 and a message ---- */
    for (int kind = 0; kind < 6; kind++) {
        char msg[200];
        int st = misuse_status(kind, msg, sizeof msg);
        CHECK(st == 134);
        CHECK_STR(msg, "libSystem: free: pointer not allocated\n");
    }
    {
        unsigned char *page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        CHECK(c2o_malloc_size(page + 64) == 0);
        /* A page whose page before is unmapped: malloc_size must not read
         * the "header" there (it would fault). */
        munmap(page, 4096);
        unsigned char *two = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        munmap(two, 4096);
        CHECK(c2o_malloc_size(two + 4096) == 0);
        munmap(two + 4096, 4096);
        unsigned char *big = c2o_malloc(1 << 20);
        CHECK(c2o_malloc_size(big) >= 1 << 20);
        c2o_free(big);
        CHECK(c2o_malloc_size(big) == 0);                  /* unmapped: not ours any more */
    }
    CHECK_DONE("test_ls_malloc");
}
