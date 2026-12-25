/* The kernel's random number generator (random.h, K10, decision 024).
 * Our own code, written from RFC 8439 (ChaCha20), the fast-key-erasure
 * construction (Bernstein, 2017: the first 32 bytes of each keystream run
 * replace the key before any output leaves), NIST SP 800-90B (health tests
 * 4.4, most-common-value estimate 6.3.1), the Arm ARM (RNDR, FEAT_RNG) and
 * the Devicetree spec (/chosen rng-seed). */
#include "c2o_abi.h"
#include "chacha20.h"
#include "random.h"
#include "sha512.h"

#ifdef C2O_KERNEL
#include "fdt.h"
#include "kernel.h"
#include "spinlock.h"
#include "sysreg.h"
#include "thread.h"
#include "vm.h"
static struct spinlock rng_lock = SPINLOCK_INIT("random", LOCK_RANK_RANDOM);
#define LOCK()   uint64_t f_ = spin_lock_irqsave(&rng_lock)
#define UNLOCK() spin_unlock_irqrestore(&rng_lock, f_)
static struct waitq seeded_wq = WAITQ_INIT;
#else
#include <string.h>
#define LOCK()   do {} while (0)
#define UNLOCK() do {} while (0)
#endif

static void wipe(void *p, size_t n) {
    volatile uint8_t *w = p;
    for (size_t i = 0; i < n; i++) w[i] = 0;
}

/* ---- the generator ---- */

void rng_generate(uint8_t key[32], void *out, size_t n) {
    static const uint8_t nonce[12];         /* the key never repeats, so neither does the stream */
    uint8_t block[64], next[32];
    uint8_t *o = out;
    uint32_t ctr = 0;
    chacha20_block(key, ctr++, nonce, block);
    memcpy(next, block, 32);                 /* the next key comes first */
    size_t k = n < 32 ? n : 32;
    memcpy(o, block + 32, k);
    for (size_t done = k; done < n;) {
        chacha20_block(key, ctr++, nonce, block);
        k = n - done < 64 ? n - done : 64;
        memcpy(o + done, block, k);
        done += k;
    }
    memcpy(key, next, 32);
    wipe(block, sizeof block);
    wipe(next, sizeof next);
}

/* ---- state ---- */

static struct sha512 pool;                  /* every input, never reset */
static uint8_t drbg_key[32];
static unsigned pending;                    /* bits credited since the last reseed */
static unsigned total;                      /* bits credited in all */
static unsigned srcs;                       /* RNG_* that were credited */
static int seeded;                          /* atomically read */
#ifdef C2O_KERNEL
static int have_rndr, jitter_off;
static uint64_t last_reseed;                /* counter ticks */
static unsigned jit_batches, jit_bits, jit_failed, early_counter_only, early_seeded;
#endif

static void pool_digest(uint8_t out[SHA512_DIGEST]) {
    struct sha512 copy = pool;
    sha512_final(&copy, out);
    wipe(&copy, sizeof copy);
}

/* key = H(domain || key || pool). Locked (or early). */
static void reseed(void) {
    static const char dom[] = "C2O random reseed 1";
    uint8_t d[SHA512_DIGEST], k[SHA512_DIGEST];
    pool_digest(d);
    struct sha512 h;
    sha512_init(&h);
    sha512_update(&h, dom, sizeof dom);
    sha512_update(&h, drbg_key, sizeof drbg_key);
    sha512_update(&h, d, sizeof d);
    sha512_final(&h, k);
    memcpy(drbg_key, k, 32);
    wipe(d, sizeof d);
    wipe(k, sizeof k);
    wipe(&h, sizeof h);
}

/* Count credit from source; with a whole seed's worth pending, reseed
 * (never with less: an attacker who knew the state could guess a small
 * addition). Locked. 1 if this is what made the generator seeded. */
static void stamp_reseed(void);
static int credit_locked(unsigned credit, unsigned source) {
    if (credit) {
        pending += credit;
        srcs |= source;
    }
    if (pending < RNG_SEED_BITS) return 0;
    reseed();
    total += pending;
    pending = 0;
    stamp_reseed();
    if (seeded) return 0;
    __atomic_store_n(&seeded, 1, __ATOMIC_RELEASE);
    return 1;
}

/* ---- health tests and the estimate (pure) ---- */

