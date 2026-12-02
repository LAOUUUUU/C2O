/* The kernel's random number generator (K10, decision 024).
 *
 * A SHA-512 pool collects input; ChaCha20 in fast-key-erasure mode makes
 * the output (each request: a fresh block run whose first 32 bytes become
 * the next key before anything leaves; used keystream is wiped). A reseed
 * hashes the pool with the key into the new key. Sources: the device
 * tree's /chosen/rng-seed (the hypervisor or firmware), RNDR (the CPU),
 * virtio-rng (the host), and timer jitter as a last resort; counters and
 * CPU ids are mixed in but never credited. "Seeded" = 256 bits credited.
 *
 * random_early runs on the boot CPU before kmain (from the PAuth key step:
 * no locks, no heap, no console): it gathers the early sources, gathers
 * jitter when they gave less than 256 bits (unless c2o.jitter=off), seeds
 * the generator and hands out the PAuth keys. Everything else is locked
 * (LOCK_RANK_RANDOM 65: inside the virtio queue lock; nothing but the
 * console inside it). */
#ifndef C2O_RANDOM_H
#define C2O_RANDOM_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Sources, for random_sources() and the boot line. */
#define RNG_DTB     1
#define RNG_RNDR    2
#define RNG_VIRTIO  4
#define RNG_JITTER  8
#define RNG_COUNTER 16              /* mixed only */

#define RNG_SEED_BITS 256

void random_early(uint64_t dtb_phys, uint8_t keys[32]);
/* Boot line: which sources seeded it (and that PAuth keys came from it). */
void random_report(void);
/* Add n bytes, crediting credit_bits of entropy from source. */
void random_add(const void *data, size_t n, unsigned credit_bits, unsigned source);
/* Output; never blocks (the kernel seeds before any process runs). */
void random_bytes(void *buf, size_t n);
uint64_t random_u64(void);
/* Uniform in [0, n), n > 0. */
uint64_t random_below(uint64_t n);
int random_seeded(void);
unsigned random_sources(void);
/* For getentropy: 0 once seeded; else C2O_EAGAIN (nonblock) or a wait
 * that a signal ends with C2O_EINTR. */
int random_wait_seeded(int nonblock);
/* kmain, threads running: if still not seeded and jitter is allowed, try
 * jitter again with a longer budget. */
void random_late_jitter(void);
/* kmain, after the virtio probe: start virtio-rng devices, wait briefly
 * for their first bytes, run random_late_jitter, print the boot line. */
void random_start_devices(void);

/* Pure pieces (host-tested). The bits a batch of n counter deltas may be
 * credited: a most-common-value min-entropy estimate (SP 800-90B 6.3.1,
 * 99% upper bound) in whole bits per sample, times n, divided by 8; 0 if
 * the repetition-count or adaptive-proportion test (SP 800-90B 4.4, alpha
 * 2^-20, cut-offs for 1 bit per sample) fails. 512 <= n <= 1024. */
unsigned jitter_credit(const uint64_t *delta, unsigned n);
/* The estimate itself, in 1/1024 bits per sample (rounded down). */
unsigned jitter_min_entropy_milli(const uint64_t *delta, unsigned n);
/* The generator alone, for tests: key[32] -> n bytes of out, key replaced. */
void rng_generate(uint8_t key[32], void *out, size_t n);
#ifdef __cplusplus
}
#endif
#endif
