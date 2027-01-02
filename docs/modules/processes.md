# Processes, system calls, personalities, binary formats (K5)

See [decision 004](../decisions/004-processes-personalities-binfmt.md) for
the why.

## Files
| File | What |
|---|---|
| `kernel/include/c2o_abi.h` | The native ABI shared with user programs: `svc #0xC2`, call numbers, errors, exit statuses for killed processes, the ELF note type, the user address layout. |
| `kernel/core/process.c`, `process.h` | Process slots (64), pids, ASIDs, `process_spawn` / `process_wait` / `process_exit` / `process_reap_kernel_children`, mapping an `exec_image`, the stack, I-cache sync, `proc_switch` (FP/SIMD, TPIDR_EL0, TTBR0 at each switch), `user_fault` reports. |
| `kernel/core/syscall.c` | `syscall_entry` (gate check, then the personality's `dispatch` with IRQs on), the native table and the test personality. |
| `kernel/core/elf.c`, `elf.h` | ELF64 static AArch64 parser and the `elf_binfmt` entry. |
| `kernel/core/binfmt.c`, `binfmt.h` | The binary format registry and `struct exec_image`. |
| `kernel/core/personality.c`, `personality.h` | The personality registry. |
| `kernel/mm/uaccess.c`, `uaccess.h` | `uaccess_check`, `copy_from_user`, `copy_to_user`. |
| `kernel/arch/arm64/fpsimd.S` | `fpsimd_save` / `fpsimd_load`. |
| `kernel/arch/arm64/vectors.S` | `trap_return` and `user_return` (first entry to EL0). |
| `kernel/core/ktest_user.c` | Boot tests (`c2o.test=user-...`). |
| `user/` | The programs (files in `/bin` since K6, [files.md](files.md)), their tiny library and linker script. |

## Native system calls (`svc #0xC2`, number in x8)
These are K5's calls. K6 changed `write`, `spawn` and `wait`
([files.md](files.md)); `kernel/include/c2o_abi.h` has today's whole list.

| # | Call | Result |
|---|---|---|
| 0 | `exit(code)` | never returns; the parent sees `code & 0xff` |
| 1 | `write(fd, buf, len)` | fd 1 and 2 = console; up to 4096 bytes per call; bytes written, `EBADF`, `EFAULT` |
| 2 | `yield()` | 0 |
| 3 | `sleep_ms(ms)` | 0; `EINVAL` over an hour |
| 4 | `getpid()` | pid |
| 5 | `spawn(name, len, arg)` | child pid (arg arrives in its x0); `ENOENT`, `EINVAL`, `EFAULT`, `ENOEXEC`, `ENOMEM` |
| 6 | `wait(pid, status_ptr or 0)` | pid; `ECHILD` (not a child, or already waited), `EFAULT` (checked before waiting) |
| 7 | `clock_ms()` | milliseconds since boot |
Unknown numbers return `C2O_ENOSYS`.

## Boot setup for EL0
`start.S` sets on every CPU: `CPACR_EL1.FPEN = 11` (FP/SIMD for EL0),
`CNTKCTL_EL1 = 0` (no counter or timer access from EL0) and, when a PMU
exists, `PMUSERENR_EL0 = 0`. With FEAT_PAN, `SCTLR_EL1.SPAN = 0` and
`PSTATE.PAN = 1`: the kernel can only reach user memory through
`uaccess.c` (the linear map); a direct load faults and the report says
so. Pointer authentication: EL0 runs with its own APIA key, swapped in
`vectors.S` on every entry and return (see [hardening.md](hardening.md)).

## How a program starts
1. `process_spawn` finds the program, asks `binfmt_find` (first 256 bytes)
   which format it is, and that format's `load` fills an `exec_image`.
2. The personality named by the image must be registered.
3. A slot, pid and ASID; new TTBR0 tables; each segment page by page
   (fresh zeroed pages, file bytes copied through the linear map, `PT_U`
   plus R/W/X from the segment); executable pages are cleaned to the PoU;
   then the stack; then one `IC IALLUIS` for the whole program.
4. `thread_create_proc` makes the thread with `t->proc` set, so its first
   switch-in loads TTBR0 (ASID), FP state and TPIDR_EL0. It runs
   `user_start`, which writes the first EL0 frame (pc = entry, sp
   below the arguments under `USER_STACK_TOP`, x0 = argc and x1 = argv since
   K6, SPSR = EL0t) and jumps to `trap_return`.

## Traps from EL0 (`trap.c`)
IRQ → `irq_handle`; SVC → `syscall_entry`; anything else → `user_fault`
(report and kill). Each path ends with `sched_irq_exit`, so a switch that
came due happens before the eret, and a loop that never makes a system call
is still preempted by the timer.

## Tests
- Host: `test_elf` (good image, probe, every load error, notes, the binfmt
  and personality registries, the real `hello.elf`, and 300,000 mutated
  inputs under ASan/UBSan with every accepted image checked against the
  rules the process code relies on), `test_uaccess` (permissions, holes,
  kernel half, wrap, copies across pages, nothing copied on failure),
  `test_pgtable` (user descriptors by hand, `pt_free`).
- Boot (`c2o.test=`): `user-hello`, `user-syscalls` (every call, good and
  bad), `user-gate` (svc #0x80, #0, #0x7E from a native program, a
  bystander keeps running), `user-fault` (10 kinds: null read, text write,
  run the stack, read and run kernel addresses, rodata write, UDF, BRK,
  privileged MSR, stack overflow into the guard, counter read, timer write), `user-badptr`, `user-fp`
  (3 processes, 4 CPUs and 1 CPU: v0-v31, FPCR, FPSR, TPIDR_EL0),
  `user-two` (two processes seen running on two CPUs at once),
  `user-pers` (both personalities side by side, each gate kills the
  other's program), `user-repeat` (30 processes in a row),
  `user-preempt` (1 CPU: a process with no system calls is preempted),
  `user-regs` (x1-x30, sp and NZCV kept across system calls and
  preemption at EL0), `user-limit` (64 processes, then `ENOMEM`), and in
  `user-fp` also FP state zero at start and each process's memory its own;
  `user-fault` also kills reads of the counter and writes to the timer,
  `user-all` from EL2 and on `-cpu max`. Each checks every page comes back.
- Mutation checks: 36, 34 caught (see `docs/state.md`). The I-cache sync
  can only be checked under HVF (`c2o.test=user-all` several times): TCG
  keeps caches coherent.

## RAM cost
Per process: its pages (hello: 3 pages of program + 16 stack pages + 4-5
table pages ≈ 96 KiB), a 16 KiB kernel stack, 528 bytes of FP state in its
slot. The slot table is 64 × ~700 bytes in .bss.

## K9
Processes have several threads since K9: per-thread state, exit, exec and
kills with threads, signals and user exceptions are in
[threads.md](threads.md). `user_fault` now first offers the fault to the
personality's `fault` hook and to a caught signal; only unhandled faults
are reported and killed as above.