/* log2(x) for x >= 1, in 1/1024 bits, rounded down. */
static uint64_t log2_milli(uint64_t x) {
    uint64_t ip = 0;
    while (x >> (ip + 1)) ip++;
    /* fraction: m in [1, 2) as a 32.32 fixed point, squared 10 times */
    unsigned __int128 m = ((unsigned __int128)x << 32) >> ip;
    uint64_t frac = 0;
    for (int i = 0; i < 10; i++) {
        m = (m * m) >> 32;
        frac <<= 1;
        if (m >= ((unsigned __int128)2 << 32)) {
            m >>= 1;
            frac |= 1;
        }
    }
    return ip * 1024 + frac;
}

static uint64_t isqrt(uint64_t v) {
    uint64_t r = 0;
    for (int b = 31; b >= 0; b--) {
        uint64_t t = r | (1ull << b);
        if (t * t <= v) r = t;
    }
    return r;
}

/* The count of the most common value among the n deltas. */
static unsigned most_common(const uint64_t *d, unsigned n) {
    enum { SLOTS = 2048 };                  /* n <= 1024: at most half full */
    static uint64_t key[SLOTS];
    static uint16_t cnt[SLOTS];
    memset(cnt, 0, sizeof cnt);
    unsigned best = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned h = (unsigned)((d[i] * 0x9e3779b97f4a7c15ull) >> 52) & (SLOTS - 1);
        while (cnt[h] && key[h] != d[i]) h = (h + 1) & (SLOTS - 1);
        key[h] = d[i];
        if (++cnt[h] > best) best = cnt[h];
    }
    return best;
}

unsigned jitter_min_entropy_milli(const uint64_t *d, unsigned n) {
    if (n < 2 || n > 1024) return 0;
    /* p = c/n and its 99% upper bound p + 2.576 sqrt(p(1-p)/(n-1)), in
     * units of 2^-32; then -log2(p_u). */
    uint64_t c = most_common(d, n), one = 1ull << 32;
    uint64_t p = (c << 32) / n;
    uint64_t var = p * (one - p) / (n - 1);                  /* in 2^-64; p(1-p) <= 2^62 */
    uint64_t sd = isqrt(var);                                /* in 2^-32 */
    uint64_t pu = p + (sd * 2638 + 1023) / 1024;             /* 2.576 ~ 2638/1024, rounded up */
    if (pu >= one) return 0;
    /* -log2(pu / 2^32) = 32 - log2(pu): round the log up, the result down */
    uint64_t l = log2_milli((uint64_t)pu) + 1;
    return l >= 32 * 1024 ? 0 : (unsigned)(32 * 1024 - l);
}

unsigned jitter_credit(const uint64_t *d, unsigned n) {
    if (n < 512) return 0;
    /* The health tests catch a broken source (a stuck or nearly stuck
     * counter); they use the cutoffs for the least we ever credit, one bit
     * per sample (SP 800-90B 4.4.1 and Table 2, alpha 2^-20): a run of 21
     * equal deltas, or a window of 512 whose first value comes back 311
     * times. The estimate then decides the credit. */
    unsigned run = 1;
    for (unsigned i = 1; i < n; i++) {
        run = d[i] == d[i - 1] ? run + 1 : 1;
        if (run >= 21) return 0;
    }
    for (unsigned w = 0; w + 512 <= n; w += 512) {
        unsigned same = 1;
        for (unsigned i = w + 1; i < w + 512; i++) same += d[i] == d[w];
        if (same >= 311) return 0;
    }
    unsigned h = jitter_min_entropy_milli(d, n) / 1024;   /* whole bits per sample */
    /* Credit an eighth of the estimate: the counter is coarse and a
     * hypervisor may smooth it. */
    return (unsigned)((uint64_t)n * h / 8);
}

/* ---- the kernel side ---- */
#ifdef C2O_KERNEL

#define RNDR_REG S3_3_C2_C4_0
#define XSTR(x)  STR_(x)
#define STR_(x)  #x
#define BOOT_RAM_LO 0x40000000ull           /* the boot tables map RAM 1-2 GiB */
#define BOOT_RAM_HI 0x80000000ull
#define DTB_MAX     (2ull << 20)
#define RESEED_S    300                      /* RNDR again after 5 minutes */

static uint64_t counter(void) { return read_sysreg(cntvct_el0); }
extern char __text_start[], __rodata_end[], initfs_pages_end[];

static int rndr(uint64_t *v) {
    uint64_t x, ok;
    /* NZCV = 0100 (Z set) when no random number could be returned. */
    __asm__ volatile("mrs %0, " XSTR(RNDR_REG) "\n cset %1, ne" : "=r"(x), "=r"(ok) : : "cc");
    *v = x;
    return (int)ok;
}

