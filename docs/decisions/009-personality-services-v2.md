# 009: Personality services v2 (exec and personality hooks, module API 2)

**Date:** 2026-12-01 · **Status:** accepted (K8 part a; the Mac and Windows
plans that ask for it are approved)

Research: [research/k8-personality-services/RESEARCH.md](../../research/k8-personality-services/RESEARCH.md).
Module page: [docs/modules/exec.md](../modules/exec.md).

## Decision
- **One versioned service table for pack modules.** The kernel exports one
  more function, `c2o_services(version)`, returning a `const struct
  c2o_services *` (or 0 for a version it doesn't serve). The table starts
  with `version` and `size` and only grows at its end within a version.
  Modules call through its pointers. The K7 loose exports stay.
- **Module API 2.** `struct exec_image`, `struct binfmt` and `struct
  personality` changed shape, so `MODULE_API_VERSION` is 2 (decision 006's
  rule: a changed entry means a new version). Packs carry `--api 2`.
- **Images (binfmt v2):** up to 64 segments; `IMG_RELOC` images may be
  placed at a slide (`align`, a requested `slide`); `SEG_RESERVE` segments
  are guard regions nobody may ever map (Mach-O `__PAGEZERO`, may start at
  0, not counted against `USER_IMAGE_MAX`); per-segment `maxflags` for later
  mprotect; `stack_size`/`stack_commit`. A format may add `fixup(x, file,
  len, img, slide)`, run right after mapping, before anything can execute.
  **The kernel re-checks every image** (`exec_image_check`), whatever
  module's loader produced it.
- **ELF static PIE:** `ET_DYN` with only `R_AARCH64_RELATIVE`, no
  `PT_INTERP`, no `DT_NEEDED`, PLT or RELR; every relocation is checked at
  load (inside a segment, 8-aligned); ELF's fixup applies them.
- **Personality hooks** (`struct pers_ops`, versioned, optional):
  `exec_setup` (after the main image; may map pages, reservations, an
  interpreter image through any registered format, set private data, the
  entry and the stack size), `build_stack` (the stack contents and x0-x30,
  sp; absent = the native layout), `thread_start`/`thread_exit`, and
  `exit(p, data, why)` called exactly once per private data with
  `PERS_EXIT_PROCESS`, `PERS_EXIT_EXEC` or `PERS_EXIT_ABORT`.
- **Return convention:** `PERS_RET_NATIVE` (x0 = result) or
  `PERS_RET_CARRY` (C clear + x0, or C set + `map_error(err)`), applied by
  `svc_result`. **After every dispatch the kernel restores every SPSR bit
  except NZCV**, so no personality can return to EL1, mask interrupts,
  single-step or change PAN; exec builds a fresh SPSR (0).
- **W^X stays in one place:** every user mapping goes through `uvm.c`,
  which refuses W+X (`pt_map` refuses it again). Hooks and fixups never get
  a writable alias of user code: they write with `exec_write` into a space
  nothing runs in yet; then every executable page is cleaned to the point
  of unification through the kernel's alias and the instruction caches are
  invalidated on every CPU (`IC IALLUIS`) before the space is committed.
- **TPIDRRO_EL0:** 0 for native programs (as before); the CPU number at
  every switch-in for a personality with `PERS_TPIDRRO_CPU` (Windows); else
  the process's own value (`proc_set_tpidrro`, Darwin), zeroed by exec.
- **Environment and start-up block:** native calls 23 `spawnx` and 24
  `execx` take `struct c2o_spawnx`: path, args and env (spawn format, 64 KiB
  and 4,096 strings each), and an opaque start-up block (64 KiB) only the
  new program's personality reads. Native programs start with x0 = argc,
  x1 = argv, **x2 = envp** (right after argv's NULL). The old spawn/exec keep
  their limits and pass an empty environment.
- **32-bit exit values:** a process ends with a value; its status stays
  `value & 0xff` (or the negative kill status, the value then the same
  number), so native `wait` and the shell see what they saw before.
  `C2O_STATUS_BADSYS` (-130) is the status personalities kill with for an
  unknown call.
- **User address space:** each process has a region list (`struct uvm`:
  committed, reserved, guard). Exec places relocatable images top-down
  below `USER_IMAGE_TOP` (under 2^47); stacks get their committed part, a
  reserved rest and a 64 KiB guard. Part b adds mmap and demand paging on
  the same list.

## Why
- One table instead of dozens of loose exports: the export list stays
  small and each module states one version it needs (the Mac plan's
  recommendation 9).
- Hooks on the personality, not on the format: the interpreter (dyld,
  ntdll) and the start-up layout are the ABI's business, while relocation
  is the image format's (PE DIR64, ELF RELATIVE).
- Re-checking images in the kernel and restoring SPSR after dispatch keep
  the kernel's invariants independent of module code quality.
- Static PIE gives the slide and fixup paths an in-tree test vehicle and
  is the first step to randomised layouts once a CSPRNG exists.

## Rejected
- A field in `exec_image` naming the interpreter (the Windows request's
  first idea): the personality decides which interpreter (the Mac plan maps
  our own dyld whatever the file names), so it loads it in `exec_setup`.
- A writable alias of code pages for fixups: it would put W^X in two
  places.
- Keeping API 1 by appending fields: `exec_image` had to grow its segment
  array, which moves every later field.

## Consequences
- Packs must be rebuilt for API 2 (only our own test modules existed).
- Part a still reads the whole program file into one kmalloc block (4 MiB)
  and commits every page at exec; part b lifts both.
