# PCI (G-utm part 1)

PCIe for UTM's default VM, where every device sits on PCI. Plan:
[research/g-utm-pci/RESEARCH.md](../../research/g-utm-pci/RESEARCH.md);
decision [028](../decisions/028-pci-and-virtio-pci.md). Built milestone by
milestone: P0 (device tree), P1 (the core), P2 (bridges), P3 (virtio over
PCI with INTx) and P4 (MSI-X through GICv2m) are built, and P5 ran it all
under HVF and in UTM.

## How it works
1. **The device tree** (`kernel/core/fdt.c`, P0) gives the host bridge
   (`pci-host-ecam-generic`): the ECAM region (`reg`), the bus range, the
   windows (`ranges`, 3-cell PCI addresses), the INTx map and the MSI
   controller.
2. **`pci_init`** (`kernel/drivers/pci.cpp`), called by `kmain` before the
   display, maps ECAM one bus (1 MiB) at a time as the walk reaches it
   (Arm BSA: bus << 20 | device << 15 | function << 12, counted from the
   bridge's first bus) and runs the pure core under `pci_lock`.
3. **The pure core** (`kernel/drivers/pci_core.cpp`) works only through
   `struct pci_cfg` (dword reads and writes), so the host tests run it on
   a model:
   - `pci_scan_bus`: function 0 of each device; functions 1-7 only when
     function 0's header type has the multi-function bit; vendor 0xffff is
     absent.
   - `pci_enumerate` (P2): scans the first bus, clears the bus numbers of
     every bridge on it, then gives each bridge in turn the next free bus
     as its secondary, walks what is behind it with the subordinate open to
     the last bus, and trims the subordinate to the deepest bus found
     (depth first). A bridge whose numbers don't stick, or one met after
     the buses run out, is left with none and nothing behind it is
     scanned. Each function's `up` names the bridge it sits behind.
   - `pci_size_bars`: memory decoding off, each BAR written with all ones
     and read back (IEEE 1275), the old values and the Command register
     put back. 32-bit, 64-bit (two slots), prefetchable, I/O. A size that
     isn't a power of two, a 64-bit BAR in slot 5 or a reserved type is
     `PCI_BAR_BAD`. Bridges (header type 1) have BARs 0-1, and which
     windows they have is probed (`win_cap`).
   - `pci_assign`: every memory BAR of every function, in three passes.
     1. Bottom up, each bridge's two windows are sized from what sits on
        its secondary bus: a prefetchable BAR (or window) in its
        prefetchable window, anything else in its memory window (32-bit
        only). Items go largest alignment first; a window is whole MiB,
        aligned to 1 MiB or its largest item, and its prefetchable window
        is 64-bit only when the bridge can be and everything in it is.
     2. The first bus's BARs and bridge windows go in the host bridge's
        windows, the largest alignment first (stable). A 32-bit BAR or
        window goes only in a 32-bit window and below 4 GiB; a 64-bit one in
        a 64-bit window when one fits, else a 32-bit one; nothing that isn't
        prefetchable goes in a prefetchable window.
     3. Top down, each bridge whose own BARs were placed places what its
        windows hold at their offsets. A bridge that stays off drops its
        windows, and everything behind it is `blocked`.
     I/O BARs are left alone: modern virtio needs none.
   - `pci_program`: writes the BARs and turns memory decoding on only if
     the function isn't blocked, every memory BAR of it was placed and none
     is bad. A bridge also gets its windows written, or closed (base above
     limit), and its I/O window closed.
   - `pci_cap_next`: the capability list, ending at a pointer into the
     header (below 0x40), an unaligned one, or the first pointer seen twice
     (so a looping list is finite even for a caller that chains calls).
4. **For drivers:** `pci_count`/`pci_get`, `pci_cfg_read/write`,
   `pci_cap_next_k`, `pci_bar_map` (only for a placed BAR of a function
   with decoding on).

The boot log lists the bridge, its windows, every function and every BAR:
```
c2o: pci: host bridge: ECAM at 0x4010000000, buses 0-255
c2o: pci: window 64-bit 0x8000000000, 512 GiB
c2o: pci: 00:01.0 1af4:1001 class 010000 pin A
c2o: pci: 00:01.0 BAR4 64-bit prefetchable 16 KiB at 0x8000000000
c2o: pci: 00:05.0 bridge to buses 2-3
c2o: pci: 00:05.0 window 32-bit 2 MiB at 0x10100000
c2o: pci: 00:05.0 window prefetchable 64-bit 3 MiB at 0x8000000000
c2o: pci: 03:01.0 BAR4 64-bit prefetchable 16 KiB at 0x8000200000
c2o: pci: 9 functions, 9 decoding
```

## virtio over PCI and INTx (P3)
- **Transport.** The virtio core (`virtio_core.cpp`) runs every transport
  through `struct virtio_ops`. `virtio_pci.cpp` drives modern virtio-pci
  (virtio 1.3 section 4.1): vendor 0x1af4, the modern ids (0x1040 + type)
  and the transitional ids from the spec's table, always through the
  vendor capabilities (`virtio_pci_find`: the first usable common, notify,
  ISR and device structure, each inside a placed memory BAR, aligned and
  long enough). A transitional device's legacy I/O BAR is never used. MMIO
  devices are probed first, so existing names and indexes don't move.
- **Bus mastering.** `pci_set_master` turns Command bit 2 on for the
  function and every bridge above it, before DRIVER_OK (from
  `virtio_begin`); `virtio_abandon` turns it off again on the function
  after the reset, with INTx.
- **INTx.** `pci_program` leaves every function's INTx disabled (Command
  bit 10). `pci_intx_register` routes the pin up through the bridges
  (`pci_intx_route`, the observed swizzle), looks the first-bus device and
  pin up in the host bridge's `interrupt-map`, appends the handler to that
  line's list, registers the line with the GIC the first time, then
  enables INTx on the function. Every handler on a line is called on each
  interrupt; a virtio handler reads its ISR byte, which says whether the
  interrupt was its own and lowers its INTx. Edge-triggered lines are never
  shared.

