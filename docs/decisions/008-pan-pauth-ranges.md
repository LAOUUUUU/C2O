# 008: PAN, kernel pointer authentication, and `ranges` in `fdt_reg`

**Date:** 2026-12-01 · **Status:** accepted (hardening tech debt, scope set by the coordinator)

Research: [research/hardening/RESEARCH.md](../../research/hardening/RESEARCH.md).
Module page: [docs/modules/hardening.md](../modules/hardening.md).

## Decision

### PAN
- On every CPU that has FEAT_PAN: `SCTLR_EL1.SPAN = 0` (each exception to
  EL1 sets `PSTATE.PAN`) and `PSTATE.PAN = 1` before the first C code on
  that CPU (`cpu_harden` in `start.S`). The kernel never clears it: all
  user memory goes through `uaccess.c` and the linear map, and that stays
  the only way.
- Without FEAT_PAN (Armv8.0) nothing changes and the boot says so.

### Pointer authentication for the kernel
- Built with `-mbranch-protection=pac-ret`: `PACIASP`/`AUTIASP` in every
  non-leaf function (kernel, C++ drivers, K7 modules). They are hint-space
  NOPs on CPUs without PAuth, so one image runs everywhere.
- **One kernel APIA key for all CPUs, set once per CPU at bring-up and
  never changed.** Threads move between CPUs and authenticate their saved
  return addresses wherever they run, so per-CPU keys would break them.
  Per-thread keys (switched in `cpu_switch`) would also work, but buy
  little until the key source is a real CSPRNG (K10); revisit then.
- **EL0 gets its own key.** `SCTLR_EL1.EnIA` covers EL0 and EL1 together,
  so "EL0 keys off" can't be had: with the kernel's key installed a
  program could sign kernel pointers with `PACIA`. `vectors.S` loads the
  kernel key (plus an `ISB`) on every entry from EL0 before any C runs, and
  the EL0 key on every return to EL0 (the `ERET` synchronises). EL0's key
  is one per boot for now; arm64e (per-process keys, the B and data keys,
  saving keys with the process) comes with the Mac track. The IB, DA and
  DB keys stay off (`EnIB`, `EnDA`, `EnDB` = 0); the GA key is never set
  and the kernel never uses `PACGA`.
- Keys: SHA-512 over a domain string, the counters, MIDR/MPIDR, up to 8
  `RNDR` values (FEAT_RNG) and the DTB's `/chosen/rng-seed` and
  `kaslr-seed`. The first 16 bytes are the kernel key, the next 16 EL0's.
  With only the counter the keys are weak (tech debt until K10's CSPRNG);
  the boot line names the sources.
- The keys live in `.rodata` (`pauth_state` in `start.S`): written before
  `vm_init`, while the boot tables map the image writable, read-only after.
- At the EL2 drop `HCR_EL2.APK` and `.API` are set when the CPU has PAuth,
  so EL1 can write the key registers and use PAC instructions.
- The fault report names a failed authentication: EC 0x1C (FPAC), or an
  EL1 instruction abort at a non-canonical address (no FPAC), when PAuth
  is on; and a kernel load from user memory when the CPU has PAN.
- The boot tests' EL0-entry probe is a mode flag and a fixed function
  (`ktest_el0_mode`, `ktest_el0_entry`), not a function pointer, so the
  hook in `trap.c` gives a kernel write primitive no call target.
- **No BTI yet**: it needs the GP bit on kernel text (`vm.c`), landing pads
  in assembly reached by `br`/`blr` and in K7's veneers, and module text
  mapped with GP. Tech debt.

### `fdt_reg` translates through `ranges`
- `fdt_reg` returns a CPU physical address: the node's `reg` read with its
  bus's cells, then translated through every bus's `ranges` up to the
  root. No `ranges` = no CPU address (an error), empty = identity, the
  whole region must fit in one window, at most 2 address cells per level.
- `fdt_reg_raw` returns the bus-local value; CPU ids under `/cpus` (no
  `ranges`) use it.

## Why
- PAN turns any stray kernel dereference of a user pointer into a fault
  instead of a silent read or write of memory the user controls.
- pac-ret makes overwriting a saved return address (the usual first step
  of a kernel exploit) fault instead of jumping, at the cost of two hint
  instructions per non-leaf function and one key load plus `ISB` per
  entry from EL0.
- Without `ranges`, every device behind a translating bus would get a
  wrong address; QEMU virt has none, real boards do.

## Rejected
- Leaving EnIA on with the kernel key while EL0 runs (the brief's "EL0 keys
  disabled"): makes the kernel key a user-callable signing oracle.
- Per-CPU keys: breaks migration.
- `-mbranch-protection=standard` (pac-ret + BTI) now: BTI needs changes in
  `vm.c` and the module loader, outside this lane.
