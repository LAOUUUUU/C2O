# 004: User processes, personalities and binary formats

**Date:** 2026-12-01 · **Status:** accepted (K5)

## Decision
- **One thread per process for now.** A process owns its own TTBR0 tables
  (the low half), tagged with an 8-bit **ASID** (`TCR_EL1.AS = 0`, `A1 = 0`);
  the kernel half (TTBR1) is shared. User pages are not global (`nG`), so a
  switch between processes is a TTBR0 write with no TLB flush. When a
  process is freed, `TLBI ASIDE1IS` drops its entries on every CPU before its
  ASID and pages are reused. A kernel thread turns TTBR0 walks off
  (`TCR_EL1.EPD0`), so nothing walks a dead process's tables.
- **User pages:** EL0 access (`AP[1]`), never kernel-executable (`PXN`),
  EL0-executable only for text (`UXN` clear). W^X holds in user space too:
  the loader refuses a W+X segment, `pt_map` refuses W+X for any page.
- **Layout:** programs below `USER_IMAGE_TOP` and at or above `USER_MIN`
  (64 KiB, a null guard); a 64 KiB RW, never-executable stack under
  `USER_STACK_TOP`, nothing mapped below it (the guard).
- **Entering EL0:** a process's thread keeps the top 288 bytes of its
  kernel stack for its EL0 trap frame; it fills a first frame there and
  jumps into the vectors' return path. Every later exception from EL0 lands
  on the same spot.
- **Binary formats** go through a registry: `struct binfmt { name;
  probe(head, len); load(file, len, exec_image) }`. A probe sees at most 256
  bytes; formats are tried in order. A loader produces a format-neutral
  `exec_image` (entry, up to 8 segments, personality name) and the process
  code maps it. ELF64 static AArch64 executables (`ET_EXEC`) are built in;
  Mach-O and PE join later from Hub packs.
- **Personalities:** `struct personality { name; svc_imm; nr_reg;
  dispatch(frame) }` on every process, picked by the loader at exec. ELF
  programs name theirs in a note (owner `C2O`, type 1, e.g. `"c2o"`). An ELF
  without that note is refused for now; a future Linux pack can claim plain
  ELF files. The SVC handler compares the immediate (ESR_EL1 ISS[15:0])
  with the personality's gate and **kills the process on a mismatch**.
  - Native: `svc #0xC2`, number in x8, arguments x0-x5, result in x0
    (negative = error), calls in `kernel/include/c2o_abi.h`.
  - Test: `svc #0x7E`, number in x16, its own numbering. It exists to prove
    two tables live side by side and that each gate kills the other's
    programs.
- **User pointers** are checked page by page against the process's own
  tables (mapped, user, writable for writes, below `USER_TOP`) and copied
  through the kernel's linear map, never dereferenced as user addresses. A
  bad pointer makes the call return `C2O_EFAULT`; the kernel never faults on
  it.
- **FP/SIMD:** `CPACR_EL1.FPEN = 11` on every CPU; the kernel stays
  `-mgeneral-regs-only`, so q0-q31, FPCR and FPSR only change hands at a
  thread switch, where they are saved and loaded eagerly for user threads
  (with `TPIDR_EL0`). 528 bytes per process.
- **EL0 gets no timer, counter or PMU access:** `CNTKCTL_EL1 = 0` and (with
  a PMU) `PMUSERENR_EL0 = 0` on every CPU at boot, since both reset to
  UNKNOWN values and the kernel's tick is the virtual timer a program could
  otherwise stop. Time comes from `clock_ms`.
- **Exit codes** are 0-255 (`code & 0xff`); the kill statuses are negative,
  so a program can't pass itself off as killed.
- **Programs are capped at 256 MiB of segments** (`USER_IMAGE_MAX`), so a
  hostile ELF can't make the loader take all RAM.
- **Faults in EL0** (aborts, undefined or privileged instructions, BRK,
  alignment, SError/FIQ while in EL0) print one `c2o: process N 'name'
  killed: ...` line and end that process with status -128 (-129 for a
  wrong gate). The kernel never panics for them.
- **New code reaches instruction fetch** with `DC CVAU` per line of every
  executable page, then `DSB ISH; IC IALLUIS; DSB ISH; ISB` (the MacxOS HVF
  lesson).
- **Lifetimes:** `wait` joins the child's thread and frees the process. A
  slot can be waited for only once its spawner has marked it `spawned`, so
  a child that ends at once can't be reaped under its spawner.
  When a process ends, the kernel adopts its children; kernel code reaps
  them with `process_reap_kernel_children`.
- **Programs are embedded** in the kernel image (`.incbin`) until K6 brings
  a RAM disk.

## Why
- ASIDs make process switches cheap and are what every later milestone
  needs; 255 of them cover `PROC_MAX` (64) with no recycling.
- The registry and the personality table are the hooks the Hub packs (K7)
  plug Mach-O/PE loaders and the Darwin/NT/Linux ABIs into. Choosing the
  personality once, at exec, from the binary, is what FreeBSD (`sysentvec`),
  Linux (`personality(2)`) and WSL1 (pico providers) do.
- Returning `EFAULT` for bad pointers (not killing) matches what programs
  of every other ABI expect, and the copy-through-the-linear-map design
  means the kernel can't fault on them.
- Eager FP switching is simpler than lazy trapping and costs ~1 KiB of
  copies per switch; lazy switching can come later if it shows up.

## Limits
- One thread per process; no `fork`, no `exec` over a running process, no
  signals, no kill from outside, no file descriptors beyond the console.
- Nothing reaps a process whose parent (or the kernel) never waits, and
  there's no per-process child limit: the 64 slots can fill up (K6's init
  should reap). WFI/WFE at EL0 trap (`nTWI`/`nTWE` = 0) and kill the
  program. An SError or FIQ taken from EL0 is blamed on that process.
- PAN is off: the kernel could touch user memory directly by mistake
  (nothing does; all access goes through `uaccess.c`).
- `binfmt` and `personality` registries have no lock (registration happens
  at boot; K7 modules will add one).
