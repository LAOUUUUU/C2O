# Exec and personality services v2 (K8)

How a program file becomes a running address space, and the hooks pack
modules (Mac, Windows) use to take part. Decision
[009](../decisions/009-personality-services-v2.md); design note
[research/k8-personality-services](../../research/k8-personality-services/RESEARCH.md).

## Files
| File | What |
|---|---|
| `kernel/include/binfmt.h`, `kernel/core/binfmt.c` | `struct exec_image` (64 segments, `IMG_RELOC`, `SEG_RESERVE`, stack sizes), `struct binfmt` with `fixup`, `exec_image_check` (the kernel's own rules for every image) |
| `kernel/include/personality.h`, `kernel/core/personality.c` | `struct pers_ops`: exec, stack, thread and exit hooks, return convention, TPIDRRO policy; registration refuses ops of another version |
| `kernel/include/exec.h`, `kernel/core/exec.c`, `kernel/core/xbuild.h` | the build: `struct exec_ctx` and the `exec_*` services (`exec_map`, `exec_reserve`, `exec_write`, `exec_read`, `exec_push`, `exec_load_image`) |
| `kernel/include/uvm.h`, `kernel/mm/uvm.c` | a process's address space: page tables plus the region list (anon, reserved, guard); the one place user W^X is checked |
| `kernel/include/services.h`, `kernel/core/services.c` | the versioned service table modules get from `c2o_services()` |
| `kernel/core/process.c` | commits a build (spawn, exec), exit values, exit/thread hooks, TPIDRRO_EL0 at every switch |
| `kernel/core/syscall.c` | SPSR restored after every dispatch except NZCV, `svc_native`, `svc_result`, `spawnx`/`execx` (calls 23, 24) |
| `kernel/core/elf.c` | static PIE (`ET_DYN`, `R_AARCH64_RELATIVE` only) and its fixup |

## The build, step by step (`exec_build`)
1. Check args/env (64 KiB, 4,096 strings each) and the start-up block (64 KiB).
2. Read the file (whole, into the view window, up to 256 MiB), find its format
   (held for the load and fixup), load it, find its personality (held for
   the process's life).
3. New `struct uvm`. Place the main image: slide 0 for a fixed image;
   for `IMG_RELOC`, the slide it asked for if valid and free, else the
   highest free `align`-aligned place under `USER_IMAGE_TOP`.
   `exec_image_check` at that slide and a free range for every segment are
   both required.
4. Map: fresh zeroed pages per segment with the file's bytes;
   reservations as guard regions. Run the format's `fixup`.
5. `x->entry = entry + slide`; default stack size (the image's, else
   64 KiB, more if the native argument block needs it).
6. `pers_ops.exec_setup` (may map pages, reserve ranges, load an
   interpreter with `exec_load_image`, set `pers_data`, `entry`, stack size).
7. Map the stack under `USER_STACK_TOP`: the committed top, the reserved
   rest, a 64 KiB guard under it.
8. `pers_ops.build_stack`, or the native layout: strings at the top
   (arguments, then environment), `argv[]` and `envp[]` under them; x0 =
   argc, x1 = argv, x2 = envp, sp = argv.
9. The start address must be in an executable page. Every executable page
   is cleaned to the point of unification through the kernel's alias, then
   `IC IALLUIS` on every CPU.

On any failure the space is destroyed and the personality's `exit` hook
gets the data `exec_setup` made, with `PERS_EXIT_ABORT`. Spawn then gives
the slot back; exec leaves the old program running.

Commit: spawn moves the space, personality, data and first registers into
the new process and starts its thread (`thread_start` runs on its first
entry to EL0). Exec switches TTBR0 (same ASID, `TLBI ASIDE1IS`), resets
FP/SIMD, TPIDR_EL0 and TPIDRRO_EL0, frees the old space, calls the old
personality's `exit(p, old_data, PERS_EXIT_EXEC)`, builds the frame from the
new registers and calls `thread_start`; the dispatcher writes no result
over them.

## System calls
- **Gate** as in K5. **SPSR rule:** `syscall_entry` keeps the SPSR's
  non-NZCV bits from entry and puts them back after `dispatch`; only the
  flags may change (Darwin's carry). After an exec the SPSR is 0.
- `svc_native(f, nr)` runs a native call without writing x0;
  `svc_result(f, r)` writes it in the caller's convention.
- `spawnx(const struct c2o_spawnx *)` / `execx(...)`: path, args, env,
  start-up block, flags 0. Errors: `C2O_EFAULT`, `C2O_EINVAL` (flags, a
  block without its final NUL), `C2O_E2BIG`, and spawn's own.

## Exit values
`process_exit_value(v)`: status `v & 0xff`, value `v`. Native `exit(code)`
keeps all 32 bits of x0 as the value. Kills (`process_kill`) give the
negative status as both. `process_wait_full` returns both; `wait` only the
status. `C2O_STATUS_BADSYS` (-130): unknown call in a personality.

## Tests
- Host: `test_elf` (static PIE: accepted and refused tables, RELATIVE
  writes checked against expected values, `exec_image_check` on every
  rule, `pers_ops` registration rules, 64 segments; a 300,000-input fuzz
  with fixed, PIE and real programs where every accepted image must also
  pass `exec_image_check` and every relocation must land in a segment),
  `test_uvm` (regions against a brute-force model, W^X, out-of-memory
  unwinding, copies, the region cap).
- Boot: `user-env`, `user-pie`, `k8-hooks`, `k8-all` (1 CPU, EL2, `-cpu
  max`). `k8-hooks` loads `tests/boot/packs/k8test_mod.c`, a module that
  only talks to the kernel through the service table: an interpreter
  (`user/k8interp.S`, a PIE) mapped at a hint that starts the program
  (`user/k8main.c`, a PIE), a page holding the start-up block, a guard
  range, a 256 KiB stack with 64 KiB committed, its own stack layout and
  registers, x18 from `thread_start` (which also tries to set a bad SPSR),
  carry-flag errors, TPIDRRO = CPU, a per-process counter in its private
  data, a dispatcher that sets forbidden SPSR bits, exit hooks for exit,
  exec, faults and a failing `exec_setup`, the 32-bit value
  `0xC0000005`, and the module refusing to unload while a program uses it.

## Limits and debt (part b)
- Part b lifted both limits: files are read into a 512 MiB view window (up
  to 256 MiB) and pages are committed on first touch; see
  [user-vm.md](user-vm.md).
- Placement: K10 gives every address space a random top (2^16 steps of
  64 KiB under the image area's top); moved images, unhinted `exec_map`s and
  `mmap`s go below it first ([vfs-time-random.md](vfs-time-random.md)).
- K9: `thread_start`/`thread_exit` run for every thread; exec with
  threads first ends the others ([threads.md](threads.md)).
