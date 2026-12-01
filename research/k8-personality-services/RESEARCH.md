# Research: K8, personality services v2 and the user VM

**Date:** 2026-12-01 · **Status:** design pass (the Mac and Windows plans that
ask for this are approved; this note fixes the shape, it is not an approval
gate) · **Author:** session `k8`

## Question
Both foreign tracks need the same kernel hooks before their first real
programs run: the Mac plan's K-a, K-b, K-g (section 9, M1/M2) and the
Windows plan's KP1 and KP5 (W1). What single, versioned interface gives
them those hooks, without changing how native programs behave, and with
W^X still enforced in one place?

## Context (read 2026-12-01, dev 8f5725c)
- `struct binfmt { name; probe; load(file, len, exec_image) }` and
  `struct personality { name; svc_imm; nr_reg; dispatch }` (decision 004).
  `exec_image` holds an entry, at most 8 segments and a personality name.
  The process code reads the whole file into one kmalloc block (4 MiB),
  copies each segment into fresh pages, maps a fixed 64 KiB stack, puts
  argv on it and starts with x0 = argc, x1 = argv.
- Modules (K7, decision 006) link against an export table of functions only
  (they run in the module window, out of ADRP range of kernel data).
  `MODULE_API_VERSION` 1; within a version the table only grows.
- The kernel writes user memory through its linear map, never through the
  user address, so a page's EL0 permissions don't limit what the kernel
  can write while it builds an address space.
- `proc_switch` writes `TPIDRRO_EL0 = 0` at every switch. The saved SPSR is
  in the trap frame; a dispatcher can write any bit of it today.
- Arm facts used below (D-cache clean to PoU through the kernel alias, then
  `IC IALLUIS`; NZCV in SPSR[31:28]; `TLBI VALE1IS` with the ASID in
  bits 63:48 for a permission change on a live page; `TPIDRRO_EL0`
  read-only at EL0) are checked in [EXTERNAL-arm.md](EXTERNAL-arm.md).

## Findings: what each track asks for, and where it lands
| Ask | Mac | Win | Lands as |
|---|---|---|---|
| exec_setup: map extra pages, set first registers | K-b | KP5 | `pers_ops.exec_setup` + `exec_map` / `exec_write` services |
| post-map fixup (relocate before final protections) | dyld does its own | KP5 (PE DIR64) | `binfmt.fixup`, writes through `exec_write`; caches synced after every fixup |
| more than 8 segments | 5-6 | PE sections | `EXEC_MAX_SEGS` 64, image allocated by the kernel |
| interpreter image with a slide | dyld | ntdll | `exec_load_image(x, path, hint)` service |
| per-personality stack builder | `apple[]` | NT params | `pers_ops.build_stack`; native builder is the default |
| personality-private data, exec/exit/thread hooks | port space | handle table, TEB | `pers_data` + `pers_ops.exit(p, data, why)`, `thread_start`, `thread_exit` |
| error/return convention | carry + positive errno | NTSTATUS in x0 | `pers_ops.ret` + `map_error`; `svc_result` applies it; SPSR outside NZCV restored after every dispatch |
| start-up block through spawn | `apple[]` extras | command line, env, handles | `spawnx`/`execx` (calls 23, 24): opaque blob ≤ 64 KiB, handed to `exec_setup` |
| envp | `main(argc, argv, envp, apple)` | env block | env strings in spawnx/execx; native programs get x2 = envp |
| 32-bit exit value | wait4 status | 0xC0000005, 1602 | `proc_exit_value(u32)`, `process_wait_full` |
| TPIDRRO_EL0 | TSD base, set by the platform call | CPU number | `PERS_TPIDRRO_CPU` flag, else a per-process value set by `proc_set_tpidrro` (0 for native) |
| reservations (`__PAGEZERO`) | M1/M2 | - | `SEG_RESERVE` segments become guard regions nobody may map |
| user VM (part b) | K-a | KP1 | region list (`uvm.c`), mmap/munmap/mprotect, 64 KiB reserve/commit |

