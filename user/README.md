# user/

Programs that run at EL0 on C2O, for the kernel's boot tests. They are
freestanding static ELF64 files built from our own sources by the root
`Makefile` (into `build/user/`) and embedded in the kernel image by
`kernel/core/user_blobs.S` until K6 brings a RAM disk. They may use
FP/SIMD.

## Files
| File | What |
|---|---|
| [user.ld](user.ld) | Linker script: programs at 0x400000, one page-aligned segment per permission (note R, text RX, rodata R, data+bss RW) plus a `PT_NOTE`. |
| [lib/crt0.S](lib/crt0.S) | Native entry: `main(arg)`, then flush output and `exit` with its result. |
| [lib/note_c2o.S](lib/note_c2o.S) | The ELF note naming the native personality (`C2O`, type 1, `"c2o"`). Every native program links it. |
| [lib/c2o.h](lib/c2o.h), [lib/lib.c](lib/lib.c) | System call wrappers (`svc #0xC2`), `print`/`print_num` (whole lines, one write each), `fail`, `mem*`. |
| [lib/tcrt0.S](lib/tcrt0.S), [lib/note_test.S](lib/note_test.S) | Entry and note for the kernel's test personality. |
| [hello.c](hello.c) | Prints its pid, exits with its argument. |
| [syscalls.c](syscalls.c) | Every native call with good and bad arguments; spawns and waits for children; leaves an orphan. |
| [gate.c](gate.c) | Uses another ABI's `svc` immediate (0x80, 0, 0x7E): must be killed. |
| [fault.c](fault.c) | Twelve faults chosen by its argument (including counter and timer access): must be killed each time. |
| [badptr.c](badptr.c) | Bad pointers to `write`, `spawn`, `wait`: must get `C2O_EFAULT`. |
| [fp.c](fp.c), [fp_asm.S](fp_asm.S) | Checks FP/SIMD state is zero at start, then holds a pattern in v0-v31, FPCR, FPSR and TPIDR_EL0 across yields and preemption, and checks its memory wasn't touched by the other fp processes. |
| [spin.c](spin.c) | Busy for a number of milliseconds (with `clock_ms` calls). |
| [hog.c](hog.c) | Busy with no system calls at all (only the timer can preempt it). |
| [regs.c](regs.c), [regs_asm.S](regs_asm.S) | Holds known values in x1-x30, sp and NZCV across system calls and preemption. |
| [tpers.c](tpers.c) | Speaks the test personality (`svc #0x7E`, number in x16). |
