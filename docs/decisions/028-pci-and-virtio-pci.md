# 028: PCIe and virtio over PCI (G-utm part 1)

**Date:** 2026-12-09 · **Status:** accepted (Lao approved the plan
2026-12-09, decisions 1-4 as recommended; built milestone by milestone,
P0 first)

Plan: [research/g-utm-pci/RESEARCH.md](../../research/g-utm-pci/RESEARCH.md).
Builds on [008](008-pan-pauth-ranges.md) (`ranges` in the device tree reader),
[015](015-display-input-virtio.md) (the virtio core) and
[027](027-persistent-disk.md) (virtio-blk).

## Why
UTM's default ARM64 VM puts every device on PCI. C2O found devices only on
virtio-mmio, so in UTM it had no disk, no screen and no RNG.

## Decision
- **C2O assigns PCI resources itself.** With QEMU's `-kernel` and with UTM's
  "Linux Kernel" drive nobody runs firmware first, so BARs are assigned
  from the host bridge's `ranges` windows. Firmware-assigned BARs (a later
  UEFI boot) are kept when valid. The UEFI boot path is not part of G-utm
  part 1.
- **INTx first, then MSI-X through GICv2m. No ITS** in this part. QEMU 11.1
  under HVF uses Apple's hardware vGIC, which has no ITS; it offers a GICv2m
  frame instead. `-M virt,msi=gicv2m` gives the same layout under TCG
  (checked by diffing the dumped trees: they differ only in phandle
  numbers), so CI covers the HVF interrupt path.
- **The virtio core becomes transport-neutral** (P3): an ops table under
  `struct virtio_dev` (MMIO or PCI), drivers unchanged, MMIO devices found
  first so names stay as they are.
- **Device tree (P0).** `fdt.c` reads PCI host bridges:
  - `fdt_pci_windows`: `ranges` with 3-cell PCI addresses (IEEE 1275 PCI
    binding: space code in phys.hi bits 25:24, prefetchable bit 30),
    configuration-space entries skipped, the CPU side translated through
    every bus above like `fdt_reg`.
  - `fdt_pci_bus_range`: `bus-range`, 0-255 when absent.
  - `fdt_pci_intx`: one level of `interrupt-map` (Devicetree spec v0.4
    2.4.3): key (phys.hi, 0, 0, pin) ANDed with `interrupt-map-mask`,
    compared with each entry exactly; the parent must be the GIC
    (3 interrupt cells); a parent without `#address-cells` has 0. The
    bridge swizzle is the PCI core's job (P2).
  - `fdt_pci_msi`: `msi-map` entries (rid-base, controller, msi-base,
    length), 4 cells each, as QEMU's own trees show; `msi-map-mask`;
    otherwise a one-phandle `msi-parent`. The target must be an
    `msi-controller`.
  Every one of them is bounds-checked and fuzzed against QEMU's dumped trees
  (ITS and v2m) and hand-made trees.
- **Register numbers (clean room, Lao's decision 1).** PCI-SIG's
  specifications are members-only, so some numbers (Command bits,
  capability IDs, MSI-X control fields, GICv2m register offsets) have no
  public source we could read. Each is an interface fact derived from our
  own observation against QEMU and recorded in
  [docs/CLEANROOM.md](../CLEANROOM.md) with the observation, as with the
  9P message numbers. Values seen only in search snippets of other
  projects' source are never used.
- **Locks.**
  - Rank **44** (spinlock): the GICv2m SPI allocator and the shared-INTx
    handler chains. CHAN 43 below, VIRTIO 45 above; GIC 60 may be taken
    inside it.
  - Rank **33** (kmutex): PCI probe and BAR assignment, below KMALLOC 35
    and PMM 40 so it may allocate while held. kmutexes carry no rank in
    `lockrank`, so this order is a rule kept by hand: nothing at rank 33
    or below is held when `pci_lock` is taken, and it is only taken at
    boot and probe.

## Milestones
P0 device tree · P1 PCI core (ECAM, enumerate, BARs) · P2 bridges ·
P3 virtio-pci over INTx · P4 MSI-X through GICv2m · P5 HVF and UTM by hand.
Each section below is added when its milestone lands.

## P0 as built (2026-12-09)
The four `fdt_pci_*` calls above, in `kernel/core/fdt.c`, with
`fdt_reg`/`fdt_interrupt` sharing two helpers (`to_cpu`, `gic_decode`).
Tests: `tests/host/test_fdt.c` against `virt.dtb` (ITS) and a new
`virt-v2m.dtb` (`msi=gicv2m`, the HVF layout) dumped at build time, all
128 slot/pin pairs of QEMU's map, hand-made bridges (translated windows,
prefetchable 64-bit, PCI != CPU offsets, masked msi-map, msi-parent,
damaged properties), 100,000 random damage rounds per QEMU tree and one
damaged byte at every offset of the hand-made tree under ASan/UBSan.