```
c2o: virtio: pci 02:01.0: type 4
c2o: pci: 00:02.0 INTx: pin A at 00:02.0, irq 37 (level)
c2o: pci: 02:01.0 INTx: pin B at 00:05.0, irq 37 (level)
```

## MSI-X through GICv2m (P4)
An MSI is a memory write. A GICv2m frame (`arm,gic-v2m-frame`) turns the
write into an SPI. QEMU has one under Apple's HVF, where there is no ITS, and
with `-M virt,msi=gicv2m`. The default TCG machine has an ITS, which C2O
doesn't drive, so it stays on INTx.

- **The frame** (`gicv2m.cpp`): `pci_init` calls `msi_init`, which maps the
  frame and reads its SPI range from the type register (`v2m_range` refuses
  an empty range or one outside 32-1019). A frame serves only the functions
  whose `msi-map` (or `msi-parent`) points at it.
- **The capability** (`msi_core.cpp`, `pci_msix_find`): the first MSI-X
  capability, taken only if its table lies wholly inside a placed memory BAR.
  The pending bits are not used.
- **SPIs** are given out once, under `pci_lock`, and never returned.
  `msi_take` registers the next free one as edge-triggered, skipping any
  that `irq_register` refuses.
- **The plan** (`msi_plan_make`): one vector for the configuration and one
  per queue; if the table or the free SPIs are too few, one vector for
  everything; if there are none, INTx.
- **Start** (`virtio_pci.cpp`, after bus mastering): each table entry is
  left masked and gets the address (frame + 0x040) and the SPI's INTID as
  data; MSI-X is turned on and the configuration vector written. Each
  queue's vector is written before the queue is enabled, and every write is
  read back.
- **Unmask** happens in `virtio_ready`, once the driver's handlers are set.
- **Interrupts:** each vector has its own causes (`struct virtio_msi`) and
  calls `virtio_interrupt` directly, without reading the ISR byte.
- **INTx** stays disabled on a function using MSI-X. A function goes to INTx
  if it has no capability or no frame, if no SPI is left, if its table
  doesn't keep what is written, or if the device refuses a vector. If only
  some of the planned SPIs can be had, the first serves everything.
- **Queues past `num_queues`** don't exist (`queue_max` says 0), whatever size
  the device reports for them: they would have no vector.
- **Refusal in tests:** `c2o.test=msix-refuse-config`, `-q0` or `-q1` asks for a
  vector past the table's end, which the device refuses.
- **Stop** (`virtio_abandon`): the vectors are masked and MSI-X turned off.

```
c2o: gicv2m: frame at 0x8020000, SPIs 80-143
c2o: virtio: pci 00:02.0: MSI-X, 2 vectors, irq 81
```

## In UTM (P5, 2026-12-23)
C2O runs in UTM 5.0.9 (its own QEMU, 10.0.12) with a QEMU-backend VM: ARM64
`virt`, hypervisor on, UEFI off, 4 CPUs, 1 GiB, display `virtio-gpu-pci`, one
VirtIO disk, RNG on, one PTY serial port, no network, no sound. UTM's own
command line (its debug log) has `-machine virt,gic-version=3 -accel hvf`, so
C2O gets the GICv2m frame and MSI-X, as with `tools/run-mac.sh --hvf --pci`.

