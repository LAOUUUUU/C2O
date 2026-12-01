# State

**Updated:** 2026-12-01 (K5)

## Done
- Plan and research (2026-11-30): roadmap, three research briefs, clean-room
  rules, lessons from the old MacxOS code.

## Parked
- Phase 1 (parked by Lao 2026-11-30, "logo later"): Lao picked direction 1, Twin hex, from brand/logo-directions.png. Still to do: final mark (white C inside the dark overlap of the two hexagons; draw the overlap as its own path, not a multiply blend, so SVG exports match), wordmark lockup, 16 px check, exported sizes.

- Kernel brief approved by Lao (2026-11-30), with the Hub / support-pack goal (K7).
- **K1** (2026-11-30): boot to `Hello from C2O` and power-off. Image header,
  EL2 → EL1 drop, load-address check, DTB reader (bounds-checked, fuzzed),
  kprintf, C++ driver registry with a PL011 console from the DTB, PSCI
  power-off. Tests: kfmt 37 + fdt 43 host checks, boot cases el1 / el2-drop /
  one-cpu / el2-max / fault-report. Review (Sonnet) fixes: full EL2 reset
  before the drop, EL1 vectors with fault reports, DTB pointer checks,
  DTB v17 only, kfmt width clamp, early UART only on QEMU virt. Booted by hand under HVF on the M3 at EL1 and at EL2 (dropped to
  EL1). 10 mutation checks, all caught (two after strengthening the tests).
  See docs/modules/boot.md, decision 001.

- **K2** (2026-12-01, on dev): full trap frames and fault reports, IRQ layer,
  GICv3 (both security views, routing after ARE, DTB trigger types), 100 Hz
  virtual timer, PL011 receive interrupts, PSCI_VERSION. Sonnet review fixed.
  9 boot cases pass; frame tests cover every register, the flags, sp_el0 and
  the IRQ path; 16 mutation checks caught. Boots under HVF on the M3 at EL1
  and EL2 with 30 ticks / 30 interrupts in 300 ms. See
  docs/modules/interrupts.md.

- **K3a** (2026-12-01): buddy page allocator, RAM and reserved regions from
  the DTB (/memory, /memreserve/, /reserved-memory, kernel, DTB), boot
  self-test. See docs/modules/memory.md.

- **K3b** (2026-12-01): MMU on, kernel at 0xffff000040200000, W^X sections,
  RAM linear map, device window with ioremap, null guard (TTBR0 off), stack
  guard page. Review fixes: RAM above 2 GiB held back until the linear map
  exists, TTBR1 switched break-before-make from the identity map, cache
  clean before and after the boot writes, IPS capped, no-map regions out of
  the linear map. 16 boot cases (incl. 4 GiB); HVF on the M3 at EL1/EL2 with
  512 MiB and 4 GiB. Decision 002.

- **K4** (2026-12-01): kernel threads (create/exit/join/sleep/yield, idle
  per CPU), preemptive round robin (one queue, 20 ms slices, preemption at
  IRQ exit), ranked ticket spinlocks, PSCI CPU_ON bring-up with per-CPU
  data in TPIDR_EL1, per-CPU GIC and timer, wake/stop SGIs, 32 KiB stack
  slots with overflow caught at vector entry and reported from a per-CPU
  exception stack, inner-shareable TLB invalidation for freed stacks;
  allocator, ioremap and console locked. 24 boot cases (threads, preempt,
  smp-lock, lock-order, stack-overflow, threads from EL2); HVF on the M3
  with 4 and 8 CPUs, EL1/EL2, 4 GiB. See docs/modules/smp.md, decision 003.

- **K5** (2026-12-01): user processes at EL0, one thread each, own TTBR0
  tables with an 8-bit ASID (TTBR0 walks off for kernel threads, `TLBI
  ASIDE1IS` before reuse); ELF64 static loader through a binary-format
  registry (`struct binfmt`, format-neutral `exec_image`); personalities
  picked at exec from an ELF note, gate immediate checked (a mismatch kills
  the process): native `svc #0xC2` (exit, write, yield, sleep_ms, getpid,
  spawn, wait, clock_ms) and a test personality (`svc #0x7E`, x16); user
  pointers checked against the process's tables and copied through the
  linear map (`EFAULT`, never a kernel fault); W^X user pages, NX stack with
  a guard; FP/SIMD + TPIDR_EL0 switched eagerly; user faults reported and
  only that process killed; I-cache synced after loading code. Test
  programs in `user/`, embedded in the image. Host: ELF/binfmt/personality
  tests + 300,000-input fuzz under ASan, uaccess, user page tables. 39 boot
  cases (15 new: user-hello, -syscalls, -gate, -fault (12 kinds), -badptr,
  -fp (4 and 1 CPU), -two, -pers, -repeat, -preempt-1cpu, -regs-1cpu,
  -limit, -all at EL2 and on -cpu max), each checking every page comes
  back. Sonnet review fixes: CNTKCTL_EL1/PMUSERENR_EL0 cleared (EL0 could
  have stopped the tick), spawn/reap race (`spawned` flag), 256 MiB segment
  cap, exit codes masked to 0-255, `nr_reg` used, canonical check in
  `pt_translate`, one I-cache invalidate per program; new tests for memory
  isolation, zeroed FP at start, the EL0 register frame, the process limit. 36 mutation checks (scratch copies on the box): 34 caught, among them a
  missing I-cache sync, caught only under HVF (5 of 5 boots ran stale
  code; TCG can't see it), and x18 not restored, caught after the regs test
  got per-process values. Two survive by design: not reserving the EL0
  frame (equivalent today: `user_start` never returns) and not clearing
  CNTKCTL_EL1 (QEMU and HVF reset it to 0; the clear is for hardware).
  HVF on the M3: `c2o.test=user-all` passed 14 times: EL1 with 4 CPUs
  (7), EL2 (2), 8 CPUs with 4 GiB (2), 8 CPUs at EL2, 1 CPU (2). See
  docs/modules/processes.md, decision 004.

## In progress
- Nothing.
- dev also holds the website session's commits, which Lao hasn't cleared for
  publishing; main gets kernel commits by cherry-pick.

## Next
- K6: VFS, RAM disk, console input, a shell (programs move out of the
  kernel image).

## Open questions
- No licence file yet: until one is added the public code is all rights
  reserved. Lao to choose.

## Repo
- Public: https://github.com/LAOUUUUU/C2O (main + dev), commits as the
  GitHub no-reply address. The build box is set in `tools/box.conf` (not
  committed). The old code lives in the private `LAOUUUUU/MacxOS`.

## Tech debt
- K5: one thread per process; no fork/exec/signals/kill-from-outside; the
  console is the only file. PAN is off (all user access goes through
  uaccess.c, but nothing enforces it). The binfmt and personality
  registries have no lock (boot-time registration only until K7). An ELF
  without a C2O note is refused. User programs live in the kernel image.
- PL011 baud rate isn't set (needs the clock from the DTB); fine on QEMU.
- Device interrupts (SPIs) all go to CPU 0; no balancing.
- One global run queue and lock; no tickless idle (idle CPUs tick at
  100 Hz); at most 8 CPUs; a thread that is never joined keeps its stack.
- DTB and kernel must be in RAM 1-2 GiB at boot (boot tables).
- PAuth stays off (HCR_EL2.API/APK not set); turn on with -mbranch-protection later.
- fdt_find_compatible restarts from the top each call (fine at DTB sizes).
- fdt_reg ignores `ranges` and /memreserve/: needed in K2/K3.