## Recommendation (part a)
1. **One versioned service table.** Export one function,
   `c2o_services(version)`, returning a `const struct c2o_services *` (or 0
   for a version the kernel doesn't serve). The table starts with
   `version` and `size` and only grows within a version; modules call
   through its pointers (no veneers, no new loose exports per hook). The
   old loose exports stay.
2. **Module API 2.** `struct binfmt`, `struct exec_image` and
   `struct personality` change shape, so `MODULE_API_VERSION` goes 1 → 2
   (decision 006's rule). Packs say `--api 2`. Nothing outside this repo
   was built against API 1 except our own test module.
3. **binfmt v2:** `load(file, len, img)` unchanged in signature (part b keeps
   it: the file arrives in a kernel window of its own pages, not a heap
   block), plus an optional `fixup(x, file, len, img, slide)`. The image
   gains `flags` (`IMG_RELOC`: may be moved), `align` (slide step), a
   requested `slide`, `stack_size`/`stack_commit` (0 = the personality's
   default), segments with `maxflags` (kept for mprotect in part b) and
   `SEG_RESERVE` (nothing mapped, nothing ever mappable). The kernel
   re-checks every image a loader returns (`exec_image_check`): no W+X, in
   range, no shared pages, no wrap, size cap, so a module's loader can't
   weaken the rules.
4. **ELF gains static PIE** (`ET_DYN`, only `R_AARCH64_RELATIVE`, no
   `PT_INTERP`, no `DT_NEEDED`): its `fixup` applies the relocations. This
   is the in-tree test vehicle for slides, fixups and interpreters, and the
   first step to address-space randomisation once a CSPRNG exists (K-g).
5. **The exec context.** `struct exec_ctx` is what hooks see: the image,
   slide, entry, path, args/env (spawn format), the start-up blob, stack
   size/commit, the first registers (`reg[31]`, `sp`), `pers_data`, the
   process being built and the caller. Order:
   read file → load → check → map main image (slide) → `fixup` →
   `exec_setup` → map stack → `build_stack` (or native) → entry must lie in
   executable memory → D-cache clean of every executable page, one
   `IC IALLUIS` → commit (spawn: the new process; exec: swap tables, the
   old personality's `exit(p, old_data, PERS_EXIT_EXEC)`).
   A failed build calls `exit(p, data, PERS_EXIT_ABORT)` on what setup made.
6. **W^X in one place:** every user mapping goes through `uvm_map`
   (refuses W+X, and `pt_map` refuses it again underneath). Hooks never get
   a writable alias of a code page; they write through `exec_write`, which
   works only while the space is being built, before anything runs.
7. **Return convention:** `pers_ops.ret` = native (x0 = result, negative =
   error) or carry (C clear + x0 on success; C set + `map_error(err)` on
   failure). `svc_result(f, r)` applies the caller's convention;
   `svc_native(f, nr)` runs a native call and returns its result. After
   every dispatch `syscall_entry` puts back every SPSR bit except NZCV, so a
   personality can't return to EL1, unmask debug or change PAN.
8. **TPIDRRO_EL0:** native stays 0. A personality with `PERS_TPIDRRO_CPU`
   gets the CPU number written at every switch-in (Windows); otherwise the
   process's own value (Darwin's TSD base, set through `proc_set_tpidrro`),
   zeroed at exec. Per-thread once K9 adds threads.
9. **spawnx / execx** (calls 23, 24) take one struct: path, args, env,
   start-up blob. Limits: args and env 64 KiB and 4,096 strings each,
   blob 64 KiB (K-g: far beyond K6's 1 KiB/32). The old spawn/exec keep
   their limits and pass an empty environment. Native start registers:
   x0 = argc, x1 = argv, **x2 = envp** (new; NULL-terminated, right above
   argv's NULL), sp = argv as before.
10. **Exit values:** a process ends with a 32-bit value; its status stays
    `value & 0xff` (or the negative kill status), so `/bin/sh` and native
    `wait` see what they saw before. `process_wait_full` returns both.
11. **Region list now, VM calls in part b.** Part a adds `kernel/mm/uvm.c`:
    the page tables plus a sorted region list (committed, reserved, guard),
    used by exec for placement (top-down below `USER_IMAGE_TOP`, so below
    2^47), overlap checks and reservations. Part b adds mmap/munmap/
    mprotect, demand-zero, guard pages and file mappings on the same list.

## Recommendation (part b, sketch)
- `mmap(addr, len, prot, flags, fd, off)` (anonymous or private file),
  `munmap`, `mprotect`, plus reserve/commit/decommit at 64 KiB granularity
  for personalities (`uvm_reserve`/`uvm_commit`). Demand-zero: regions are
  committed lazily; a translation fault in a committed region maps a zero
  page (or the file's page) and returns to EL0; uaccess faults pages in the
  same way. Guard pages: a one-shot guard flag per region page (Windows
  `PAGE_GUARD`): the first touch clears it and reports to the personality
  (K9's exception hook; until then the process is killed).
- Protection changes: never W+X; RW→RX cleans the D-cache of the range and
  invalidates the I-cache (`IC IALLUIS`) before the page becomes
  executable; every change to a live page is followed by `TLBI VALE1IS`
  for each page under the process's ASID, so other CPUs drop stale entries
  (needed once K9 has threads; correct now).
- Exec reads the file in pages into a kernel window instead of one heap
  block, and segments whose file offset and address agree within a page
  take those pages directly; the 4 MiB limit goes.

## Test plan
- Host: `test_elf` (ET_DYN accepted/refused, RELATIVE fixups against a
  model, 300,000 mutated PIE files under ASan), `exec_image_check` on
  every refusal, `test_uvm` (region insert/split/find-free/overlap against a
  model).
- Boot: `user-pie` (native PIE at a slide with a pointer table),
  `user-env` (envp through spawnx/execx, big argument blocks, limits),
  `user-regs` unchanged, `k8-hooks` (a test module `k8test` with gate
  `svc #0x7C`/x16 loaded through the service table: an interpreter mapped
  with a slide that starts the main program, extra pages with the start-up
  blob, its own stack layout and registers, x18 set by `thread_start`,
  carry-flag errors, TPIDRRO = CPU, 32-bit exit value, exit hook on exit,
  exec and failed builds, unload refused while a process uses it), all with
  every page back; HVF runs on the M3.
- Mutation checks on a scratch copy; Sonnet (high) review.

## Risks & unknowns
- The k8test gate `svc #0x7C` is a request to the coordinator (registry).
- Personalities that set registers x0-x30 freely could start a program with
  any values; that is their right (they own the ABI). They can't touch
  SPSR, so EL0t and the interrupt masks always hold.
- Part a keeps reading the file whole (4 MiB); W1 images stay under it until
  part b, as the Windows plan already assumes.

## Next steps
Write `exec.h` / `services.h` first and post them for the M1/W1 sessions,
then TDD: host tests for ELF PIE and the region list, the exec rewrite,
the k8test module and boot cases.