/* Up to want RNDR values into the pool: the bits credited (64 each). */
static unsigned add_rndr(int want) {
    unsigned bits = 0;
    uint64_t v;
    for (int i = 0, got = 0; i < want * 4 && got < want; i++)
        if (rndr(&v)) {
            sha512_update(&pool, &v, sizeof v);
            bits += 64;
            got++;
        }
    wipe(&v, sizeof v);
    return bits;
}

/* One jitter sample: the counter time of a data-dependent walk over a
 * buffer bigger than the L1 cache. The walk's length is sized to the
 * counter once (jitter_size): long enough that one sample spans about 64
 * ticks, so a coarse counter (24 MHz under Apple's hypervisor) still sees
 * the variation instead of the same one or two ticks every time. */
static uint8_t jbuf[16384];
static uint64_t jstate = 0x853c49e6748fea9bull;
static unsigned jsteps = 256;
static const char *jend = initfs_pages_end;    /* how far the walk goes; the initfs is right after __rodata_end */
static uint64_t jitter_sample(void) {
    /* Reads spread over the kernel's text, its read-only data and the initfs
     * (megabytes: past the caches, so their timing varies; without the initfs,
     * 0.6 MiB, it hardly does) and writes into a small buffer. All of it is
     * mapped, unlike the stack guards. The initfs is there only in the early
     * stage: vfs_init gives its pages away. */
    const uint8_t *img = (const uint8_t *)__text_start;
    uint64_t span = (uint64_t)(jend - __text_start), t0 = counter(), x = jstate, acc = 0;
    for (unsigned i = 0; i < jsteps; i++) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        acc += img[(x >> 20) % span];
        jbuf[(x >> 33) & (sizeof jbuf - 1)] += (uint8_t)(x >> 56) ^ (uint8_t)acc;
    }
    uint64_t t1 = counter();
    jstate = x ^ t1 ^ acc;
    return t1 - t0;
}

static void jitter_size(void) {
    static int sized;
    if (sized) return;
    sized = 1;
    for (;;) {
        uint64_t sum = 0;
        for (int i = 0; i < 32; i++) sum += jitter_sample();
        if (sum >= 32 * 64 || jsteps >= (1u << 16)) break;
        jsteps *= 2;
    }
}

/* Batches of 1,024 samples until want bits are credited or budget ticks
 * pass: every sample goes into h; returns the bits credited. */
static unsigned jitter_gather(struct sha512 *h, unsigned want, uint64_t budget) {
    static uint64_t d[1024];
    unsigned bits = 0;
    jitter_size();
    uint64_t start = counter();
    while (bits < want && counter() - start < budget) {
        for (unsigned i = 0; i < 1024; i++) d[i] = jitter_sample();
        sha512_update(h, d, sizeof d);
        unsigned c = jitter_credit(d, 1024);
        jit_batches++;
        if (!c) jit_failed++;
        bits += c;
    }
    jit_bits += bits;
    wipe(d, sizeof d);
    return bits;
}

/* The device tree's seeds and options, if the tree looks sane (kmain
 * checks it properly later; here a bad one only means fewer sources). */
static unsigned mix_dtb(uint64_t dtb_phys) {
    if (dtb_phys < BOOT_RAM_LO || dtb_phys >= BOOT_RAM_HI - 40 || (dtb_phys & 7)) return 0;
    uint64_t room = BOOT_RAM_HI - dtb_phys;
    const void *blob = (const void *)(uintptr_t)phys_to_virt(dtb_phys);
    struct fdt f;
    if (!fdt_total_size(blob) || fdt_open(&f, blob, room < DTB_MAX ? room : DTB_MAX)) return 0;
    int chosen = fdt_find_path(&f, "/chosen");
    if (chosen < 0) return 0;
    unsigned bits = 0;
    static const char *const seeds[] = { "rng-seed", "kaslr-seed" };
    for (unsigned i = 0; i < 2; i++) {
        uint32_t len;
        const uint8_t *v = fdt_prop(&f, chosen, seeds[i], &len);
        if (!v || len < 8) continue;
        sha512_update(&pool, v, len);
        int nonzero = 0;
        for (uint32_t k = 0; k < len; k++) nonzero |= v[k];
        /* Used: wipe it, so nothing that reads the tree later (or a
         * memory dump) learns it. The tree is ours and writable here. */
        volatile uint8_t *w = (volatile uint8_t *)(uintptr_t)v;
        for (uint32_t k = 0; k < len; k++) w[k] = 0;
        /* Only rng-seed is credited (kaslr-seed comes from the same
         * place); an all-zero seed isn't one. */
        if (i == 0 && nonzero) bits += len >= 64 ? 512 : len * 8;
    }
    uint32_t alen;
    const char *args = fdt_prop(&f, chosen, "bootargs", &alen);
    static const char off[] = "c2o.jitter=off";
    for (uint32_t i = 0; args && i + sizeof off - 1 <= alen; i++)
        if (!memcmp(args + i, off, sizeof off - 1) && (i == 0 || args[i - 1] == ' ') &&
            (i + sizeof off - 1 == alen || args[i + sizeof off - 1] == ' ' || args[i + sizeof off - 1] == 0))
            jitter_off = 1;
    return bits;
}