- **The kernel must be a "Linux Kernel" drive** inside the VM's bundle
  (`ImageType` `LinuxKernel` in `config.plist`). `-kernel` with a path outside
  the bundle, as an additional argument, fails: "could not load kernel".
- **Boot arguments** go in the additional arguments: `-append`, then the
  text in double quotes.
- **Works:** screen (1280x800 console), disk (`/data` read-write, files kept
  over power-offs and over a forced stop after `sync`, `disk-rw` and its
  stress), random numbers, 4 CPUs, power-off.
- **Not yet:** UTM's keyboard, mouse and tablet are on USB (`nec-usb-xhci`,
  1033:0194; a second controller, 1b36:000d, for sharing), so they need
  G-utm part 2 (research/g-utm-usb).
- **Typing in the window works with virtio devices instead:** set
  `Input` / `UsbBusSupport` to `Disabled` in `config.plist` and add the
  arguments `-device virtio-keyboard-pci -device virtio-tablet-pci`. Tested
  with the shell and `/bin/paint`, by sending input through UTM's scripting.
- **No driver** for the virtio console device (1af4:1003, UTM's guest agent
  and clipboard).
- **Not tried:** resizing the window, UTM's folder sharing, UEFI boot,
  another Mac.
- UTM's scripting can make, start and stop the VM and give the serial port's
  address, but can't add a kernel drive: export the VM, edit `config.plist`,
  import it.

## Register numbers and the clean room
PCI-SIG's specifications are members-only. The numbers no public document
we could read states (the Command and Status halves, the memory-decoding
bit, the capability-list bit, the multi-function bit, the interrupt pin
byte; for bridges the bus number bytes and the two windows' layout; in
P3 bus mastering, INTx disable, the INTx Status bit and the swizzle) were
measured against QEMU by `c2o.test=pci-observe`, `bridge-observe` and
`intx-observe` and are recorded in [docs/CLEANROOM.md](../CLEANROOM.md). So
are the MSI-X capability and the GICv2m frame's two registers (P4,
`c2o.test=msix-observe`). The boot cases of the same names check the
conclusions again on each run. pci.h and msi.h mark them "observed".

