# K10 boot cases: long names and paths, 256 fds, links, rename, metadata,
# a case-insensitive mount and a path overlay; the PL031 wall clock and
# nanosecond time; the random generator from each source (DTB seed, RNDR,
# virtio-rng, jitter, none) and random placement (decision 024,
# docs/modules/vfs-time-random.md). Sourced by tests/boot/run.sh.
APPEND="c2o.test=k10-all" CPU=max
run_case k10-all "virt,gic-version=3" 4 \
  "c2o: rtc: pl031 at" \
  "c2o: random: seeded from dtb-seed rndr" \
  "pauth keys and placement come from it" \
  "c2o: user: k10test: names, paths, 256 fds, links, rename, metadata, statfs ok" \
  "c2o: user: k10test: case-insensitive mount and overlay ok" \
  "c2o: test: k10-fs: all pages back" \
  "c2o: test: k10-fs: overlay gone with its view, the kernel never saw it" \
  "c2o: user: k10test: clocks ok" \
  "c2o: test: k10-time: the wall clock and the counter agree" \
  "c2o: user: k10test: getentropy ok" \
  "c2o: test: k10-random: kernel output distinct" \
  "c2o: test: k10-place:" \
  "c2o: test: k10-all passed" \
  "c2o: powering off"
run_case k10-all-1cpu "virt,gic-version=3" 1 \
  "c2o: user: k10test: case-insensitive mount and overlay ok" \
  "c2o: test: k10-all passed"
run_case k10-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: k10-all passed"
# Each entropy source alone. QEMU's DTB seed off: the CPU's RNDR...
APPEND="c2o.test=k10-random c2o.jitter=off" CPU=max
run_case k10-rndr "virt,gic-version=3,dtb-randomness=off" 4 \
  "c2o: random: seeded from rndr (512 bits); pauth keys and placement come from it" \
  "c2o: test: k10-random: all pages back"
# ...timer jitter (no RNDR on cortex-a76)...
APPEND="c2o.test=k10-random" CPU=cortex-a76
run_case k10-jitter "virt,gic-version=3,dtb-randomness=off" 4 \
  "c2o: random: jitter: " \
  "c2o: random: seeded from jitter" \
  "pauth keys and placement come from it (timer jitter only" \
  "c2o: test: k10-random: all pages back"
# ...virtio-rng beside RNDR (neoverse-v1), then alone (cortex-a76: seeded
# only after the PAuth step; that CPU has no PAuth to be weak)...
APPEND="c2o.test=k10-random c2o.jitter=off" CPU=neoverse-v1 QEMU_EXTRA="-device virtio-rng-device"
run_case k10-virtio-rng "virt,gic-version=3,dtb-randomness=off" 4 \
  "c2o: random: 1 virtio-rng device, 64 bytes from the host" \
  "c2o: random: seeded from rndr virtio-rng (1024 bits)" \
  "c2o: test: k10-random: all pages back"
CPU=cortex-a76
run_case k10-virtio-rng-only "virt,gic-version=3,dtb-randomness=off" 4 \
  "c2o: random: now seeded (512 bits)" \
  "c2o: random: seeded from virtio-rng (512 bits); placement comes from it" \
  "c2o: test: k10-random: all pages back"
QEMU_EXTRA=""
# ...and nothing at all: getentropy refuses to answer (NONBLOCK: EAGAIN).
APPEND="c2o.test=k10-unseeded c2o.jitter=off" CPU=cortex-a76
run_case k10-unseeded "virt,gic-version=3,dtb-randomness=off" 4 \
  "c2o: random: not seeded yet (0 bits from nothing credited): getentropy waits; pauth keys from the counters only (weak)" \
  "c2o: user: k10test: unseeded getentropy says EAGAIN" \
  "c2o: test: k10-unseeded: all pages back"
APPEND="" CPU=cortex-a76
