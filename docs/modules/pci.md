# PCI (G-utm part 1)

PCIe for UTM's default VM, where every device sits on PCI. Plan:
[research/g-utm-pci/RESEARCH.md](../../research/g-utm-pci/RESEARCH.md);
decision [028](../decisions/028-pci-and-virtio-pci.md). Built milestone by
milestone: P0 (device tree) and P1 (this page's core) so far; bridges (P2),
virtio over PCI with INTx (P3) and MSI-X through GICv2m (P4) follow.

## How it works
1. **The device tree** (`kernel/core/fdt.c`, P0) gives the host bridge
   (`pci-host-ecam-generic`): the ECAM region (`reg`), the bus range, the
   windows (`ranges`, 3-cell PCI addresses), the INTx map and the MSI
   controller.
2. **`pci_init`** (`kernel/drivers/pci.cpp`), called by `kmain` before the
   display, maps the first bus's 1 MiB of ECAM (Arm BSA: bus << 20 |
   device << 15 | function << 12) and runs the pure core over it under
   `pci_lock`.
3. **The pure core** (`kernel/drivers/pci_core.cpp`) works only through
   `struct pci_cfg` (dword reads and writes), so the host tests run it on
   a model:
   - `pci_scan_bus`: function 0 of each device; functions 1-7 only when
     function 0's header type has the multi-function bit; vendor 0xffff is
     absent.
   - `pci_size_bars`: memory decoding off, each BAR written with all ones
     and read back (IEEE 1275), the old values and the Command register
     put back. 32-bit, 64-bit (two slots), prefetchable, I/O. A size that
     isn't a power of two, a 64-bit BAR in slot 5 or a reserved type is
     `PCI_BAR_BAD`. Bridges (header type 1) get no BARs until P2.
   - `pci_assign`: every memory BAR of every function, the largest first
     (stable), each at the next address in a window aligned to its size,
     so nothing overlaps and there are no gaps. A 32-bit BAR goes only in a
     32-bit window and below 4 GiB; a 64-bit BAR in a 64-bit window when
     one fits, else a 32-bit one; a BAR that isn't prefetchable never goes
     in a prefetchable window. I/O BARs are left alone: modern virtio needs
     none.
   - `pci_program`: writes the BARs and turns memory decoding on only if
     every memory BAR of the function was placed and none is bad.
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
c2o: pci: 4 functions, 4 decoding
```

## Register numbers and the clean room
PCI-SIG's specifications are members-only. The numbers no public document
we could read states (the Command and Status halves, the memory-decoding
bit, the capability-list bit, the multi-function bit, the interrupt pin
byte) were measured against QEMU by `c2o.test=pci-observe` and are
recorded in [docs/CLEANROOM.md](../CLEANROOM.md). The boot case
`pci-observe` checks every conclusion again on each run. pci.h marks each
one "observed".

## Locks
`pci_lock` is a kmutex at rank 33 by a written rule (kmutexes carry no
lockrank): taken only at boot and probe, with nothing at rank 33 or below
held, and it may allocate while held.

## Files
| File | What |
|---|---|
| `kernel/include/pci.h` | Register offsets and observed bits, `struct pci_cfg/pci_func/pci_bar/pci_alloc`, the pure core and the kernel API |
| `kernel/drivers/pci_core.cpp` | The pure core (host-tested) |
| `kernel/drivers/pci.cpp` | The ECAM host bridge driver |
| `kernel/core/ktest_pci.c` | `c2o.test=pci-observe`, `pci-enum` |
| `tests/host/test_pci.c` | Model of configuration space: scan, sizing, placement, programming, capabilities, 20,000 random buses |
| `tests/boot/cases.d/pci.sh` | `pci-observe`, `pci-enum` (+ `-el2`), `pci-none`, `pci-multifn`, `pci-64bit`, `pci-lowmem`, `pci-full` |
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
- Only bus 0 is mapped and scanned until P2 (bridges). At most
  `PCI_MAX_FUNCS` (64) functions are kept.
- The ECAM `reg` base is the bridge's first bus (`bus-range` first), not
  bus 0. QEMU always starts at 0, so no boot case covers another first
  bus.
- `ioremap` maps 4 KiB pages: mapping a 1 GiB BAR whole would cost about
  2 MiB of page tables. Drivers map what they use.
- `pci_cfg_read/write` take no lock. A driver that changes the Command
  register (bus mastering, P3) needs a read-modify-write helper under
  `pci_lock` first.
- I/O decoding is never turned on. A function whose memory BARs don't all
  fit, or a bridge (until P2), is left with decoding off, even if firmware
  had turned it on.
- C2O always places BARs itself and turns decoding off while it sizes
  them. Keeping firmware-assigned BARs comes with a UEFI boot path, which
  is not part of G-utm part 1.
