# user/

Programs that run at EL0 on C2O: the shell (`sh`, the first program), the
`c2o` command, the window server, the first programs that draw (`paint`,
`textdemo`), the libraries they use and the kernel's boot-test programs. They are freestanding static ELF64 files
built from our own sources by the root `Makefile` (into `build/user/`),
packed into `/bin` of the initial file system (`build/initfs.img`) and
started by path. They may use FP/SIMD. The position-independent programs (`pie`, `k8main`, `k8interp`) are built from `build/user/pie/` with `ld -pie`.

## Files
| File | What |
|---|---|
| [user.ld](user.ld) | Linker script: programs at 0x400000, one page-aligned segment per permission (note R, text RX, rodata R, data+bss RW) plus a `PT_NOTE`. |
| [lib/crt0.S](lib/crt0.S) | Native entry: `main(argc, argv)` (x0, x1 from the kernel), then flush output and `exit` with its result. |
| [lib/note_c2o.S](lib/note_c2o.S) | The ELF note naming the native personality (`C2O`, type 1, `"c2o"`). Every native program links it. |
| [lib/c2o.h](lib/c2o.h), [lib/lib.c](lib/lib.c) | (K8: `spawnx`/`execx` wrappers.) System call wrappers (`svc #0xC2`, or the gate in `C2O_USER_SVC`), `print`/`print_num` (whole lines, one write each), `fail`, `mem*`, `strcmp`, `arg_num` (argv[1] as a number), `pack_args`, `spawnv`, `execv`, `run_num`, and `P(literal)` for (pointer, length) paths. Every native call has a wrapper. |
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
| [envtest.c](envtest.c) | K8: environments through `spawnx`/`execx`, big argument blocks, the start-up block, x2 = envp, the 32-bit exit value (status stays the low 8 bits). |
| [pie.c](pie.c) | K8: a native static PIE; checks its own relocated pointer tables, prints where it runs; `pie exec` execs a fixed-address program. |
| [k8main.c](k8main.c), [k8crt0.S](k8crt0.S) | K8: the program the k8test module's personality starts (a PIE speaking `svc #0x7C`, carry-flag errors); modes basic, exec, badexec, fault, stack, sleep, unknown. `k8crt0.S` keeps the start registers for it to check. |
| [k8interp.S](k8interp.S), [lib/note_k8.S](lib/note_k8.S) | K8: the boot tests' stand-in interpreter (a PIE mapped at a slide, then jumps to the program); the ELF note naming the `k8test` personality. |
| [pktest.c](pktest.c), [lib/note_pktest.S](lib/note_pktest.S) | K7: speaks the `pktest` personality (`svc #0x7D`, native numbering), which exists only while the pktest test pack's module is loaded; the library is built again for that gate (`C2O_USER_SVC`). Optional sleep (or `exec`: becomes `/bin/hello 5`, giving the personality back), exits 7. |
| [pacuser.c](pacuser.c) | Hardening: signs a fixed pointer with `PACIA1716` (a hint: NOP without PAuth) before and after a system call and hands both to the kernel test in a `getpid` call marked in x2 (`c2o.test=pauth-cpus` checks EL0 has its own key). |
| [packcalls.c](packcalls.c) | K7: the pack system calls with bad pointers (unmapped, kernel, read-only), `max` 0 and over the limit, empty and long names, NUL inside a path, a file that isn't a pack. |
| [args.c](args.c) | Checks its own argv (strings, empty ones, the 32-string limit, alignment) and, by mode, its pid, working directory and inherited fds. |
| [ttytest.c](ttytest.c) | Reads typed lines from fd 0 and checks the line discipline's results (edits, Ctrl-D, a first read that blocks). |
| [orphan.c](orphan.c) | Leaves three running children behind (`orphan 1`), or acts as a stand-in init that must reap them (`orphan 0`). |
| [sleep.c](sleep.c) | `sleep MS`. |
| [vmtest.c](vmtest.c) | K8 part b: the user VM through the native calls: anonymous memory, holes, fixed/noreplace/hinted maps, RW to RX running new code, reserve/commit/decommit, guard pages, no access, file mappings with offsets and private writes, `read()` into absent pages, the stack guard, children that must be killed, 1 GiB mapped lazily. |
| [bigprog.c](bigprog.c) | K8 part b: a program padded to over 6 MiB; the test writes it to `/tmp` and execs it (exec beyond the old 4 MiB limit). |
| [lib/thr.S](lib/thr.S) | K9: `c2o_thread_entry` (a new thread runs `fn(arg)`, then `thread_exit`) and `c2o_sigrestorer` (a handler returns here: `sigreturn`). `lib/c2o.h` has the K9 wrappers, `thread_start` and `set_handler`. |
| [thrtest.c](thrtest.c) | K9: threads: create/join/detach, ids, per-thread TPIDR, d8 and x18 through yields, `clear_tid`, the 64-thread limit; modes where a side thread exits, faults or execs, the last thread's value, exec with threads, every thread blocked for good (killed from outside). |
| [futextest.c](futextest.c) | K9: futex waits: compare, sizes, timeouts, errors, a wake from another thread, a mutex and a condition variable over 8 threads with exact counts. |
| [sigtest.c](sigtest.c), [sig_asm.S](sig_asm.S) | K9: signals: handlers, masks, ignore, KILL rules, RESETHAND; FP and NZCV restored; forged contexts refused; fault, BRK, UDF and PC-alignment handlers; guard page signals; EINTR from every blocking call; tkill/kill reaching threads; TERM and SIGPIPE; stack overflow on the alternate stack (`overflow`), without one (`overflow-noalt`), a kernel pc from a handler (`badpc`). |
| [pipetest.c](pipetest.c) | K9: pipes, `dup2`, end of data, EPIPE, 4 writers whose records never mix, 1 MiB through a child's fd 0 and 1 (`spawnx` fd map; the child is `pipetest cat`). |
| [chantest.c](chantest.c) | K11b: channels: messages, refusals, limits, descriptors (copied and moved), the rules against cycles, credentials, shared memory through a message, 2,000 echoes with a child, a stress run. |
| [waittest.c](waittest.c) | K11b: `wait_many`: readiness of pipes, files, timers; deadlines; refusals; futex and child items; a 3,000-round ping-pong for lost wakeups; an fd closed during a wait. |
| [timertest.c](timertest.c) | K11b: timer descriptors: refusals, once (relative, absolute, past), periodic counts, a set waking a reader, the limit, closing while armed. |
| [shmtest.c](shmtest.c) | K11a: shared-memory objects: refusals, views, read-only fds, `vm_stats`, children seeing the parent's writes (fd map), read-only children killed on write, an object outliving its creator's hold; `shmtest stress`: 5 children x 4 threads mapping/writing/protecting/unmapping one object, one killed. |
| [paint.c](paint.c), [paint_core.c](paint_core.c), [paint_core.h](paint_core.h) | G5: `/bin/paint`, the first program that draws on the screen: `/dev/display0` + a pointer (+ a keyboard) in `/dev/input`, the mapped display buffer, c2o-gfx drawing (toolbar swatches, a round brush, a ring at the pointer), damage flushes, WAIT pacing, Esc ends; `-t N` (the boot cases' script), `-crash`, `-panic`. `paint_core.c` is pure and also builds on the host (the goldens). |
| [g5test.c](g5test.c) | G5: the device rules from user space: `calls` (devctl's checks, MAP + mmap + FLUSH, ESTALE, WAIT, input reads), `second` (a second opener refused: same process, a child, a dup), `kill` and `crash` (paint killed or faulting gives the screen back). |
| [textdemo.c](textdemo.c), [textdemo_core.c](textdemo_core.c), [textdemo_core.h](textdemo_core.h) | G7: `/bin/textdemo`, text on the screen with c2o-text: sizes and weights, JetBrains Mono, Greek, Cyrillic, accents, mixed directions with a selection and a caret, wrapping, ellipses, tabs; Esc ends. `-t` draws once for the boot case; two font paths may be given instead of `/share/fonts/...`. The fonts are only in an image built with `make FONT_DIR=<dir>` (the folder holding `inter/InterVariable.ttf` and `jetbrains/JetBrainsMono[wght].ttf`); without them it says which files it lacks. `textdemo_core.c` also builds on the host (the goldens). |
| [desk.c](desk.c) | G9: `desk [-i] PROGRAM...`: opens the screen, the keyboards and the pointers, starts the window server as a service user and the programs as an ordinary user without privileges, and ends with them ([docs/modules/window-server.md](../docs/modules/window-server.md)). |
| [winserver/](winserver/README.md) | G9: `/bin/winserver`, the window server. Started by `desk`. |
| [winhello.c](winhello.c), [winhello_core.c](winhello_core.c), [winhello_core.h](winhello_core.h) | G9: `desk winhello`: the smallest program with a window, a rectangle with the C2O mark. The picture is pure code, also drawn on the host for the golden. |
| [winbad.c](winbad.c) | G9.2: programs that misbehave towards the window server, and a good one beside them. Not in the normal image: `make build/g9test/c2o.img` has it. |
| [wintest.c](wintest.c), [wintest_core.c](wintest_core.c), [wintest_core.h](wintest_core.h) | G9: what the window server's boot cases run: `first`, `three` (windows over each other; the scene also runs on the host for the goldens), `input`, `mouse`, `type`, `try` (what two windows are told of the pointer and the keyboard), `pace [BUSY-THREADS]` and `full` (120 frames), `nopriv`, `hold` (from `desk`), and `ends` from the shell (every way the desktop can end). |
| [lib/heap.c](lib/heap.c), [lib/heap.h](lib/heap.h) | G9: a small heap over one block of memory, for programs that draw (paint, textdemo). |
| [k9stress.c](k9stress.c) | K9: children with 9 racing threads each (mmap/munmap, futex ping-pong, pipes, signals, thread churn, reads into memory another thread unmaps), killed at random moments. |
| [k9pers.c](k9pers.c), [k9pers_asm.S](k9pers_asm.S), [lib/note_k9.S](lib/note_k9.S) | K9: a program of the test module's `k9test` personality, which takes its exceptions and signals (`brk`, `access`, `signal`, `capture`, `threads`, `guard`, `illegal`, `badpc`). Built by `mk/k9.mk` in dev-key builds. |
| [k10test.c](k10test.c) | K10 from user space: long names and paths, many descriptors, links, rename, metadata, a case-insensitive mount and an overlay (`fs`), clocks (`time`), `getentropy` (`random`), random placement (`place`). |
| [lib/gfx/](lib/gfx/README.md) | G6: c2o-gfx, the freestanding CPU drawing library (paths, fills, strokes, clips, images, gradients, 16-bit linear light). Its tests run from `mk/gfx.mk`; G5's `/bin/paint` is the first program built with it. |
| [lib/auth/](lib/auth/README.md) | U0: c2o-auth, the freestanding library for passwords, the user database and the audit log. Its tests run from `mk/auth.mk`; no program uses it yet. |
| [lib/text/](lib/text/README.md) | G7: c2o-text, the freestanding text library: TrueType and variable fonts, shaping, line breaking, right-to-left text, paragraph layout, drawing. Its tests run from `mk/text.mk` and `mk/ucd.mk`. |
| [lib/win/](lib/win/README.md) | G8: c2o-win, the window protocol: its encoder and decoder and the program's side of a connection. Its tests run from `mk/win_proto.mk`. |
| [disktest.c](disktest.c) | Disk lane D1: `/dev/vd0` from a program: info, size, seek, round trips, whole blocks only, the end of the device, flush, a read-only disk (`disktest ro`). |
| [hosttest.c](hosttest.c) | Disk lane D7: the host's folder at `/host` from a program: reading what the Mac put there, writing, renaming, links, removes, modes, sizes, appends; `hosttest ro` for a read-only share. |
| [c2fstest.c](c2fstest.c) | Disk lane D4: a c2fs volume mounted read-only at `/data`: every file, the listing, a link, statx and statfs, every change `EROFS`; `c2fstest fold` for a folding volume. |
| [c2fsrw.c](c2fsrw.c) | Disk lane D5: a c2fs volume read-write at `/data`: files of many sizes, overwrite, append, truncate, a sparse file, rename rules, `link` (76), an open removed file, 400 names, `fsync` (72), `sync` (73); `again` (the next boot finds it), `dirty` and `replayed` (a power cut after a sync). |
| [permtest.c](permtest.c) | U1: users and permissions: starts itself as two people and checks that each is kept out of the other's files and programs, the system's files, packs, mounts, the raw disk and the screen (`c2o.test=permissions`) |
| [c2o/](c2o/README.md), [lib/cmd/](lib/cmd/README.md) | `/bin/c2o`, the one command for everything typed (decision 038): the network, disks, packs, help; and c2o-cmd, the library it is built on (table, parser, help, errors, cleaned text, JSON). The short names `nc ping netinfo df hub mount umount sync` are links to it. See [docs/modules/commands.md](../docs/modules/commands.md). |
| [nets.h](nets.h) | N1, N2b: what the network's programs share: addresses from text, `net_dial`, `net_serve`. |
| [nettest.c](nettest.c) | N1: the network's boot tests (`c2o.test=net c2o.nettest=WORD,...`): the calls, refusals, waiting and closing, two people, threads at random, QEMU's user network, a hostile peer, a flood, another C2O. |
| [tcptest.c](tcptest.c) | N2b: TCP's boot tests (`c2o.nettest=tcp-...`): the loopback, limits, the host, a host that breaks the rules, another C2O, speed. |
