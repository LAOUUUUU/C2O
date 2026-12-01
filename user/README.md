# user/

Programs that run at EL0 on C2O: the shell (`sh`, the first program) and
the kernel's boot-test programs. They are freestanding static ELF64 files
built from our own sources by the root `Makefile` (into `build/user/`),
packed into `/bin` of the initial file system (`build/initfs.img`) and
started by path. They may use FP/SIMD.

## Files
| File | What |
|---|---|
| [user.ld](user.ld) | Linker script: programs at 0x400000, one page-aligned segment per permission (note R, text RX, rodata R, data+bss RW) plus a `PT_NOTE`. |
| [lib/crt0.S](lib/crt0.S) | Native entry: `main(argc, argv)` (x0, x1 from the kernel), then flush output and `exit` with its result. |
| [lib/note_c2o.S](lib/note_c2o.S) | The ELF note naming the native personality (`C2O`, type 1, `"c2o"`). Every native program links it. |
| [lib/c2o.h](lib/c2o.h), [lib/lib.c](lib/lib.c) | System call wrappers (`svc #0xC2`), `print`/`print_num` (whole lines, one write each), `fail`, `mem*`, `strcmp`, `arg_num` (argv[1] as a number), `pack_args`, `spawnv`, `execv`, `run_num`, and `P(literal)` for (pointer, length) paths. All 20 native calls have wrappers. |
| [lib/tcrt0.S](lib/tcrt0.S), [lib/note_test.S](lib/note_test.S) | Entry and note for the kernel's test personality. |
| [sh.c](sh.c) | The shell and init: prompt, words and quotes, builtins `cd pwd ls cat echo (> >>) mkdir rm exec exit help`, programs from `/bin` or by path; waits for any child so orphans are reaped as they end. |
| [hello.c](hello.c) | Prints its pid, exits with its argument. |
| [syscalls.c](syscalls.c) | The K5 calls with good and bad arguments; spawns by path with arguments, waits for one child or any (`C2O_WNOHANG`); leaves an orphan. |
| [gate.c](gate.c) | Uses another ABI's `svc` immediate (0x80, 0, 0x7E): must be killed. |
| [fault.c](fault.c) | Twelve faults chosen by its argument (including counter and timer access): must be killed each time. |
| [badptr.c](badptr.c) | Bad pointers to every call that takes one (write, read, spawn, exec, wait, open, stat, fstat, readdir, mkdir, unlink, chdir, getcwd): must get `C2O_EFAULT`, and nothing is used up. |
| [fp.c](fp.c), [fp_asm.S](fp_asm.S) | Checks FP/SIMD state is zero at start, then holds a pattern in v0-v31, FPCR, FPSR and TPIDR_EL0 across yields and preemption, and checks its memory wasn't touched by the other fp processes. |
| [spin.c](spin.c) | Busy for a number of milliseconds (with `clock_ms` calls). |
| [hog.c](hog.c) | Busy with no system calls at all (only the timer can preempt it). |
| [regs.c](regs.c), [regs_asm.S](regs_asm.S) | Holds known values in x1-x30, sp and NZCV across system calls and preemption. |
| [tpers.c](tpers.c) | Speaks the test personality (`svc #0x7E`, number in x16). |
| [fstest.c](fstest.c) | Every file call with good and bad arguments in `/tmp/fstest`: relative paths, errors, EMFILE, a 200 KB file, holes, truncate, append, unlink while open, readdir order, the console through `open`, children with a relative path, inherited cwd and fd 0-2 only. |
| [exectest.c](exectest.c) | exec into another program, failed execs that change nothing, exec into the test personality, the pid kept across exec. |
| [args.c](args.c) | Checks its own argv (strings, empty ones, the 32-string limit, alignment) and, by mode, its pid, working directory and inherited fds. |
| [ttytest.c](ttytest.c) | Reads typed lines from fd 0 and checks the line discipline's results (edits, Ctrl-D, a first read that blocks). |
| [orphan.c](orphan.c) | Leaves three running children behind (`orphan 1`), or acts as a stand-in init that must reap them (`orphan 0`). |
| [sleep.c](sleep.c) | `sleep MS`. |