void random_early(uint64_t dtb_phys, uint8_t keys[32]) {
    static const char dom[] = "C2O random pool 1", kdom[] = "C2O pauth keys 2", ddom[] = "C2O random drbg 1";
    sha512_init(&pool);
    sha512_update(&pool, dom, sizeof dom);
    uint64_t v[4] = { counter(), read_sysreg(cntpct_el0), read_sysreg(midr_el1), read_sysreg(mpidr_el1) };
    sha512_update(&pool, v, sizeof v);
    unsigned bits = 0, b;
    if ((read_sysreg(id_aa64isar0_el1) >> 60) & 0xf) {
        have_rndr = 1;
        if ((b = add_rndr(8))) { bits += b; srcs |= RNG_RNDR; }
    }
    if ((b = mix_dtb(dtb_phys))) { bits += b; srcs |= RNG_DTB; }
    if (bits < RNG_SEED_BITS && !jitter_off) {
        uint64_t budget = read_sysreg(cntfrq_el0) / 10;         /* 100 ms */
        if ((b = jitter_gather(&pool, RNG_SEED_BITS - bits, budget))) { bits += b; srcs |= RNG_JITTER; }
    }
    jend = __rodata_end;
    if (!bits) early_counter_only = 1;
    v[0] = counter();                                           /* the time all of that took */
    sha512_update(&pool, v, 8);
    /* The generator's first key and the PAuth keys, from one digest with
     * separate domains. */
    uint8_t d[SHA512_DIGEST], o[SHA512_DIGEST];
    pool_digest(d);
    struct sha512 h;
    sha512_init(&h);
    sha512_update(&h, ddom, sizeof ddom);
    sha512_update(&h, d, sizeof d);
    sha512_final(&h, o);
    memcpy(drbg_key, o, 32);
    sha512_init(&h);
    sha512_update(&h, kdom, sizeof kdom);
    sha512_update(&h, d, sizeof d);
    sha512_final(&h, o);
    memcpy(keys, o, 32);
    /* A whole seed's worth makes it seeded now; less is carried forward
     * and counts toward the first reseed. */
    seeded = early_seeded = bits >= RNG_SEED_BITS;
    total = seeded ? bits : 0;
    pending = seeded ? 0 : bits;
    last_reseed = counter();
    wipe(d, sizeof d);
    wipe(o, sizeof o);
    wipe(&h, sizeof h);
    wipe(v, sizeof v);
}

static void sources_text(unsigned s, char *out) {
    static const struct { unsigned bit; const char *name; } names[] = {
        { RNG_DTB, " dtb-seed" }, { RNG_RNDR, " rndr" }, { RNG_VIRTIO, " virtio-rng" }, { RNG_JITTER, " jitter" },
    };
    size_t n = 0;
    for (unsigned i = 0; i < 4; i++)
        if (s & names[i].bit) {
            size_t l = strlen(names[i].name);
            memcpy(out + n, names[i].name, l);
            n += l;
        }
    if (!s) {
        memcpy(out, " nothing credited", 17);
        n = 17;
    }
    out[n] = 0;
}

void random_report(void) {
    char s[64];
    LOCK();
    unsigned sr = srcs, t = total + pending, jb = jit_batches, jbits = jit_bits, jf = jit_failed;
    int sd = seeded;
    UNLOCK();
    sources_text(sr, s);
    if (jb)
        kprintf("c2o: random: jitter: %u batches of 1024 samples (%u steps each), %u bits credited, %u batches failed a "
                "health test\n", jb, jsteps, jbits, jf);
    if (sd) kprintf("c2o: random: seeded from%s (%u bits); %s%s\n", s, t,
                    early_seeded ? "pauth keys and placement come from it"
                                 : "placement comes from it; pauth keys were made earlier, from less (weak)",
                    sr == RNG_JITTER ? " (timer jitter only: weak if this machine's timing is deterministic)" : "");
    else kprintf("c2o: random: not seeded yet (%u bits from%s): getentropy waits%s\n", t, s,
                 early_counter_only ? "; pauth keys from the counters only (weak)" : "; pauth keys weak");
}

