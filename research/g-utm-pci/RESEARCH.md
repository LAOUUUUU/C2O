# Research: G-utm part 1, PCIe host bridge + virtio-pci
**Date:** 2026-12-09
**Status:** APPROVED by Lao 2026-12-09 as written (decisions 1-4 as recommended; via the coordinator). P0 started
**Researcher:** Claude Code (session `disk`, for the coordinator; web research by Haiku agents, read as data and checked against the local QEMU 11.1.3)

## Question
UTM's default ARM64 VM puts its devices on PCI, not on virtio-mmio. C2O only
knows virtio-mmio today, so in UTM it would find no disk, no screen and no
RNG. What does C2O need to find and drive PCI devices on QEMU's `virt`
machine: the host bridge, interrupts (INTx, then MSI-X), and the virtio PCI
transport under the existing virtio core? Then virtio-blk, virtio-gpu,
virtio-input, virtio-rng and virtio-9p work over PCI as they do over MMIO.
USB (xHCI, keyboard and tablet) is G-utm part 2 and is not covered here.

## Context
- Pulled forward by Lao 2026-12-03 for the UTM tester preview (STATUS.md
  Next up; persistent-disk brief, "Decisions by Lao" 3).
- The desktop brief ([research/desktop/RESEARCH.md](../desktop/RESEARCH.md),
  kernel-prerequisites table) already named the gap: "PCIe: ECAM from the
  DTB, `ranges`, `interrupt-map` (new), 64-bit windows through `ioremap`,
  INTx first (MSI-X needs an ITS or GICv2m) + virtio-pci".
- Numbers from the coordinator (2026-12-09): **decision 028**; lock
  **rank 44** for the GICv2m SPI allocator and the shared-INTx handler
  chain (a spinlock; CHAN 43 below, VIRTIO 45 above, GIC 60 can nest
  inside it); **rank 33** for the PCI probe and BAR-allocation lock (a
  kmutex, below KMALLOC 35 and PMM 40, so it may allocate while held).

## Findings