`virt-v2m.dtb` needs QEMU's `msi=` machine option, which is new (the
patch series ran to January 2026; QEMU 11.1 has it). An older QEMU, as CI's
Ubuntu may have, leaves an empty file and `test_fdt` prints a SKIP line for
that tree; the Mac runs it.

**Review (Sonnet, high)** found no out-of-bounds read, wrap or loop.
Fixed from it:
- a hand-made map whose first entry was one cell long, so two "damaged"
  cases passed for the wrong reason (each damaged case now has its own
  bridge);
- a window ending exactly at 2^64 was refused;
- aliased entries (t bit) and entries with must-be-zero bits are skipped;
- `msi-parent` refuses rids past 16 bits;
- the header now says the GIC is the only parent decoded and that
  `interrupt-map` fails closed on any damaged entry before the match;
- tests added for msi-map below a base, the map winning over
  `msi-parent`, PCI-side wraps, empty windows, `bus-range` 255-255, and
  fuzzing of the nested bridges.

**Mutation checks** (scratch copy): 31 mutants of the new code and the
shared helpers, all caught (two only after tests were added: a pin-0 map
entry and an unknown phandle in front of a good entry).

## P1 as built (2026-12-09)
The PCI core, [docs/modules/pci.md](../modules/pci.md):
- **Pure core** (`kernel/drivers/pci_core.cpp`, host-tested through
  `struct pci_cfg`): bus scan (functions 1-7 only behind the
  multi-function bit), BAR sizing with decoding off, placement largest
  first (stable) in the bridge's windows, `pci_program`, capability walk.
- **Driver** (`kernel/drivers/pci.cpp`): `pci_init` from `kmain` before the
  display; the first bus's 1 MiB of ECAM; one boot line per window,
  function and BAR.
- **Decoding rules.** Sizing turns memory and I/O decoding off and leaves
  them off. `pci_program` turns memory decoding on only for a type 0
  function whose memory BARs were all placed and none is bad. I/O decoding
  is never turned on. Bridges stay off until P2. A function left off keeps
  its old BAR values but can't answer at them.
- **Clean room.** The observed register bits (pci.h) come from
  `c2o.test=pci-observe` and are in [CLEANROOM.md](../CLEANROOM.md); the
  `pci-observe` boot case checks them on every run.
- **Left for later:** a Command read-modify-write helper under `pci_lock`
  (P3, bus mastering, whose bit is observed then), bridges and other first
  buses (P2), large BARs mapped with blocks.

