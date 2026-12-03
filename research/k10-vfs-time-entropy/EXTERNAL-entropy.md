# External notes: the kernel CSPRNG and its entropy sources

**Date:** 2026-12-01 (web lookups by a Haiku research agent, condensed;
High = primary text read, Medium = mirror or derived, Low = snippet only).

## Generator
- **Fast-key-erasure (Bernstein, blog.cr.yp.to, 2017-07-23):** the post
  itself couldn't be fetched (Low for its details). Our construction is the
  widely described one: a ChaCha20 key makes a run of keystream; its first
  32 bytes replace the key before any output leaves, the rest is output,
  used keystream is wiped. A later compromise of the state can't recover
  earlier output.
- **ChaCha20, RFC 8439 (High):**
  - 2.3.2 block: key 00..1f, nonce `000000090000004a00000000`, counter 1 →
    `10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e`
    `d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e`.
  - 2.4.2 keystream: key 00..1f, nonce `000000000000004a00000000`,
    counter 1 → first 32 bytes
    `224f51f3401bd9e12fde276fb8631ded8c131f823d2c06e27e4fcaec9ef3cf78`.

## The call
- POSIX Issue 8 `getentropy`: longer than `GETENTROPY_MAX` → EINVAL;
  ENOSYS without a source; silent on blocking (High).
- OpenBSD `getentropy(3)`: at most 256 bytes; EFAULT, EINVAL (High).
- Linux `getrandom(2)`: blocks until the pool is first initialised unless
  `GRND_NONBLOCK` (then EAGAIN); a signal gives EINTR (High).

## Sources
- **FEAT_RNG:** `ID_AA64ISAR0_EL1` bits 63:60 = 1 means RNDR and RNDRRS
  exist (Medium, mirror). On failure NZCV = 0b0100 (Z set) and the value is
  0; RNDRRS reseeds first (Medium). QEMU's HVF copies the host's
  `ID_AA64ISAR0_EL1` (High for the mechanism); hardening measured no RNDR
  on the M3 guest.
- **virtio entropy device:** device id 4 (High), section 5.4 of virtio
  1.3; one queue, the driver gives device-writable buffers and reads back
  the length written (Low from the agent; the same as virtio-input's event
  queue, which our core already drives). QEMU's virtio-rng uses its
  built-in backend by default (High).
- **QEMU `dtb-randomness`:** on by default; fills `/chosen` rng-seed and
  kaslr-seed (High). Measured here: 32 and 8 bytes, fresh every boot.

## Health tests: NIST SP 800-90B section 4.4 (High)
- Default alpha = 2^-20.
- Repetition count: cutoff C = 1 + ceil(20 / H): H=1 → 21, H=2 → 11,
  H=4 → 6.
- Adaptive proportion, non-binary samples, window W = 512: cutoffs
  H=0.5 → 410, 1 → 311, 2 → 177, 4 → 62, 8 → 13.
- The approved cutoffs have low power for many sources (Hill, ICMC 2024);
  two errata are pending (CSRC 2025).

## Timing jitter (Müller, CPU Jitter NPTRNG v3.7.0, 2026; High for what it says)
- Measures the time of a memory-access loop plus a hash loop with a
  high-resolution timer; credits only the timing, never the data; estimates
  min-entropy conservatively and oversamples; stuck test, RCT and APT on
  every delta. Designed for high-resolution timers: our generic timer is
  coarse (24-62.5 MHz), so C2O credits far less per sample.

## Sources
- https://www.rfc-editor.org/rfc/rfc8439
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/getentropy.html
- https://man.openbsd.org/getentropy.3
- https://man7.org/linux/man-pages/man2/getrandom.2.html
- https://df.lth.se/~getz/ARM/SysReg/AArch64-id_aa64isar0_el1.html
- https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html
- https://www.qemu.org/docs/master/system/arm/virt.html
- https://www.qemu.org/docs/master/system/qemu-manpage.html
- https://nvlpubs.nist.gov/nistpubs/SpecialPublications/NIST.SP.800-90B.pdf
- https://www.chronox.de/jent/releases/3.7.0/CPU-Jitter-NPTRNG-v3.7.0.pdf
- https://blog.cr.yp.to/20170723-random.html (not readable by the agent)
