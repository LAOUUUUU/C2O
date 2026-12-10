# PCI (G-utm part 1)

PCIe for UTM's default VM, where every device sits on PCI. Plan:
[research/g-utm-pci/RESEARCH.md](../../research/g-utm-pci/RESEARCH.md);
decision [028](../decisions/028-pci-and-virtio-pci.md). Built milestone by
milestone: P0 (device tree), P1 (the core) and P2 (bridges) so far; virtio
over PCI with INTx (P3) and MSI-X through GICv2m (P4) follow.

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

## Register numbers and the clean room
PCI-SIG's specifications are members-only. The numbers no public document
we could read states (the Command and Status halves, the memory-decoding
bit, the capability-list bit, the multi-function bit, the interrupt pin
byte; for bridges the bus number bytes and the two windows' layout) were
measured against QEMU by `c2o.test=pci-observe` and `bridge-observe` and
are recorded in [docs/CLEANROOM.md](../CLEANROOM.md). The boot cases of the
same names check every conclusion again on each run. pci.h marks each one
"observed".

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
| `kernel/core/ktest_pci.c` | `c2o.test=pci-observe`, `bridge-observe`, `pci-enum` |
| `tests/host/test_pci.c` | Model of configuration space with bridges that route by bus number: scan, sizing, placement, programming, capabilities, bridges; 20,000 random buses and 20,000 random trees |
| `tests/boot/cases.d/pci.sh` | `pci-observe`, `bridge-observe`, `pci-enum` (+ `-el2`), `pci-none`, `pci-multifn`, `pci-64bit`, `pci-lowmem`, `pci-full`, `pci-bridge`, `pci-bridge-buses` |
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
- **Static memory counts against `small-ram` (9 MiB).** A static
  `pci_func[64]` (22.5 KiB with the bridge fields) pushed the kernel from
  4192 to 4224 KiB and `small-ram` could no longer start `/bin/sh`. The
  walk now runs in a heap scratch array, and only the functions found are
  kept (`kmalloc`).
- Bus mastering (DMA from behind a bridge needs it on the bridges too) comes
  with P3.
- The ECAM `reg` base is the bridge's first bus (`bus-range` first), not
  bus 0. QEMU always starts at 0, so no boot case covers another first
  bus.
- `ioremap` maps 4 KiB pages: mapping a 1 GiB BAR whole would cost about
  2 MiB of page tables. Drivers map what they use.
- `pci_cfg_read/write` take no lock. A driver that changes the Command
  register (bus mastering, P3) needs a read-modify-write helper under
  `pci_lock` first.
- I/O decoding is never turned on. A function whose memory BARs don't all
  fit, or one behind a bridge that stays off, is left with decoding off,
  even if firmware had turned it on.
- C2O always places BARs itself and turns decoding off while it sizes
  them. Keeping firmware-assigned BARs comes with a UEFI boot path, which
  is not part of G-utm part 1.