**Tests:** host `test_pci` (a configuration-space model; 20,000 random
buses checking that placed BARs sit inside a window, aligned and apart,
that memory decoding is on exactly when reported, that I/O decoding is
never on, that nothing is written to a function left off, and that the
registers hold what was placed); boot cases `pci-observe`, `pci-enum`
(+ `-el2`; num_queues read through `pci_cap_next_k` and `pci_bar_map`),
`pci-none`, `pci-multifn`, `pci-64bit`, `pci-lowmem` (`highmem=off`: a
2 GiB BAR with no room), `pci-full` (31 devices). HVF checked by hand on
the M3 (`pci-enum`'s devices, the same BARs).

**Review (Opus).** Fixed:
- a function whose BAR found no room kept firmware's decoding on;
- bridges had decoding turned on;
- a 16-bit I/O BAR made its whole function BAD;
- I/O decoding was left as found;
- a 32-bit wrap in the test's bounds check.

Tests added for each, plus stale BAR values that must be put back and
equal sizes keeping their order. Notes taken into the module page: the
ECAM base is the first bus, page-table cost of large BARs, the unlocked
config accessors.

**Mutation checks** (scratch copy): 38 mutants of the pure core, all
caught. Six needed new tests: a vendor-only 0xffff function, a pin byte
above 4, a 64-bit BAR in slot 5 with an answering dword after it, a
reserved BAR type, a window one byte short, and a bad BAR beside a placed
one. Two size checks turned out to be implied by the power-of-two test
and were removed.

## P2 as built (2026-12-09)
Bridges ([docs/modules/pci.md](../modules/pci.md)):
- **Clean room.** The type 1 registers were measured by
  `c2o.test=bridge-observe` on a pcie-root-port and a pcie-pci-bridge
  behind another root port, and recorded in
  [CLEANROOM.md](../CLEANROOM.md):
  - the secondary and subordinate bytes, found by which bus the device
    behind the bridge answers on;
  - the memory and prefetchable windows (1 MiB units, limit inclusive,
    upper halves for 64-bit), found by whether a BAR behind the bridge
    answers.
  QEMU sends requests for the secondary bus to what is behind a bridge
  whatever the subordinate says.
- **Bus numbers depth first** (`pci_enumerate`):
  - every bridge on a bus is cleared before any is numbered, including
    those past the 64-function cap;
  - a bridge stuck with numbers stops all numbering;
  - a bridge whose numbers don't stick, or one met after the buses run
    out, is not walked.
- **Windows bottom up, placement top down** (`pci_assign`):
  - a prefetchable item goes in the prefetchable window when there is one,
    anything else in the 32-bit memory window;
  - windows are whole MiB, aligned to 1 MiB or their largest item;
  - a prefetchable window is 64-bit only if the bridge and everything in it
    are;
  - a bridge whose own BARs don't fit stays off, and what is behind it is
    `blocked`.
- **Programming:** a window that isn't placed is closed (base above limit),
  and so is the I/O window; I/O decoding is never on.
- **ECAM:** mapped per bus while `pci_init` walks, under `pci_lock`;
  nothing new is mapped afterwards.
- **Memory:** the function list is on the heap, as long as what was found
  (a static 64-entry list cost `small-ram` its shell).
- **Left for P3:** bus mastering on bridges (needed for DMA from behind
  them), INTx through bridges (the swizzle).

**Tests:**
- Host `test_pci`, about 49M checks, on a model whose bridges route
  configuration requests by bus number and fail on any bus claimed twice.
  It covers fixed trees (two levels, buses running out, capacity, a stuck
  bridge, a bridge with no memory or no prefetchable window, alignment
  inside a window, wrap, CPU and bus addresses that differ, broken `up`)
  and 20,000 random trees, which check:
  - every BAR of a decoding function is forwarded by the registers of
    every bridge above it;
  - only bus numbers change during the walk.
- Boot cases:
  - `bridge-observe`;
  - `pci-bridge`: two levels; `num_queues` is read through both;
  - `pci-bridge-buses`: `highmem=off`, 17 root ports, 15 buses.

**Review (Opus).** Fixed:
- stuck bridges and bridges past the cap could keep stale numbers that
  claim buses;
- ECAM buses were mapped on first use outside `pci_lock`;
- a bridge that is off had its windows logged as "no room";
- a `last` below `first` from the device tree wasn't rejected.

**Mutation checks** (scratch copy): 45 mutants of the core, all caught.
Getting there took new tests for:
- the end-to-end forwarding check;
- alignment inside a window;
- wrap;
- CPU and bus offsets that differ;
- the fourth bus byte being kept;
- header type 2;
- a forward `up`.

Five pieces of code were found to make no difference and were removed.

## P3 as built (2026-12-10)
virtio over PCI with INTx ([docs/modules/pci.md](../modules/pci.md)):
- **Clean room.** `c2o.test=intx-observe` drives virtio-rng-pci functions
  by hand from the virtio 1.3 spec before any driver starts (first bus,
  behind a root port, at slots 1-5 behind PCI bridges), reading GIC pending
  state from GICD_ISPENDR. Recorded in [CLEANROOM.md](../CLEANROOM.md):
  Command bit 2 (bus mastering: written off, a running device drops
  DRIVER_OK), bit 10 (INTx disable), Status bit 3 (INTx asserted), and the
  swizzle ((pin - 1 + device) mod 4) + 1 per bridge. QEMU serves DMA
  through bridges whose bit 2 is off; C2O sets it on them anyway (not
  observable under QEMU; recheck under UTM in P5).
- **The virtio core is transport-neutral**: `struct virtio_ops` in
  virtio.h, the core in `virtio_core.cpp`, MMIO in `virtio_mmio.cpp` with the
  same register sequence as before, PCI in `virtio_pci.cpp` (modern only,
  through the vendor capabilities, parsed by the pure `virtio_pci_find`).
  MMIO devices come first, so names and indexes don't move. Drivers are
  unchanged apart from the transport name in their log lines ("pci").
- **Bus mastering** on for the function and its bridges before DRIVER_OK;
  off on the function (with INTx) after `virtio_abandon`'s reset.
- **INTx.** `pci_program` leaves INTx disabled on every function, so a
  function nobody drives can't hold a shared level line high.
  `pci_intx_register` routes (`pci_intx_route`), looks the line up in
  `interrupt-map`, appends to that line's handler list and enables INTx on
  the function. Each virtio handler reads its own ISR byte. Edge lines are
  never shared.
- **Locks, as built** (replacing the rank-44 plan): the INTx lists are
  appended under `pci_lock` (kmutex) and read lock-free by the dispatcher
  (release/acquire on the count). `pci_lock` is now also taken when a
  driver starts and from `virtio_abandon` (inside the block or 9P driver's
  kmutex, never the reverse); `irq_register`'s table lock (10) and
  `kmalloc` (35) are taken inside it. It is never taken with a spinlock
  held.
- **Memory:** virtio devices are allocated per device on the heap (32
  static slots were 240 KiB, which pushed `small-ram`, 9 MiB, out of room
  for /bin/sh).
- **Left for later:** MSI-X (P4); 16- and 32-bit device-config reads
  (virtio 1.3 4.1.3.1 asks for them; `virtio_cfg_read` reads bytes, which
  QEMU accepts, as MMIO always did); unmapping BARs when a probe fails
  (ioremap has no unmap yet).

**Tests:**
- Host `test_pci`: about 50M checks. Adds `test_intx_route` (the observed
  tree, broken `up` chains, 20,000 random chains checked against a walk by
  hand), `test_virtio_pci` (device types, QEMU's layout, every rule of
  `virtio_pci_find`, 20,000 random capability lists) and INTx left disabled
  by `pci_program`.
- Boot: `intx-observe`; `virtio-pci.sh`: rng on a shared line (one behind
  two bridges), rng after MMIO, block (first bus, behind a root port, dying
  in use), 9P read-write, GPU, GPU panic path, keyboard, and GPU + keyboard
  + tablet with two devices sharing a line.

**Review (Opus):** no critical findings. Fixed: the lock rules above were
written down as built; INTx left on by enumeration could let an undriven
function hold a shared line; CLEANROOM overstated the bridge bus-master
result (now: read back, not toggled); stale docs. Also taken: edge lines
not shared, test-only allocation and notify checks, the `irq.h` include.

**Mutation checks** (scratch copy): 39 mutants of `virtio_pci_core.cpp` and
`pci_intx_route`; 38 caught, 1 equivalent (device 0x1040 is type 0 either
way). Getting there took tests for one byte past a BAR, an odd notify
offset and a too-short notify structure that pass every other rule, the
first of two good structures winning, a notify offset of 0x10000 not cut
to 16 bits, a capability whose offset and length lie in extended space,
and an index just past the list; plus UBSan halting on its first report.
Trap: rsync keeps the source's mtime, so a scratch build can reuse an
object compiled from the previous run's last mutant; the runner now
touches every file it writes.

## P4 as built (2026-12-23)
MSI-X through GICv2m ([docs/modules/pci.md](../modules/pci.md)):
- **Clean room.** `c2o.test=msix-observe` measured the MSI-X capability
  (ID, table size, enable and hold-back bits, where the table and pending
  bits are) and the GICv2m frame (the type register and the register that
  raises an SPI) before any driver starts. Recorded in
  [CLEANROOM.md](../CLEANROOM.md).
- **Code:** `msi.h` and `msi_core.cpp` (pure: `pci_msix_find`, `v2m_range`,
  `msi_plan_make`), `gicv2m.cpp` (SPI allocation), `virtio_pci.cpp` (vectors),
  and `virtio_interrupt` in the core, shared by INTx and MSI-X.
- **Vectors:** one for the configuration and one per queue, else one for
  all, else INTx. Entries stay masked until `virtio_ready` has set the
  handlers. INTx disable stays on for MSI-X devices.
- **Fallback to INTx:** no capability, no frame for the function, no SPI
  left, a table that doesn't keep what is written, or a vector the device
  refuses. If only some of the planned SPIs can be had, the first serves
  everything.
- **The GIC driver** has an `isb` after the acknowledge: an MSI's handler
  reads only RAM, so nothing else kept its read of the used index after
  the acknowledge, and an edge doesn't come again.
- **Which machines:** a frame serves only the functions whose `msi-map` (or
  `msi-parent`) points at it. The default TCG machine has an ITS, so it stays
  on INTx.
- **Locks, as built** (replacing the rank-44 plan): SPIs are given out once,
  under `pci_lock`, and never returned. No rank-44 spinlock was needed.
- `tools/run-mac.sh --pci` puts the virtio disks and shared folder on PCI.

**Tests:**
- Host `test_pci`: 51,361,177 checks, 0 failed. Adds `test_msix`
  (capability and table bounds, on and off, 20,000 random capabilities),
  `test_v2m` and `test_msi_plan`.
- Boot: 17 new cases: `msix-observe`; in `virtio-pci.sh` `msi-rng`,
  `msi-disk-rw`, `msi-shared-vector`, `msi-no-cap`, `msi-off`,
  `msi-disk-dead`, `msi-9p-rw`, `msi-short` (24 devices, more vectors than
  SPIs), `gpu-msi`, `gpu-panic-msi`, `gpu-resize-msi` and `-shared` (a
  configuration change on its own vector and on a shared one),
  `msi-refuse-config`, `-q0`, `-q1` (the device refuses a vector),
  `desktop-msi`.
- Full suites: 294 boot cases (two shards), `make test-host` and `make test-k7`,
  no failures.
- HVF on the M3: `tools/run-mac.sh --hvf --pci` with a disk (`disk-rw`), the
  disk stress on 8 CPUs 8 times, the rng, 9P read-write, and `gpu-msi`, `gpu-resize-msi`,
  `msi-refuse-q1` and `desktop-msi` through the display harness: all on MSI-X
  through the frame at 0x8020000, SPIs 80-143, as under TCG.
- Not covered by a test: only some of a plan's SPIs usable, a table that
  doesn't keep its writes, and a function whose `msi-map` names another
  controller while a frame exists.

**Review (Opus):** no critical findings. Fixed: no case made a
configuration change arrive over PCI; the fallback part way through was
never run; SPIs were lost when only some could be taken; a queue past
`num_queues` got the configuration's vector; the type register's fields
were cut to a width nobody measured; the table wasn't read back; an
unaligned frame address wasn't refused; `msix-observe` left INTx on; the
missing barrier after the acknowledge.

**Mutation checks** (scratch copy): 44 mutants of `msi_core.cpp`, all caught
(four only after new tests: no capability list at all, a table in BAR5, and
the type register's upper bits, twice), and 10 of the drivers against the
boot cases, all caught. The core was changed once after that (the type
register's whole halves); all 44 were run again on it, all caught.

## P5 as done (2026-12-23)
Under HVF: see P4's tests. In UTM 5.0.9 (QEMU 10.0.12): C2O booted from a
"Linux Kernel" drive found 7 PCI functions, and drove the screen, disk and
random-number device on MSI-X through the frame at 0x8020000, SPIs 80-143.
The disk stress, files over six power-offs, and a forced stop after `sync`
(one journal transaction replayed, `fsck` clean) all held. Details:
[docs/modules/pci.md](../modules/pci.md), "In UTM".

One fix came out of it: the boot timer self-test judged a slow start as a
broken timer and panicked (33 ticks in 333 ms, but 4 interrupts of the 5 it
wants). `timer_check` (`include/timercheck.h`) now looks again until 3 s
have passed. With QEMU held at background priority the old kernel panicked in 3 of
21 boots, the new one in none of 21.

G-utm part 1 is complete. Part 2 is the USB controller (xHCI), keyboard and
tablet.