### Internal: what exists
| Piece | State | Notes |
|---|---|---|
| virtio core (`kernel/include/virtio.h`, `virtio_mmio.cpp`, `virtio_ring.cpp`) | MMIO only | `struct virtio_dev` holds `base` and `version` and the MMIO register code; split rings are transport-free and host-tested. Drivers (blk, gpu, input, rng, 9p) use `virtio_find/begin/queue_setup/ready/add/get_used/cfg*`. They read `version` and `phys` only for log lines. |
| virtio-gpu's panic path | MMIO only | `virtio_panic_restart`/`virtio_panic_kick` reset the device and use queue 0 lock-free. Needs a PCI version. |
| Device tree | `fdt_reg` follows `ranges` (hardening, decision 008); `fdt_interrupt` for plain `interrupts` | **No `interrupt-map`, `msi-map` or PCI `ranges` decoding** (3-cell PCI addresses). |
| `ioremap` | any physical address below 2^47 | Covers QEMU's ECAM (0x40_1000_0000) and its 64-bit window (0x80_0000_0000, 512 GiB). Map ECAM per bus (1 MiB) as found, not 256 MiB at once. |
| Interrupts (`irq.h`, `gicv3.cpp`) | one handler per INTID; all SPIs to CPU 0 | **INTx lines are shared** (4 SPIs for every slot), so it needs a handler chain. MSIs through GICv2m are plain edge SPIs: nothing new in the GIC driver. |
| DMA | physical address = bus address, `dma-coherent` | Same as virtio-mmio today. No IOMMU (`VIRTIO_F_ACCESS_PLATFORM` is not offered by QEMU's plain devices). |

### Observed on this Mac (QEMU 11.1.3, `dumpdtb`, 2026-12-09)
Our own observation, the strongest source here:
- `virt` with GICv3 has a `pcie@10000000` node:
  - `compatible = "pci-host-ecam-generic"`, `device_type = "pci"`,
    `#address-cells = 3`, `#size-cells = 2`, `bus-range = <0 0xff>`;
  - ECAM `reg` at 0x40_1000_0000, size 0x1000_0000 (256 buses, "highmem ECAM");
  - `ranges`: I/O 64 KiB at 0x3eff_0000, 32-bit memory 0x1000_0000-0x3eff_0000,
    64-bit memory 0x80_0000_0000 + 512 GiB;
  - `interrupt-map-mask = <0x1800 0 0 7>` and a 16-entry `interrupt-map`
    (4 slots x INTA-D) onto SPIs 3-6, level-triggered;
  - `msi-map = <0 &msi 0 0x10000>`, `dma-coherent`.
- **With `-accel hvf` this QEMU uses Apple's hardware vGIC:**
  - `its=on` fails with "ITS not supported on HVF when using the hardware vGIC";
  - the MSI controller is a **GICv2m frame** (`v2m@8020000`,
    `compatible = "arm,gic-v2m-frame"`, `msi-controller`) beside the GICv3;
  - GICv2 is refused under HVF.
- With TCG the default MSI controller is an ITS. **`-M virt,msi=gicv2m` gives
  the same v2m layout as HVF**, so CI can test the HVF path without a Mac.
  (The UTM research agent read QEMU's page as "GICv2m only with GICv2";
  our dumps show otherwise for 11.1.3. Observation wins.)

### External: virtio over PCI ([EXTERNAL-virtio-pci.md](EXTERNAL-virtio-pci.md))
OASIS virtio 1.3 (CSD01, 2023-10-06), PCI transport section:
- **IDs:** vendor 0x1AF4; modern device ID 0x1040 + type (block 0x1042,
  gpu 0x1050, input 0x1052, entropy 0x1044, 9p 0x1049); transitional
  IDs 0x1000-0x103F. We drive the **modern interface only** and skip a
  device with no virtio capabilities.
- **Capabilities:** vendor-specific capabilities, `cfg_type`: 1 common,
  2 notify, 3 ISR, 4 device, 5 PCI-cfg access, 8 shared memory. Each gives
  a BAR, an offset and a length; the first one of each type we support wins.
- **Common config** (64 bytes): the same steps as MMIO's modern transport.
  It holds feature select/value, `config_msix_vector`, `num_queues`,
  `device_status`, `config_generation`, `queue_select`, `queue_size`,
  `queue_msix_vector`, `queue_enable`, `queue_notify_off`, and the three
  64-bit queue addresses (written as two 32-bit halves).
- **Notify:** address = cap offset + `queue_notify_off` x
  `notify_off_multiplier`; a 16-bit write of the queue index.
- **ISR:** bit 0 queue, bit 1 config; reading clears it and lowers INTx.
  INTx only.
- **MSI-X:** per-queue and config vectors, `0xFFFF` = none. Read each one
  back: the device answers `0xFFFF` if it can't use it.

### External: PCI itself ([EXTERNAL-pci.md](EXTERNAL-pci.md))
- **Stated in public documents:**
  - ECAM address = base + (bus << 20 | dev << 15 | fn << 12) + register;
    4 KiB per function (Arm BSA 1.0C, dt-schema `host-generic-pci`);
  - the 3-cell PCI address and its space codes, and INTA-D = 1-4 (IEEE 1275
    PCI binding rev 2.1);
  - type 0 header offsets (AMD PG213); BAR sizing by writing all ones
    (IEEE 1275);
  - MSI-X table entries (16 bytes, mask bit) (AMD PG195);
  - MSIs are edge-triggered writes and INTx are level SPIs, GICv2m turns an
    MSI into an SPI (Arm BSA, SBSA 3.1).
- **Not confirmed in any public document we could read:**
  - the Command register bits (memory space, bus master, INTx disable), the
    Status capabilities-list bit, the header-type multi-function bit;
  - the capability IDs (MSI, MSI-X, PCIe);
  - the MSI-X message-control and BIR fields;
  - the GICv2m register offsets (`MSI_TYPER`, `MSI_SETSPI_NS`).

  PCI-SIG's specs are members-only (pcisig.com also refuses our fetcher), and
  Arm's SBSA page didn't render. **Clean-room flag:** while searching, a
  research agent saw search-result snippets quoting Linux and QEMU source
  for these values. It didn't open those pages, and nothing from them is
  used; see "Decisions for Lao" 1.

### External: UTM ([EXTERNAL-utm.md](EXTERNAL-utm.md))
- UTM 5.0.9 (Nov 2026), QEMU backend, ARM64:
  - machine `virt` with `gic-version=3`, HVF when the Mac allows;
  - UEFI (EDK2) firmware by default;
  - disk "VirtIO", display `virtio-ramfb`, network `virtio-net-pci`;
  - USB 3 bus (xHCI) for keyboard and tablet, Intel HDA sound, an RNG;
  - serial: a built-in terminal, or a PTY.
- Everything is on PCI. Exact QEMU device names: unverified.
- The 5.0.9 notes mention HVF's built-in interrupt controller (macOS 15+),
  which is where our HVF observation applies: **expect GICv2m, no ITS.**
- **Booting C2O in UTM:** a "Linux Kernel" drive (with optional DTB and boot
  arguments) emits `-kernel`, and UTM then skips UEFI. Nobody assigns PCI
  BARs before us, so **C2O assigns BARs itself**; that is also how QEMU's
  `-kernel` works today. UTM's docs call these drive types deprecated.
  "Custom Arguments" (QEMU tab) and "Machine Properties" are the escape
  hatches (for example `msi=gicv2m`). A UEFI boot path (an EFI stub) is not
  part of this brief.

## Recommendation

### 1. Shape
```
fdt.c          interrupt-map, msi-map, PCI ranges decoding (pure, host-tested)
pci_core.c     pure: config-space walk, BAR sizing/assignment, capability list,
               MSI-X table layout (host-tested on a fake ECAM, fuzzed)
pci.cpp        the host bridge driver: ECAM from the DTB, enumerate, assign BARs,
               enable decode + bus mastering, INTx routing, /dev/pci listing later
gicv2m.cpp     the MSI frame: SPI range from MSI_TYPER, allocate/free SPIs (rank 44)
irq.c          shared handlers: several devices on one INTID (rank 44)
virtio_pci.cpp the virtio PCI transport: caps, common cfg, notify, ISR, MSI-X
virtio core    a transport table under struct virtio_dev (mmio | pci); drivers unchanged
```
- **The virtio core becomes transport-neutral.**
  - `struct virtio_dev` gets a small ops table: reset, status, features,
    queue setup, notify, config read/write and generation, interrupt
    setup, the panic restart. `virtio_mmio.cpp` moves its code behind it.
  - `virtio_find(type, nth)` returns MMIO and PCI devices alike, MMIO first
    (QEMU's `virt` order today), so existing boot cases see the same names.
  - Drivers only change their log lines (`modern` / `pci`).
- **BARs:**
  - assigned by us from the `ranges` windows, largest alignment first;
  - 64-bit BARs go in the 64-bit window when there is one, else the 32-bit one;
  - I/O BARs are skipped (modern virtio doesn't need them).
  - If firmware already assigned them (a later UEFI boot), we keep what is
    valid and inside a window.
- **Bus 0 only at first.** QEMU's `virt` puts every `-device` on bus 0.
  Type 1 bridges (pcie-root-port, which UTM may add) are walked in P2,
  with bus numbers assigned depth-first.
- **Interrupts:**
  - **INTx first**: the swizzled pin through `interrupt-map` to a level
    SPI, shared, ISR read in the handler.
  - **Then MSI-X through GICv2m**: one vector for config plus one per queue,
    or one shared vector when SPIs run short. Each vector is an edge SPI
    from the v2m range.
  - Falls back to INTx when there is no MSI controller, no MSI-X
    capability, or the vector read-back says `0xFFFF`.
  - The ITS (LPIs, command queue, tables) is **not** in this part: only
    TCG has one by default, and UTM under HVF can't. Noted for later.
- **Locks:**
  - `pci_lock` (kmutex, rank 33) for probe and BAR assignment, held only at
    boot and probe;
  - `irq_share_lock` (spinlock, rank 44) for the shared-handler chains
    and the v2m allocator;
  - the virtio device lock (45) as today.

### 2. What the panic path needs
virtio-gpu's panic screen must keep working over PCI: polled, with no MSI
or INTx (interrupts are off then). The PCI ops implement
`panic_restart`/`panic_kick` without locks, as MMIO does: reset through
common config, set up queue 0 again, notify by plain store.

## Milestones
| # | What | Tests | Size |
|---|---|---|---|
| **P0** | Decision 028; `fdt` gains `interrupt-map` (with `#address-cells`/`#interrupt-cells` of the parent), `msi-map`/`msi-parent`, PCI `ranges` decoding | host `test_fdt`: QEMU's own dumped DTBs (TCG, HVF, gicv2m), hand-made maps, 100,000 fuzzed blobs never read past the end | S |
| **P1** | PCI core: ECAM, enumerate bus 0 (all 8 functions of multi-function devices), BAR sizing and assignment, decode + bus master, capability walk; boot log lists each function (`c2o: pci: 00:01.0 1af4:1042 virtio block, BAR4 64-bit 16 KiB at ...`) | host `test_pci`: a fake ECAM with model devices (32/64-bit BARs, prefetchable, a full window, a capability loop, a 0xFFFF device, a function 0 that says single-function); fuzz the config space (300,000 cases: never outside a window, never a loop). Boot `pci-enum` (TCG: blk + gpu + rng on PCI), `pci-none` (no PCI devices: nothing changes) | M |
| **P2** | Type 1 bridges (`pcie-root-port`), bus numbers depth-first, windows through the bridge | host model with two levels of bridges; boot `pci-bridge` (devices behind root ports) | S-M |
| **P3** | virtio-pci transport with INTx; the core's transport table; blk, rng, input, 9p, gpu over PCI | host test of capability parsing (overlaps, BAR out of range, short lengths, duplicates), shared ISR handling. Boot: `pci-virtio-blk` (the disk cases' checks over PCI, with `disk-rw` and `disk-c2fs-persist` re-run on `virtio-blk-pci`), `pci-virtio-gpu` (screendump like G2), `pci-virtio-input` (QMP keys), `pci-virtio-rng`, `pci-9p`, `pci-intx-shared` (8 devices on 4 SPIs), `pci-panic-qr` (panic screen over PCI) | M-L |
| **P4** | GICv2m + MSI-X: v2m frame from the DTB, SPI allocation, MSI-X table setup, per-queue vectors, fallback to INTx | host: SPI allocator, vector plans for every queue count against the SPIs left. Boot with `-M virt,msi=gicv2m`: the P3 cases again over MSI-X, `pci-msi-short` (more queues than SPIs: shared vector), `pci-msi-off` (`msi=off`: INTx) | M |
| **P5** | HVF and UTM by hand: `tools/run-mac.sh --pci` (HVF, devices on PCI); a UTM VM with a "Linux Kernel" drive; disk, screen, RNG in UTM; recorded in the module page | by hand on the M3, notes with screenshots | S |

All existing boot cases keep running on virtio-mmio unchanged; the PCI
cases run the same checks with `-device virtio-*-pci`. A full-suite run
comes before each hand-over.

## Test plan sketch
- **Host:**
  - pure code tested against QEMU's own DTBs and against a fake ECAM model;
  - fuzzing of config space and capabilities (a hostile device must never
    make us map outside a window or loop);
  - the v2m allocator.
- **Boot (TCG on CI, the Mac for HVF):**
  - every virtio device over PCI, with INTx and with MSI-X (`msi=gicv2m`);
  - shared INTx, bridges, no PCI devices, more queues than SPIs;
  - the panic QR over PCI.
- **By hand:** HVF (`tools/run-mac.sh --pci`) and UTM 5.0.9 with the "Linux
  Kernel" drive.
- **Mutation checks** for each milestone on a scratch copy.

## Risks & unknowns
- **The register numbers** listed under "Not confirmed" have no public
  source we could read (decision 1 below).
- **UTM's real arguments are unverified:**
  - its QEMU version, exact device names, and whether `virtio-ramfb` is
    `virtio-gpu-pci` plus ramfb;
  - whether the "Linux Kernel" drive is still in the UI;
  - whether MSIs go to a v2m frame there.
  
  P5 checks them by hand; UTM's "Command Line" view shows the arguments.
- **`virtio-ramfb`:** if UTM's display is a ramfb plus a virtio-gpu, the
  G1 ramfb driver (fw_cfg) and the virtio-gpu driver must not both drive
  the screen. Pick virtio-gpu when present (P3).
- **Shared INTx under load:** level SPIs stay asserted until every device's
  ISR is read. The handler must read each device on the line, or the line
  storms. The boot case `pci-intx-shared` is there for this.
- **UEFI boot** (no "Linux Kernel" drive): needs an EFI stub and keeping
  firmware-assigned BARs. Not in this part; flagged for the tester-preview
  plan.
- **An ITS** for TCG-only setups: later, only if a target needs it.

## Decisions for Lao
1. **Where the PCI register numbers come from (clean room).** For the
   Command bits, capability IDs, MSI-X control fields and GICv2m register
   offsets, no public document we could read states them: PCI-SIG's specs
   are members-only.
   - **Recommended:** treat them as interface facts, as decided for 9P
     message numbers. Confirm each by our own observation against QEMU and
     record it in `docs/CLEANROOM.md`, with the sources that do state the
     structure (IEEE 1275, Arm BSA, AMD PG195/PG213, the virtio spec). The
     observations:
     - walk QEMU's capability lists and match each ID to the structure it
       introduces (the virtio caps are stated by the virtio spec);
     - flip Command bits and watch BAR decoding;
     - read `MSI_TYPER` and check its SPI range against the DTB;
     - write an SPI number and see that SPI arrive.
   - Alternative: Lao or another person checks them against a document we
     can't fetch (a member copy, Arm's SBSA PDF).
2. **INTx before MSI-X** (recommended, as the desktop brief planned), or
   MSI-X straight away.
3. **No ITS in this part** (recommended): HVF and UTM can't have one.
4. **The UEFI boot path stays out** of G-utm part 1 (recommended). UTM's
   "Linux Kernel" drive is the way in for the preview; an EFI stub is its
   own item.

## Next steps
- [x] Lao approved the plan and decisions 1-4 as recommended (2026-12-09). Decision 1: each register number is derived from our own observation against QEMU and recorded in `docs/CLEANROOM.md`; the withheld snippet values stay out
- [ ] P0: decision 028, `fdt` maps; then P1-P5 in order, each with tests
  first, the full suite, a review (Opus for P1/P3/P4, kernel), mutation
  checks, docs, and a hand-over to the coordinator

## Sources
- Our own observation: QEMU 11.1.3 `-M virt,gic-version=3[,msi=gicv2m|its=on]`
  `dumpdtb`, TCG and `-accel hvf`, 2026-12-09.
- [EXTERNAL-virtio-pci.md](EXTERNAL-virtio-pci.md): OASIS virtio 1.3 CSD01
  (docs.oasis-open.org/virtio/virtio/v1.3/).
- [EXTERNAL-pci.md](EXTERNAL-pci.md): Arm BSA 1.0C (DEN0094C), SBSA 3.1
  (DEN0029A), IEEE 1275 PCI Bus Binding rev 2.1, dt-schema
  `host-generic-pci`, AMD PG195/PG213, Wikipedia (secondary).
- [EXTERNAL-utm.md](EXTERNAL-utm.md): UTM docs and 5.0.9 release notes;
  QEMU 11.1 release notes and `virt` page; a QEMU HVF vGIC patch cover
  letter.
- [research/desktop/RESEARCH.md](../desktop/RESEARCH.md): the prerequisite
  table this plan fills in.