## Locks
`pci_lock` is a kmutex at rank 33 by a written rule (kmutexes carry no
lockrank). It is taken in thread context only, never with a spinlock held:
at boot and probe, by `pci_set_master`, `pci_msi_free`, `pci_msi_take` and
`pci_intx_register` when a driver starts, and by `pci_clear_master` from
`virtio_abandon` (with the
block or 9P driver's own kmutex held, never the other way round). Inside it:
ECAM accesses, `kmalloc` (35) and `irq_register`'s handler table (10).
The shared-INTx dispatcher takes no lock: entries are only appended, each
written before the count that covers it is published (release/acquire).
The SPI allocator is under `pci_lock` too. Decision 028 planned a rank-44
spinlock for it and the INTx lists; neither needed one. A function's MSI-X
capability and table entries are written by its own transport, without the
lock (`pci_msi_take` writes the entry outside it).

## Files
| File | What |
|---|---|
| `kernel/include/pci.h` | Register offsets and observed bits, `struct pci_cfg/pci_func/pci_bar/pci_alloc`, the pure core and the kernel API |
| `kernel/drivers/pci_core.cpp` | The pure core (host-tested) |
| `kernel/drivers/pci.cpp` | The ECAM host bridge driver |
| `kernel/include/virtio_pci.h`, `kernel/drivers/virtio_pci_core.cpp` | virtio device types and capabilities (pure, host-tested) |
| `kernel/drivers/virtio_pci.cpp` | The virtio-pci transport (MSI-X or INTx) |
| `kernel/include/msi.h`, `kernel/drivers/msi_core.cpp` | MSI-X capability, GICv2m SPI range, vector plan (pure, host-tested) |
| `kernel/drivers/gicv2m.cpp` | The GICv2m frame: SPI allocation |
| `kernel/core/ktest_pci.c` | `c2o.test=pci-observe`, `bridge-observe`, `pci-enum`, `intx-observe`, `msix-observe`, `virtio-pci` |
| `tests/host/test_pci.c` | Model of configuration space with bridges that route by bus number: scan, sizing, placement, programming, capabilities, bridges, INTx routing, virtio capabilities, MSI-X, GICv2m range, vector plan; random buses, trees, chains and capability bytes |
| `tests/boot/cases.d/pci.sh` | `pci-observe`, `bridge-observe`, `pci-enum` (+ `-el2`), `pci-none`, `pci-multifn`, `pci-64bit`, `pci-lowmem`, `pci-full`, `pci-bridge`, `pci-bridge-buses`, `intx-observe`, `msix-observe` |
| `tests/boot/cases.d/virtio-pci.sh` | Every virtio driver over PCI, shared lines, behind bridges, MSI-X and the fallbacks to INTx |
| `mk/pci.mk` | Host test rules |

## Traps
- **Read virtio-pci fields at their own width.** QEMU answered a 32-bit
  read at common-config offset 0x10 with 0 in the upper half, where
  `num_queues` lives; a 16-bit read gives the real value. P3 uses
  field-sized accesses.
- **This Mac's QEMU has no `ivshmem`.** Large BARs in the boot cases come
  from `pci-testdev,membar=` (not backed by host memory).
- With `highmem=off` QEMU moves ECAM to 0x3f000000 with 16 buses and drops
  the 64-bit window; 64-bit BARs then go in the 32-bit window.
- At most `PCI_MAX_FUNCS` (64) functions are kept, bridges included.
- QEMU sends a configuration request for a bridge's secondary bus to the
  functions behind it whatever its subordinate says; the subordinate only
  matters for buses deeper down. Stale numbers on a bridge not walked yet
  could claim a bus, which is why every bridge on a bus is cleared before
  any is numbered.
- Memory forwarding doesn't need bus numbers: a bridge with its numbers
  cleared still answers at its windows while its decoding is on
  (`bridge-observe` turns the root ports off before measuring).
- A PCIe root port has one slot: what is behind it is device 0.
- A bridge that keeps bus numbers it was told to clear would clash with
  any numbers given out next to it, so from then on none are (hostile or
  broken hardware only).
- ECAM buses are mapped only while `pci_init` walks them, under
  `pci_lock`; afterwards a bus that was never scanned reads all ones.
- **Static memory counts against `small-ram` (10 MiB).** A static
  `pci_func[64]` (22.5 KiB with the bridge fields) pushed the kernel from
  4192 to 4224 KiB and `small-ram`, then 9 MiB, could no longer start
  `/bin/sh`. The
  walk now runs in a heap scratch array, and only the functions found are
  kept (`kmalloc`).
- Bus mastering must be on at the function and at every bridge above it for
  DMA from behind a bridge (`pci_set_master`, P3).
- The ECAM `reg` base is the bridge's first bus (`bus-range` first), not
  bus 0. QEMU always starts at 0, so no boot case covers another first
  bus.
- `ioremap` maps 4 KiB pages: mapping a 1 GiB BAR whole would cost about
  2 MiB of page tables. Drivers map what they use.
- `pci_cfg_read/write` take no lock. Change the Command register only through
  the helpers that read-modify-write it under `pci_lock` (`pci_set_master`,
  `pci_clear_master`, `pci_intx_register`).
- I/O decoding is never turned on. A function whose memory BARs don't all
  fit, or one behind a bridge that stays off, is left with decoding off,
  even if firmware had turned it on.
- C2O always places BARs itself and turns decoding off while it sizes
  them. Keeping firmware-assigned BARs comes with a UEFI boot path, which
  is not part of G-utm part 1.
- **ioremap space is finite.** Map each BAR once per function, not once
  per structure (`intx-observe` ran out after one device when it mapped
  the same BAR three times).
- **A split queue's used ring starts at 4096** (`VQ_ALIGN`): a 4-entry
  queue needs 8 KiB, not one page (`virtq_bytes`). One page let the device
  write the used ring into a stranger's page.
- **Writing Command with bit 2 off stops a running virtio device**
  (status drops DRIVER_OK); any Command read-modify-write must keep bit 2.
- **INTx starts disabled**: a test or driver that drives a device by hand
  must clear Command bit 10 itself (`intx-observe` does).
- **An MSI's handler reads no device register**, so only the `isb` after the
  GIC acknowledge (`gicv3.cpp`) keeps its read of the used index from
  running early.
- The display tests look only at the first `c2o.test=` on the command line;
  put them first when combining.
- **SPIs are never given back.** A device that gets only part of its plan, or
  later falls back to INTx, keeps the SPIs it took: registered and silent.
- **A refused vector moves the whole device to INTx** (`msix_off`), not only
  that queue.
- **The `irq` shown for an MSI-X device is one SPI**, the last one taken (the
  last queue's, or the only one).