unsigned random_sources(void) { return srcs; }
int random_seeded(void) { return __atomic_load_n(&seeded, __ATOMIC_ACQUIRE); }

static void stamp_reseed(void) { last_reseed = counter(); }

/* The generator just became seeded: wake getentropy's waiters (outside our
 * lock: waking takes the scheduler's) and say so. */
static void seeded_now(void) {
    waitq_wake_all(&seeded_wq);
    kprintf("c2o: random: now seeded (%u bits)\n", total);
}

void random_add(const void *data, size_t n, unsigned credit, unsigned source) {
    LOCK();
    sha512_update(&pool, data, n);
    int woke = credit_locked(credit, source);
    UNLOCK();
    if (woke) seeded_now();
}

/* Output in pieces of 256 bytes (one key change each), so the lock (with
 * interrupts off) is never held for long, whatever n a module asks for.
 * Every 5 minutes with RNDR, fresh RNDR values go into the pool first. */
void random_bytes(void *buf, size_t n) {
    static int warned;
    uint8_t *o = buf;
    int warn = 0, woke = 0;
    uint64_t hz = read_sysreg(cntfrq_el0);
    do {
        size_t k = n < 256 ? n : 256;
        LOCK();
        if (have_rndr && hz && counter() - last_reseed > RESEED_S * hz) {
            woke |= credit_locked(add_rndr(4), RNG_RNDR);
            last_reseed = counter();
        }
        if (!seeded && !warned) warn = warned = 1;
        rng_generate(drbg_key, o, k);
        UNLOCK();
        o += k;
        n -= k;
    } while (n);
    if (woke) seeded_now();
    if (warn) kprintf("c2o: random: used before it was seeded\n");
}

uint64_t random_u64(void) {
    uint64_t v;
    random_bytes(&v, sizeof v);
    return v;
}

uint64_t random_below(uint64_t n) {
    uint64_t lim = -n % n, v;                       /* reject the short last stripe */
    do v = random_u64(); while (v < lim);
    return v % n;
}

int random_wait_seeded(int nonblock) {
    for (;;) {
        uint32_t seq = waitq_seq(&seeded_wq);
        if (random_seeded()) return 0;
        if (nonblock) return C2O_EAGAIN;
        if (waitq_wait_intr(&seeded_wq, seq) == SCHED_INTR) return C2O_EINTR;
    }
}

void random_late_jitter(void) {
    if (random_seeded() || jitter_off) return;
    struct sha512 h;
    uint8_t d[SHA512_DIGEST];
    uint64_t start = counter(), budget = 2 * read_sysreg(cntfrq_el0);   /* 2 s */
    while (!random_seeded() && counter() - start < budget) {
        sha512_init(&h);
        unsigned bits = jitter_gather(&h, 64, budget);
        sha512_final(&h, d);
        random_add(d, sizeof d, bits, RNG_JITTER);
    }
    wipe(d, sizeof d);
    wipe(&h, sizeof h);
}

/* After the virtio probe, threads running: virtio-rng devices (their first
 * answer arrives by interrupt), then jitter if still not seeded, then the
 * boot line. */
int virtio_rng_start_all(void);
uint32_t virtio_rng_bytes(void);
void random_start_devices(void) {
    int n = virtio_rng_start_all();
    for (int i = 0; n && i < 100 && virtio_rng_bytes() < 64; i++) thread_sleep_ms(2);   /* up to 200 ms */
    if (n) kprintf("c2o: random: %d virtio-rng device%s, %u bytes from the host\n", n, n == 1 ? "" : "s",
                   virtio_rng_bytes());
    random_late_jitter();
    random_report();
}

#else /* host tests: the same crediting, no hardware sources */

static void stamp_reseed(void) {}

void random_add(const void *data, size_t n, unsigned credit, unsigned source) {
    sha512_update(&pool, data, n);
    credit_locked(credit, source);
}
void random_bytes(void *buf, size_t n) {
    uint8_t *o = buf;
    do {
        size_t k = n < 256 ? n : 256;
        rng_generate(drbg_key, o, k);
        o += k;
        n -= k;
    } while (n);
}
int random_seeded(void) { return seeded; }
unsigned random_sources(void) { return srcs; }
#endif
