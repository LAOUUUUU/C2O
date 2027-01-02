# State

**Updated:** 2027-01-02.

## Where it stands

C2O boots on QEMU `virt`, under Apple's hypervisor on an M3 Mac and in UTM.
On `dev` it has: the kernel (K1-K11b) with hardening and a panic QR code;
users and permissions (no logins yet); a disk with its own journaled file
system and a folder shared from the Mac; UDP, ping and TCP sockets (no DHCP,
DNS or TLS yet); the `c2o` command; a window server in which the pointer and
keyboard work (no title bars or moving by hand yet); Mac command-line
programs (M1, M2) and Windows console programs with DLLs (W1, W2).

The last full boot run had 364 cases, none failed (2026-12-31, at the `c2o`
command). G9.4, merged after it, passed its host tests and 87 boot cases.

## In progress

Built on the side, **not merged**, so not part of C2O yet: init and a service
manager (decision 039); DHCP, DNS and time for the network (040); kernel32 and
a C runtime for Windows programs (041); more of the Mac's dyld and libSystem
(042); a crypto library and a TLS 1.3 client (043); the system update formats
(044); a terminal core and line editor (045); kernel requests from these lanes
(046); window title bars and the rules for moving and resizing (035).

## Done
- Plan and research (2026-11-30): roadmap, three research briefs, clean-room
  rules, lessons from the old MacxOS code.

- **CI and leak checks** (2026-12-01, since merged into dev and on GitHub, with secret scanning and the rulesets on since 2026-12-02): workflows for leaks (gitleaks + `tools/ci/check-private.sh`, full history), build (host, K7 and boot suites on ARM64 runners), website (no deploy), CodeQL, Scorecard; Dependabot; `SECURITY.md`; local pre-commit/commit-msg hooks; settings proposal in `research/ci-security/SETTINGS.md`. Checked locally: the checker over all published history (clean) and 67 planted-leak cases, gitleaks 8.30.1 and actionlint 1.7.12 clean, website typecheck and tests. The workflows have run on GitHub since 2026-12-02; the boot shards only report (docs/modules/ci.md). See decision 013.

## Parked
- **G-utm part 2, the USB driver (xHCI + HID)** (parked by Lao 2026-12-23): UTM's keyboard and pointer work today as virtio devices (docs/modules/pci.md, "In UTM"), and the xHCI specification grants no patent licence (research/g-utm-usb/RESEARCH.md). Needed for real computers and VMs we don't set up; **settle the licence question before un-parking**.
- **Disk lane D8, exFAT exchange partition `/xfer`** (parked by Lao 2026-12-09, option A): the licence read was not clean ([research/persistent-disk/EXFAT-LICENCE.md](../research/persistent-disk/EXFAT-LICENCE.md): no rights for a non-Linux kernel, OIN covers listed Linux packages only). The exFAT patents look live until about 2027-2028 (unofficial list); **recheck the dates on USPTO before un-parking**. Meanwhile files move through `/host` (D7, virtio-9p).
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

- **K6** (2026-12-01): files, the console terminal and a shell. A kernel
  heap (size classes, empty pages returned at once), eventcount wait
  queues and sleeping locks, a VFS (vnodes, mount table by longest path,
  lexically canonical paths, open files, 32 fds per process, one sleeping
  lock with device I/O outside it), ramfs as `/` (64 MiB per file, half of
  RAM in all), devfs at `/dev` (`console`), our own `C2OINIT1` archive
  built by `tools/mkinitfs.py` and unpacked at boot (the programs moved out
  of the kernel image into `/bin`), a line discipline (echo, Backspace,
  Ctrl-U/C/D, escape sequences dropped, CR LF = one Enter) with blocking
  reads woken from the UART interrupt, spawn/exec by path with an argument
  block on the stack (x0 = argc, x1 = argv), fd 0-2 and the working
  directory inherited, `wait(-1)` and `C2O_WNOHANG`, orphans adopted by
  init, native calls 8-19 (open close read seek stat fstat readdir mkdir
  unlink chdir getcwd exec), and `/bin/sh` as init when no `c2o.test=` is
  given (cd pwd ls cat echo with > and >>, mkdir rm exec exit help;
  programs from /bin; reaps orphans while it waits). Host: 5 new test
  programs (kmalloc, path with a 300,000-input fuzz against a model,
  ldisc, initfs with a 300,000-input ASan fuzz, vfs with 200,000
  model-checked operations); 13 host test programs in all. Boot: 50 cases
  (11 new: user-exec, user-args, user-orphans, fs-kernel, user-fs,
  user-tty, shell, shell-1cpu, fs-all-el2, fs-all-max, uart-shell; the
  default boots now boot to the shell and type `exit`), each checking
  every page comes back. Sonnet review: no critical findings; fixed an
  unlock that always took the scheduler lock (waiter count), no total
  ramfs limit (half of RAM), `read` demanding the whole length be mapped,
  the 4 MiB exec buffer made under the VFS lock, escape sequences and CR
  LF in the line discipline, missing source notes; documented that a
  console read can't be interrupted and that `..` is lexical. 47 mutation
  checks on scratch copies: 43 caught (4 after adding tests: NUL inside
  a spawn path, WNOHANG with a running child, a stale wait-queue count,
  the tty's own user-buffer check). 4 survive: `kfree`'s in-use check
  (equivalent: the poison scan catches every double free first), closing
  files at exit (equivalent: `proc_free` closes leftovers at reap), the
  kmutex waiter count and `vfs_read_file`'s size re-check (both guard
  race windows no test reaches deterministically). HVF on the M3:
  `fs-all` and `user-all` at EL1 and EL2, 1, 4 and 8 CPUs, 4 GiB, plus the
  shell over the serial line (23 boots, all passed). See
  docs/modules/files.md, decision 005.
- **K7 part 1** (2026-12-01, branch `claude/kernel-k7-cf1986`, since merged into dev):
  brief approved by Lao; SHA-512 and strict Ed25519 verify (our own, RFC
  8032: S < L, canonical and not-small-order A/R, cofactored), C2O
  signature blocks (80 bytes, key ids, domain strings) shared by packs and
  the download indexes, the `.c2pack` format 1 checker, the AArch64
  `ET_REL` module loader (three W^X regions, imports only from an export
  table, 28 relocations, veneers for far calls, `c2o_module` descriptor),
  `tools/mkpack.py`. Host tests via `mk/k7.mk` (not yet in the root
  Makefile): RFC 8032 vectors, OpenSSL cross-checks, field arithmetic against
  Python big integers, 65 signed packs with
  known answers, every truncation and signed bit, 300,000 mutated packs and
  600,000 mutated objects under ASan/UBSan, and an `ld.lld` oracle (six
  clang builds of a sample module link byte-identical). All five files
  build with the kernel's aarch64 flags and call only `mem*`/`strcmp`.
  Sonnet review fixes: the loader read a 4-byte instruction word for
  2-byte relocations (over-read at a region's end), two far calls to one
  import with different addends shared a veneer (now refused); versions
  limited to `[A-Za-z0-9.+_~-]`; paths may not collide by case or as
  file/directory; signature checked before the manifest's quadratic rules;
  file data handed out only after its hash and padding pass; string table
  must end in NUL (O(1) names), placement cache; `mkpack.py` text fields
  leave room for the NUL, `show` checks payload hashes. 66 mutation checks
  (scratch copy on the box, `tests/host/k7/mutate.py`): 65 caught; one
  equivalent (negating every decoded point, B included, can't change a
  verdict). The first loader version also spilled ADR/ADRP sign bits into
  immlo; the negative-edge tests caught it. Decision 006, docs/modules/modules-packs.md.

- **K7 part 2** (2026-12-01, same branch, rebased onto dev f94747f, built
  and tested on the Mac while the box was off the tailnet): registry lock
  (rank 25) with an owner module and a use count per binfmt/personality
  entry (a process holds its personality for its life; after an exec the
  old one is given back only once its `dispatch` has returned); module
  window at `0xffff600000000000` (256 MiB, page by page, outside the
  linear map), modules linked in place, cleaned to the PoU and I-cache
  invalidated, then text R-X and rodata R; entries hidden while `init`
  runs and while unloading (`registry_close`), unload refused while used;
  export table (functions only: modules are >4 GiB from kernel data);
  keyring with the build's key in development builds only
  (`C2O_DEV_KEYS=0` = release); packs installed under `/packs/<name>/`
  with anti-rollback (older serial refused, this boot), dependencies at
  minimum serials, nothing left on failure; calls 20-22
  (`pack_install`, `pack_remove`, `pack_list`), errors `EBADPACK`, `ESIG`,
  `ESTALE`; `/bin/hub list|install|remove`. Host: `test_registry`; 14 host
  test programs plus the K7 suite (`make test-k7`). Boot: 60 cases (11
  new: module-kernel, pack-kernel, pack-shell, pack-stress, pack-all at 1
  CPU / EL2 / `-cpu max`, module-wx-text/-rodata/-data), each checking
  every page comes back. Sonnet review fixes: a use-after-free window when
  a process exec'd out of a module personality while another CPU removed
  the pack; a module usable while its `init` could still fail; the dev key
  trusted in every build; a page lost on a failed remap; remove not
  atomic; plus tests it asked for (racing installs, bad syscall arguments,
  a dependency too old, upgrade after remove, fault addresses). HVF on the
  M3: 13 boots passed (pack-all at EL1 x3, EL2, 8 CPUs + 4 GiB, 8 CPUs at
  EL2, 1 CPU; pack-shell at EL1 and EL2; module-wx-text/-data; user-all;
  fs-all), then after the fixes 8 more (pack-stress x5 incl. 8 CPUs and
  EL2: about 1,400 programs per run, half exec'ing out, while the pack is
  installed and removed; pack-all at EL1 and 8 CPUs/4 GiB/EL2;
  pack-shell). The first stress test raced nothing (its programs were done
  before the first install); it now runs until the installer stops and
  fails if fewer than 4 programs ran. 20 kernel-side mutation checks
  (`tests/boot/k7_mutate.py`, scratch copy): 19 caught, 1 equivalent (the
  window's own page zeroing: `mod_link` zeroes every region it uses). See docs/modules/modules-packs.md and
  decision 006.

- **W0** (2026-12-01, merged into dev): the first Windows-track
  milestone ([plan](../research/windows-track/RESEARCH.md), approved by Lao
  2026-12-01). A pure PE32+ parser for ARM64 images,
  `packs/windows/common/pe.c`, to be shared by the Windows pack's kernel
  module and our ntdll: probe, parse (every rule the mapper relies on:
  machine 0xAA64, page-aligned non-overlapping sections inside the image and
  the file, no W+X, entry in code, directories in the image), map, relocate
  (DIR64 only, checked before applied, never its own table, 64 KiB bases),
  imports, delay-loads, exports (forwarders, hint then binary search), TLS,
  ARM64 `.pdata`; constant-time walkers, outputs zeroed on errors, every
  table read re-checked; compiles with no library calls under the kernel's
  flags and for Windows (`llvm-nm -u` check). ARM64X images parse as ARM64;
  ARM64EC (machine 0x8664 from lld-link) and x64 are refused. A test kit in
  `tools/win/` + `mk/win.mk` builds ARM64 PE programs and DLLs with clang
  and lld-link and no Microsoft files (`c2o-crt0.lib`: `_tls_used`, the
  `.CRT$XL*` brackets, `__chkstk`, a placeholder delay-load helper; import
  libraries from `.def`). `test_pe`: hand-built images for every rule; six
  real kit files compared line by line with `llvm-readobj` (incl.
  Microsoft-style alignment and a DOS stub that puts the PE header past the
  probe window; relocations found by mapping twice); million-entry tables in
  constant time; 300,000 mutated images under ASan/UBSan with independent
  rule checks; 20,000 rounds of random structs. Sonnet review (high): 11
  findings fixed (default make goal, quadratic walkers, `pe_map` trusting
  its struct, self-modifying relocations, outputs on errors, export calls
  trusting their struct, clamped commits, empty TLS templates, tool
  variables, link exit status, test gaps), re-check clean. Mutation checks
  on a scratch copy: 85 mutants, 82 caught (9 after new tests); 3 survive
  as equivalent (section page sharing, TLS start after end, the `.pdata`
  size check: each input is refused by another check first). No kernel
  files touched. See docs/modules/pe.md, decision 007.
- **K8 part a** (2026-12-01, merged into dev):
  personality services v2, asked for by the approved Mac and Windows plans.
  Module API 2 (`MODULE_API_VERSION` 2: `exec_image`, `binfmt`, `personality`
  changed shape; packs carry `--api 2`) and one versioned service table
  from `c2o_services(version)`. Images: up to 64 segments, `IMG_RELOC`
  placed at a slide, `SEG_RESERVE` guard regions, per-segment `maxflags`,
  stack sizes, a format `fixup`; the kernel re-checks every image
  (`exec_image_check`). ELF static PIE (`R_AARCH64_RELATIVE` only, every
  relocation checked). Personality hooks (`pers_ops`: `exec_setup`,
  `build_stack`, `thread_start`/`thread_exit`, `exit` called once per
  private data), return conventions (native, carry flag), every SPSR bit but
  NZCV restored after each dispatch, TPIDRRO_EL0 policy. Each process has
  a region list (`struct uvm`, `kernel/mm/uvm.c`); W^X stays checked in
  one place. Calls 23 `spawnx` and 24 `execx` (path, args, env, start-up
  block; native programs get x2 = envp), 32-bit exit values (status still
  `value & 0xff`), `C2O_STATUS_BADSYS`. Host: new `test_uvm`; `test_elf`
  extended (static PIE, `exec_image_check`, `pers_ops` rules, a 300,000-input
  fuzz). Boot: new cases `user-env`, `user-pie`, `k8-hooks` (a test module,
  `tests/boot/packs/k8test_mod.c`, using every hook through the service
  table), `k8-all` at 1 CPU / EL2 / `-cpu max`; each checks every page comes
  back. Verified on the Mac (box off the tailnet): 15 host test programs,
  test-k7, 66 boot cases. Sonnet (high) review: no critical; fixed
  `thread_exit` for the old program on exec, an exit path that runs each hook
  once (a hook ending the process again can't recurse), one interrupt state
  for `thread_start`, `proc_exit`/`proc_kill` refused inside exec hooks, a
  capped default stack commit, no negative slides, the personality name
  checked before the lookup (new case: `k8main reenter`). Mutation checks on
  scratch copies (`tests/boot/k8_mutate.py`): 57 mutants, 54 caught; 3
  survive: the stack's guard range (nothing can map near it before part
  b's mmap; part b's `vmtest` catches it), page zeroing in `uvm.c`'s first
  version (part b's tests catch it), and the D-cache clean before new code
  (survives under HVF too: the M3 presumably reports `CTR_EL0.IDC`, so the
  clean isn't needed there; unverified). HVF on the M3: 9 boots (`k8-all` 3x
  at EL1, 8 CPUs with 4 GiB, 1 CPU, EL2; `user-all`, `fs-all`, `pack-all`).
  See docs/modules/exec.md and decision 009.
- **Hardening** (2026-12-01, branch `claude/kernel-harden-c7e229`, merged
  with dev c30d2f7 there): PAN on every CPU (`SCTLR_EL1.SPAN` clear, `PSTATE.PAN` set
  before any C runs; user memory only through `uaccess.c`); the kernel,
  C++ drivers and modules built with `-mbranch-protection=pac-ret`, one
  kernel APIA key for all CPUs set at bring-up (SHA-512 of RNDR, the DTB's
  `rng-seed`/`kaslr-seed` and the counters, kept in `.rodata`), and EL0 on
  its own key, swapped in the vectors on every entry and return, because
  `SCTLR_EL1.EnIA` covers EL0 too (the brief's "EL0 keys off" can't be
  had: the kernel key would become a user signing oracle);
  `HCR_EL2.APK/API` at the EL2 drop; fault reports name a failed PAuth
  check (FPAC or not) and a PAN fault; `fdt_reg` translates through
  `ranges` (`fdt_reg_raw` for CPU ids). No BTI yet (needs `vm.c` and the
  module loader). Host: `test_fdt` gained a hand-built tree with nested
  and odd buses plus 20,000 damaged copies (93 checks). Boot: 67 cases (7
  new: `pan`, `pauth-ret` at EL1/EL2/without FPAC/without PAuth,
  `pauth-cpus` at EL1/EL2 with `preempt` and `user-all` on keys). HVF on
  the M3 (PAN 3, PAuth with FPAC, no RNDR): 12 boots at EL1/EL2, 1/4/8
  CPUs, 4 GiB, all as expected. Sonnet review: no critical findings; fixed
  a race in the EL0 probe, a test that couldn't see the kernel key missing
  inside a trap, a writable function pointer in `trap.c` (now a mode flag),
  report hints shown without the feature, cases not checking the tests
  they ran; a clean-room note (the research agent fetched a Linux header;
  nothing used) is in the brief. Mutation checks (`tests/boot/harden_mutate.py`,
  scratch copy): 27 mutants, 25 caught; 2 survive by
  design (the `ISB` after the key load: TCG has no pipeline to show a stale
  key; the in-trap key check: a backstop that only fires when the swap is
  already broken, which `no-kernel-key-on-entry` shows it catches). Two
  host gaps the first run found (a zero-size region at a window's end,
  unbuildable mutants) were fixed. See docs/modules/hardening.md, decision 008.

- **Panic QR code** (2026-12-01, merged into dev): after the usual report, a panic or fatal exception draws a QR
  code on the serial console (Unicode half blocks, ANSI black on white)
  holding the whole report as `https://getc2o.com/panic#1.<digits>`: a
  zlib-compressed record (message, flags, build id, CPU, uptime, thread, the
  trap frame on a fault, the newest log lines that fit), 13 bits per 4
  decimal digits in QR numeric mode, in the URL fragment so it never reaches
  a server. New: `kernel/lib/qr.c` (encoder, versions 1-40, L and M),
  `deflate.c` (zlib compressor), `panic_payload.c` (record, digits, fitting,
  rendering), `kernel/core/klog.c` (16 KiB lock-free log ring of kprintf
  output), `panic_qr.c` (kernel glue, `panic_fault`, nested-panic guard, the
  `struct panic_screen` hook); `console.c`, `main.c` and `trap.c` changed.
  No lock and no heap in the panic path. Options `c2o.panic_qr=0|1|plain`,
  `c2o.panic_qr_max=N` (default 15). Tools: `tools/panic-decode.py`
  (reference decoder), `tools/qr-oracle.swift` (CoreImage decoder as test
  oracle). Tests: 19 host test programs green (`test_qr`, `test_deflate`,
  `test_klog`, `test_panic` are new; symbols compared with CoreImage and
  Python's `qrcode`, streams with Python's zlib, 250 fuzzed reports under
  ASan/UBSan); 67 boot cases green (60 + `panic-qr`, `panic-qr-fault`,
  `panic-qr-locked`, `panic-qr-long`, `panic-qr-plain`, `panic-qr-off`,
  `panic-qr-nested`),
  each code decoded off the serial log and compared with the printed report.
  Review fixed: the message-cut flag (flag 2), decoder limits for untrusted
  input (digits, inflate size, Adler-32, trailing bytes, ULEB128 length),
  known-answer symbols in `qr_golden.h` (so the encoder has a check without
  CoreImage), more tests. Mutation checks (`tests/boot/panic_mutate.py`, on a
  scratch copy): 59 mutants, 58 caught, 1 equivalent.
  Merged with dev aa205fb (W0, K8 part a, hardening): 20 host test programs
  and 82 boot cases green, the kernel built with PAuth (`pac-ret`); the
  panic cases moved to `tests/boot/cases.d/panic.sh`, plus `panic-qr-pauth`
  and `panic-qr-pauth-nofpac` (a forged return still draws its code).
  See docs/modules/panic.md, decision 011 (009 and 010 went to K8).
- **K8 part b** (2026-12-01, merged into dev): the user address
  space. A process's memory is a region list: anonymous regions committed
  lazily (demand-zero), private file mappings read on first touch
  (`vfs_pread`), reservations, and guard ranges. One-shot guard pages grow a
  stack down; unmap and protect split regions (slots reserved first, so a
  failure changes nothing) and like neighbours merge. TLB invalidated by
  ASID (`TLBI VALE1IS`, break-before-make once live), I-cache maintenance
  before new code runs, `PT_UNONE` for no access, W+X never. Native calls 25-27
  `mmap`, `munmap`, `mprotect`; `vm_map/unmap/protect/query` in the service
  table. `uaccess` brings absent pages in through a fault hook; `user_fault`
  serves translation and permission faults from EL0 and returns. Exec reads
  program files into a 512 MiB kernel view window (files up to 256 MiB; no
  4 MiB heap block) and commits nothing until touched. Host: `test_uvm`
  (about 270,000 checks, two models: regions against a brute-force model,
  random operations against a page model), `test_uaccess` (the hook),
  `test_pgtable` (`PT_UNONE`, `pt_prealloc`, `pt_next_page`). Boot: new cases
  `user-vm` and `user-vm-1cpu` (`user/vmtest.c`, a 1 GiB lazy map, a 6 MiB
  `bigprog`), and the `k8-hooks` services part (reserve, commit, guard growth,
  query, decommit); both in `k8-all`. Sonnet (high) review fixes: a
  file-mapped buffer given to `read`/`write` would have taken the VFS lock
  twice (pages now come in before the lock); huge lazy ranges were walked
  page by page (now only present pages); slots reserved only for real
  splits; regions merge so a stack growing by guard hits stays one region;
  TLB sync before a page is freed; file read errors fault; uaccess serves
  only the caller's own tables. Verified on the Mac after merging dev
  (K8 part a, W0, hardening): all host test programs, test-k7, 75 boot
  cases (PAN on). Mutation checks on scratch copies: 95 mutants, 90
  caught; 5 survive: a copy pre-check the per-page fault repeats
  (equivalent), the D-cache clean before new code (the M3 doesn't need it:
  survives under HVF too), serving permission faults (only present guard
  pages give them, which no call creates yet), and two defences behind
  other checks (file faults refused inside VFS I/O, uaccess serving only
  the caller's tables). Under HVF the I-cache invalidates are caught: on
  mprotect RW→RX 3 of 3 boots, at exec 5 of 5 (`user-all`). HVF on the M3:
  15 boots (`k8-all` 3x at EL1, 8 CPUs with 4 GiB, 1 CPU, EL2; `user-vm` 3x,
  8 CPUs with 4 GiB, 1 CPU, EL2; `user-all`, `fs-all`, `pack-all`).
  Also (a Request from hardening): `/reserved-memory` without its required
  empty `ranges` is reserved untranslated, and a `no-map` region there
  stops the boot (`tests/boot/cases.d/k8-memory.sh`, device trees made with
  dtc). See docs/modules/user-vm.md and decision 010.
- **W1** (2026-12-01, branch `claude/win-w1`, since merged into dev): ARM64 console
  `.exe` files run. The signed Windows Support pack
  (`windows-support.c2pack`, module API 2) = the `nt` kernel module (the
  `pe` binary format and the `nt` personality, gate `svc #0x4E`/x8, SVCs
  only from ntdll's code) + our own `ntdll.dll` v0 (system-call stubs,
  `C2oLdrStart`: TLS, callbacks, entry). The module loads ntdll as the
  interpreter at its own base or moved, relocates moved images, binds the
  program's ntdll imports (bounded: directory size, 65,536 slots), maps one
  PEB/TEB/process-parameters block at Windows' offsets (UTF-16 strings,
  the command line quoted by Microsoft's rules), x0 = PEB, x18 = TEB,
  TPIDRRO_EL0 = CPU; calls: terminate (32-bit status), write (looped,
  status block checked first), close, ABI version. Host: `test_ntimage`
  (20,124 checks: real ntdll and programs, the command line against an
  independent parser, a hostile import table, string limits). Boot (TCG
  and HVF): `win-base`, `win-run`, `win-calls`, `win-run-1cpu`,
  `win-gate`, `win-bad`, each ending with the page count of a plain
  install-and-remove. Sonnet (high) review: no critical; fixed an
  unbounded import walk, a UNICODE_STRING wrap at 32,767 units, ntdll's
  untested relocation (it now always has one, and only images with
  relocations move), short writes over 64 KiB, the status block checked
  before writing, headers over a page refused, the linked module checked
  for undefined symbols, and test holes (a `w1-stack` frame clang had
  shrunk to 16 bytes, binding failures, TLS over 16 KiB, an SVC above
  ntdll, the command line in a boot case). Mutation checks on a scratch
  copy: 42 mutants, 32 caught, 8 equivalent, 2 not observable from user
  space yet (the full exit value, a small kmalloc leak; also TPIDRRO's
  CPU number). Verified on the Mac, merged with dev 7fd19bc (hardening:
  the module is built with pac-ret; panic QR; K8 part b): every host test
  program, test-k7, 92 boot cases; HVF on the M3: the six W1 cases in 6 setups (EL1 4 CPUs
  x3, 8 CPUs with 4 GiB, 1 CPU, EL2), 36 boots. The W1 programs live in
  the dev initfs under `/share/win/w1`. See docs/modules/nt.md, decision
  014 (011 went to the panic QR code).

- **W2** (2026-12-01, branch `claude/win-w2`, since merged into dev): DLLs and our
  ntdll loader (decision 020, docs/modules/nt.md). Kernel (`nt` module,
  no kernel/ files touched): a private map-image call (first page parsed in
  kernel memory with `pe_parse_head`; reserve at the DLL's base or a
  64 KiB-aligned free place; commit; sections read straight from the file;
  relocations one field at a time from a kernel copy of the table; final
  protections through `protect`, never W+X; nothing left on an error),
  `NtAllocate/Free/Protect/QueryVirtualMemory` with Windows' rules and a
  per-process allocation list, `NtUnmapViewOfSection`; exec's fixup also
  relocates per field now (W1's 4 MiB image copy gone) and writes the real
  `ImageBase`; one movability rule (`pe_movable`: relocations or
  `DYNAMIC_BASE`). ntdll: binds every import itself (moved out of the
  kernel), forwarders, API sets (our own table and rule), delay-loads, TLS
  for every module (W1's 16 KiB limit gone), `DllMain` in dependency order
  under a loader lock, load operations rolled back whole on failure,
  `PEB_LDR_DATA`, `LdrLoadDll`/`LdrGetProcedureAddress`/`LdrUnloadDll`/
  `LdrGetDllHandle`/search folders, `RtlExitUserProcess` (detach at exit).
  Test kit: crt0's TLS directory split out (`tls.c`) so DLLs can have TLS,
  a real delay-load helper, 15 W2 DLLs and 14 programs in `tools/win/w2`.
  Tests: host `test_ntvm` (page model of the VM services, random
  operations against a Windows model, real DLLs mapped vs `pe_map` +
  `pe_relocate`, 6,000 damaged DLLs), `test_ldr` (binding the real W2
  programs, refusals, hostile tables, 30,000 damaged import/export tables
  under ASan), `test_pe` additions; boot cases `win-dll`, `win-dll-1cpu`,
  `win-dyn`, `win-dll-bad` with `DllMain` order checks (plus `w2nest`:
  loads nested in a TLS callback and a `DllMain`). Sonnet (high) review:
  9 findings fixed and re-checked (`STATUS_INVALID_PARAMETER_n` off by
  one, nested load operations, unloading an imported DLL, protect across
  allocations, ...). Mutation checks (`tests/boot/w2_mutate.py`, scratch
  copy): 92 mutants, 89 caught, 3 equivalent (defensive double checks:
  `map-gran`, `mod-out-check`, `ldr-nest-outer`). Open: W3 brings
  kernel32/kernelbase, `C:` and Windows paths; W4 threads
  (`DLL_THREAD_ATTACH`, TLS per thread, a real lock wait).
- **M1, Mac track** (2026-12-01, branch `claude/mac-m1`, on K8 part a): the
  `mac` support pack. Its kernel module (module API 2, K8's service table)
  registers the Mach-O format and the Darwin personality (`svc #0x80`, x16)
  with no new kernel code: a pure, strict Mach-O parser (static arm64
  `LC_UNIXTHREAD`, thin or fat; 16 KiB segments; `__PAGEZERO` a
  `SEG_RESERVE` reservation; `maxprot` as `maxflags`; every refusal named),
  and a Darwin call layer decoded as XNU does (low 32 bits signed, BSD
  number in the low 16, 0 indirect with the number in x0's low 16) with
  exit, write, getpid; results through `svc_result` with `PERS_RET_CARRY`
  (carry + positive errno, x1 = 0); unknown calls `proc_kill(C2O_STATUS_BADSYS)`,
  unknown Mach traps return `KERN_INVALID_ARGUMENT`. Fixtures built with
  Apple `ld -static` from our own sources and committed; the pack is in the
  development initfs. Host: `test_macho` (1,053 checks + 300,000 mutated
  files under ASan/UBSan, accepted images re-checked by separate code and
  by the kernel's `exec_image_check`) and `test_macho_darwin` (501 checks +
  200,000 random frames); `macho_oracle.py` agreed with llvm-objdump on
  6,500 accepted mutants (it found that obsolete commands were skipped,
  now refused). Boot: 10 cases in `tests/boot/cases.d/mac.sh`, part of
  `make test-boot`, and under HVF on the M3 (EL1, EL2, -cpu host). Sonnet
  (high) review before the K8 wiring: no critical findings, all warnings
  fixed (the arm64 slice on 16 KiB, slice-bound/entry-end/signature/
  command-size tests, module header dependencies, the "exit left" check, a
  safe mutate.py, a fault/exit-code case). On dev 7fd19bc (K8 parts a and b,
  hardening with pac-ret, panic QR): 96 boot cases green (10 Mac), Mac
  cases under HVF too. Mutation checks: 69, 68 caught, 1 equivalent (a fat slice placed on
  its own table can only fail the header check first). See
  docs/modules/mac-darwin.md, decision 012.
- **M2, Mac track** (2026-12-01, branch `claude/mac-m2`, dev d8387d4 (K9)
  merged in): ordinary Mac programs run. The `mac` pack (0.2) maps an Xcode-built
  `LC_MAIN` program at a fixed 64 MiB slide and **our own dyld** in place of
  `/usr/lib/dyld` (one of 16 places, a new one per program), with XNU's
  start-up stack and `apple[]`. dyld v0 (`packs/mac/dyld/`) rebases itself,
  maps `/usr/lib/<name>` from the pack with mmap, applies chained fixups
  (formats 2 and 6) through export tries, binds missing functions to named
  stubs and refuses missing data. **libSystem v0** (`packs/mac/libsystem/`,
  clean-room, freestanding clang + ld64.lld, Apple's install name and
  symbols, 202 exports, our own `libSystem.tbd`): strings and fortify,
  ctype, printf with exact floats, stdio, malloc, stdlib, start-up. New
  Darwin calls: read, open, close, lseek, pread, mmap/munmap/mprotect,
  fstat64, sysctlbyname, issetugid, getentropy (RNDR only until K10), the
  TSD platform call, Mach traps -3/-89. Tests: ~16M host checks (test_dyld
  against llvm-objdump at five slides + fuzz; test_ls_* against the host
  libc; the parser and call layer with the M2 rules), 14 new boot cases
  (eight **differential**: Xcode-built fixtures print exactly what they
  printed on macOS 27.2), 167/167 boot cases and 39/39 display cases
  (`make test-display-boot`) on the tree merged with K9, Mac cases 7x under
  HVF. The module's tables are designated initializers (K9 grew pers_ops). Reviews:
  Sonnet (high) on the loader and module, Opus on the Sonnet-written
  libSystem parts; all warnings fixed. Mutation checks: 164, 159 caught, 5
  documented (3 equivalent, 1 not reachable with our files, 1 is the check
  itself). See docs/modules/mac-dyld.md, mac-darwin.md, decision 019.
- **G6** (2026-12-01, merged into dev 9a14684): the first
  desktop milestone ([plan](../research/desktop/RESEARCH.md)). c2o-gfx,
  `user/lib/gfx/`: a freestanding, deterministic C library for 2D drawing
  (only `memset`/`memcpy` from outside, caller's allocator). Paths (lines,
  quads, cubics, ellipses, arcs, Twinlight's continuous-curvature rounded
  rectangle), an exact-area coverage rasteriser (nonzero and even-odd),
  strokes (caps, joins), a canvas with state stack, clips and masks, solid,
  image and gradient paints, and six blend modes in 16-bit linear light
  over ARGB8888, XRGB8888, A8 and RGBA16 (dithered stores; src-over also in
  NEON). Our own sin/cos/exp2/log2/pow/atan2, same answer everywhere.
  `mk/gfx.mk`: five host tests under ASan/UBSan (about 1,000 checks, a
  300,000-path rasteriser fuzz, a 20,000-target canvas fuzz, three golden
  scenes with exact hashes), a benchmark (`bench-gfx`) and a check that the
  library compiles freestanding for user space; `include mk/gfx.mk` in the
  root Makefile puts the tests in `make test-host`. No kernel files touched. Sonnet (high) review: 2 critical (a double free after 17
  saves, a path clip that failed open) and 9 more fixed, each with a test.
  Mutation checks: 49 mutants, all caught (one more is equivalent). Speed
  table (M3, one core) in decision 016: compositing a full 1080p client
  buffer is 7.4 ms, over the plan's 2 ms compose budget, because of the
  scalar 8-bit decode/encode (next: NEON loads/stores, then threads).
  See docs/modules/gfx.md, decision 016.
- **G10 host part** (2026-12-01, branch `claude/gui-material-g10`, since merged into dev): Twinlight's glass material in c2o-gfx (`gfx_glass.{h,c}`): a
  blur pyramid aligned to 32 device px, lift, a contrast floor per
  1/4-resolution texel (every used token at 4.5:1, body text on thin
  glass 7:1, against adversarial backdrops), the foreground chosen per
  region with 250 ms hysteresis and painted by the server from A8 masks,
  the edge lens with dispersion, the rim, a reach/backdrop rect so
  damage-only redraws equal full ones, and a blur cache that is never
  stale. `test_gfx_glass`: about 500 checks under ASan/UBSan (the floor
  over 13 backdrops x variants x levels x themes, hysteresis, reach on
  random screens at scales 1-16, cache, errors, every allocation refused,
  two goldens, a 300-region fuzz). Sonnet (high) review: undefined maths
  on bad settings, three stale-cache paths, unchecked tokens and smaller
  items fixed, each with a test that failed first. Mutation checks: 43
  glass mutants, 41 caught, 2 equivalent (inside the reach's room). The
  reach is about 1.5 times the measured support. Speed (M3, one core,
  load 5.9): a 300x900 lensed sidebar 7.2 ms, five times the plan's
  budget. See docs/modules/glass.md, decision 021.
- **G1-G3** (2026-12-01, branch `claude/gui-drivers`, since merged into dev): the
  first pixels and keys of the desktop plan. G1: QEMU fw_cfg over MMIO with
  DMA, ramfb, a physically contiguous frame carved from runs of 4 MiB buddy
  blocks at boot, the kernel display API (`display.h`: mode, frame, flush of
  damaged rectangles, mode changes, cursor, display lock, lock-free panic
  takeover), the boot frame with the brand's C2O mark (polygons generated
  from `brand/c2o-mark-geometry.json`, branch `claude/brand-c2o-mark`), the
  test pattern, `c2o.display=WxH|off`. G2: a virtio core for legacy
  (QEMU's default on `virt`) and modern MMIO with split queues that check
  everything a device writes; virtio-gpu 2D (display info, resources,
  backing, scanout, batched transfer + flush, cursor queue, display events
  followed by a worker thread, a 3 s watchdog on every wait, panic redraw by
  re-initialising the device); ramfb stays the fallback. G3: virtio-input
  keyboards, mice and tablets into one kernel event format and queue, lock
  keys with LEDs. Host: `test_display`, `test_fwcfg`, `test_virtq`,
  `test_virtio_gpu`, `test_input` (fuzzed under ASan/UBSan). Boot: 30 cases
  in `tests/boot/cases.d/display.sh` (screendumps by golden hash at three
  sizes, EL1/EL2, both transports, damage, hot resize through QEMU's VNC
  server with a concurrent drawer, panic takeover, cursor, QMP input scripts
  against exact event logs), green under TCG and HVF on the M3; with them
  `make test-boot` runs 96 cases (132 after merging dev 9a14684, all green,
  the 30 display cases also under HVF with PAN and PAuth on). Sonnet (high) review: one critical (a lost
  edge-triggered interrupt: the handler now loops until the status is 0) and
  ten warnings fixed (watchdog timeouts, frame lifetime under the display
  lock, clipping under the lock, publish-then-free on resize, clean fallback
  on a failed start, bounded runtime carving, virtio-input registered last,
  queue size checks, release/acquire on completions). Found by observation:
  QEMU's virtio-input status queue reports bytes read as a read-only
  buffer's used length (accepted, reported as 0). See
  docs/modules/display.md and decision 015.
- **G4** (2026-12-01, branch `claude/gui-console`, since merged into dev): the text
  console on the display. Our own 8x16 font; a console core (grid, wrap,
  scrolling, cursor, escape sequences skipped) drawing straight into the
  frame; `console.c` feeds it the same bytes as the UART through a second
  sink (by Request), never while panicking; a flush thread; the console is
  the display's client (stops drawing before a mode change, redraws after);
  virtio keyboards type into the console terminal with a US keymap; the
  panic QR code on screen through `panic_screen_set` (caption + code with a
  quiet zone, lock-free, `display_panic_present`). Host: `test_console`
  (incremental drawing equal to a fresh redraw over 3,000 random streams,
  every QR module read back), keymap tests in `test_input`. Boot: 9 new
  cases (39 display cases): the screen equal to a replay of the serial
  output after `ls /bin` typed on the virtio keyboard (virtio-gpu, ramfb,
  modern at EL2), every printable character typed through QEMU's keys, a
  resize while the shell runs, panic screens whose QR code CoreImage reads
  back as the printed URL (console on, ramfb, modern, console lock held).
  Sonnet (high) review: no critical; fixed the sink set before the "console
  on" line (no byte on serial only), lazy scrolls/resizes repainted row by
  row by the flush thread (no whole-frame drawing with interrupts off), the
  thread before the screen is taken, a missing QR decoder failing the case,
  the cursor below descenders, control bytes inside escape sequences.
  Mutation checks: 18 G4 mutants, all caught. HVF: the G4 cases green on
  the M3. See docs/modules/display.md and decision 022.

- **K9** (2026-12-01, on branch `claude/quirky-perlman-479fa3`, since merged into dev): threads in a process, futex waits, user exceptions, signals,
  kill from outside, pipes. A user thread is a kernel thread plus a `struct
  uthread` (FP/SIMD, TPIDR_EL0, TPIDRRO_EL0, mask, pending signals,
  alternate stack, personality data); ids from the pid counter; 64 per
  process; a `reaper` kernel thread joins dead threads before they are
  counted out. Exit, exec and kills first make the caller the only thread
  (`uthread_single`); exec builds first; the last thread's value ends the
  process. The scheduler got interruptible and timed blocks
  (`sched_block`, `thread_interrupt`, an `attn` flag checked on every way
  back to EL0); `sleep_ms`, `wait`, joins, futex waits, console and pipe
  I/O return `EINTR`. Futex waits on 64 eventcount buckets (sizes 1-8,
  ns timeouts). Native signals 1-63 with handlers, masks, a program's
  restorer, the alternate stack, `sigreturn`; faults raise SEGV/BUS/ILL/
  TRAP/FPE when caught, else the K5 report; guard page hits told to
  programs that catch SEGV. `pers_ops` version 2 (`fault`, `signal`; v1
  still taken) and services (threads, futex, signals, `frame_restore`,
  `frame_capture`); every frame back to EL0 keeps only NZCV and needs a
  user pc. Pipes (two vnodes over a 64 KiB ring), `dup2`, `spawnx` fd maps,
  locked fd tables with referenced `fd_get`, one `vm_lock` per process
  around every VM change, fault and user copy (user I/O through a kernel
  buffer). Calls 28-41, errors -22 to -27, `C2O_STATUS_SIGNAL(sig)`.
  Host: `test_sigstate` (600,000 checks), `test_pipebuf` (1,000,000),
  `test_vfs` (fd tables), `test_elf` (ops v1/v2); 30 host test programs
  green. Boot: 12 new cases in `tests/boot/cases.d/k9.sh` (uthreads with
  exit/exec/fault/kill and a 20-times exit race, futex, signals, pipes,
  the `k9test` module for the v2 hooks, stress on 1/4/8 CPUs, k9-all on
  1/8 CPUs, EL2, `-cpu max`); with dev merged in (G1-G4, G10, CI) all
  153 boot cases green, test-k7 and test-mac green; HVF on the M3: 11 boots (k9-all at 4 CPUs x3, 8 CPUs/4 GiB,
  1 CPU, EL2; k9-stress x5 at 8 CPUs) with PAN and PAuth (FPAC). Sonnet
  (high) review: 1 critical (two last threads exiting at once left a
  process with no threads) and 6 warnings fixed with regression tests;
  a re-check's follow-ups fixed too; kill permissions left for when users
  exist. Mutation checks: 70 mutants, 65 caught, 5 timing-only survivors
  (listed in the module page).

- **K11a** (2026-12-01, on branch `claude/kernel-k11a`, since merged into dev):
  shared-memory objects (decision 023, docs/modules/shm.md). An object is
  a fixed number of pages allocated and zeroed at create (`kernel/mm/shm.c`:
  atomic references, a 1,024-slot table, per-creator limits 256 objects /
  512 MiB, half the RAM for all processes, 64 slots kept for the kernel,
  driver-owned contiguous objects with a release callback). Reached
  through fds (`kernel/core/shmcall.c`: a vnode per file; the last close is
  put by the `shm-free` thread, never under the VFS lock; `shm_flush` for
  exact counts); `shm_restrict` gives read-only fds; passed through
  spawnx's fd map. `mmap(..., C2O_MAP_SHARED, fd, off)` makes `UVM_SHM`
  regions in `uvm.c`: pages from the object on first touch, never X
  (`maxprot`), R only from a read-only fd, never freed on unmap/protect/
  exec/exit (one TLB sync per region before the put; destroy takes them
  out of the tables before `pt_free`), pieces of one object join again.
  `vm_stats` (own and shared pages, shared bytes, objects charged, machine
  totals). Calls 44-46 (47 spare), lock rank 42, services `shm_create`,
  `shm_restrict`, `vm_stats`. Host: `test_shm` (17,553 checks), `test_uvm`
  grew to 304,824 (two spaces sharing objects, merges, a random model over
  two objects). Boot: `cases.d/k11a.sh` (`k11a-shm` and `-1cpu`, `k11a-stress` on 1, 4
  and 8 CPUs with one process killed mid-run, `k11a-all-el2`); the whole
  suite (158 cases) green; HVF on the M3: `k11a-all` 30 of 30 boots on 1,
  4 and 8 CPUs, again on 1/4/8 after the review fixes. Sonnet (high)
  review: no lifetime or W^X bug; fixed: the last put under the VFS lock
  (now the `shm-free` thread), no machine-wide cap and a table processes
  could fill (half-RAM cap, 64 kernel slots), shared pieces never merging,
  a TLB sync per page; seven test gaps closed (exec with live mappings,
  FIXED over shared pages, partial unmaps, EMFILE, another pid's stats, a
  pipe handshake, racing creates). Mutation checks (`tests/boot/k11a_mutate.py`): 49
  mutants, 47 caught, 2 equivalent (the redundant X refusal in
  `uvm_map_shm`, which `maxprot` already covers; a non-shm file in a shared
  map, which the range check already refuses); the first run's survivors
  led to a `maxprot`-with-X host check and the `k11a-shm-1cpu` case.
  See docs/modules/threads.md, decision 018.

- **G5** (2026-12-01, on branch `claude/gui-g5`, since merged into dev): display and
  input for one program (decision 025, docs/modules/devices.md): the first
  program that draws on the screen itself. `/dev/display0` and
  `/dev/input/N` are claimed by being open (new optional vnode hooks
  `open`/`close`/`devctl` in `vfs.h`, called outside the VFS lock; every
  other open is `C2O_EBUSY` until the last fd closes, also at exit or a
  kill); devfs takes nodes drivers add at boot (`devfs_add`, one level of
  subdirectory). Call 64 `devctl(fd, op, arg, len)` with exact lengths:
  INFO, MAP (an fd on a kernel-owned shm buffer for the mode), FLUSH
  (rectangles copied into the frame and shown; `C2O_ESTALE` after a mode
  change: generations), WAIT (a 60 Hz counter clock, no vblank exists; it
  also returns the generation), input INFO and SET_FLAGS; reads return
  whole 24-byte events from the holder's own ring. The checks live in a
  pure core (`devctl_core.cpp`) behind an environment of calls; the kernel
  side is `devdisplay.cpp`. The console steps aside while the screen is
  held and repaints itself after; keys go to the holder. `/bin/paint`
  draws with c2o-gfx (toolbar swatches, a round brush, a ring at the
  pointer; damage flushes, WAIT pacing, Esc ends; `-t N` for the boot
  cases); `/bin/g5test` checks the rules from user space. Host:
  `test_devctl` (597,887 checks, 300,000 random calls against a model of
  the frame and every buffer reference), `test_vfs_dev` (134, the real
  `vfs_init`), `make g5-goldens` (paint's frames replayed on the host
  through the same drawing code; QEMU's screendumps hash the same). Boot:
  `cases.d/g5.sh`, 9 cases (paint on virtio-gpu, ramfb, modern at EL2 by
  golden hash with its event log and the console back after; the rules
  with a crash and a kill; interactive paint on a mouse with Esc; a host
  resize while owned; the panic screen over a program on virtio-gpu and
  ramfb with its QR decoded; no display), all green under TCG and HVF on
  the M3. Sonnet (high) review: no lifetime, lock-order or exit-path bug;
  fixed: a MAP whose answer another thread unmapped left an fd behind (now
  closed again), a read-only open could steal the keyboard from the console
  (claims now need read+write), paint leaked its old buffer on a resize and
  dropped events after ESTALE, one fuzz gap (a frame smaller than the
  buffer); a read blocked in another thread keeps the claim until it
  returns (documented). Mutation checks (`tests/boot/g5/mutate.py`): 42
  mutants, 39 caught, 2 equivalent, 1 documented survivor (the console
  resumed during a resize while owned); the first run's survivors added
  three checks.
- **K10** (2026-12-01, branch `claude/kernel-k10`, dev 66f3981 merged in, since merged): the
  file-system basics, time and randomness both compatibility tracks and the
  desktop need (KP6, KP10's clock, K-e's VFS part, K-g, sysplan P1-P3).
  Limits: 255-byte names, 4 KiB paths (page-sized path buffers, never on
  the 16 KiB kernel stacks), 256 fds. The walk goes component by component:
  mounts at any step, symbolic links spliced in lexically (40 at most,
  `..` stays lexical), per-personality path overlays (a read-only union:
  the Mac track's Darwin root overlay; `vfs_overlay_add` in the service
  table, dropped with the personality or its module). Links, rename
  (POSIX replace rules, NOREPLACE, EXDEV, never under itself), owners,
  modes, attribute flags and four ns times (stored, not yet checked: U1),
  `ftruncate`, `statfs`, sparse ramfs files to 512 GiB (radix tree).
  Case-insensitive, case-preserving ramfs instances with one frozen fold
  rule: WTF-8 names, the Unicode 17.0 simple uppercase mapping per UTF-16
  unit (1,198 pairs from ICU by `tools/fold_table.py`), no normalisation.
  PL031 wall clock + ns clocks. A kernel CSPRNG: ChaCha20 fast-key-erasure
  over a SHA-512 pool, seeded from the DTB's `rng-seed`, RNDR, virtio-rng
  and (last resort) timer jitter with SP 800-90B health tests;
  `getentropy` blocks until seeded. The PAuth keys come from its early
  stage (jitter when nothing better is there: no counter-only keys without
  the boot saying so) and every address space gets a random top for
  kernel-picked places. Calls 48-58, errors -28 to -30, `C2O_T_LINK` 6 (5 is K11a's shared memory).
  Host: `test_fold` (the table against ICU, 300,000 strings against a
  reference), `test_vfs_k10` (links, rename, metadata, folding, overlays,
  failed writes, trailing slashes, the heap quota, then 200,000
  model-checked operations with rename on a plain and a folding mount),
  `test_rng` (RFC 8439, key erasure, the estimator against floating
  point, both health tests at their cut-offs), `test_clock`; `test_path`,
  `test_vfs`, `test_initfs` at the new limits. After merging dev (K11a,
  M2, W2): 42 host test programs, test-k7, test-mac and 185 boot cases
  green (9 new in `tests/boot/cases.d/k10.sh`: `k10-all` at 4/1 CPUs and
  EL2, each entropy source alone and none; one timer-self-check flake
  under load passed on rerun). HVF on the M3: 16 boots (k10-all x3, 8
  CPUs with 4 GiB, 1 CPU, EL2; virtio-rng, unseeded, jitter x3; fs-all,
  user-all, k9-all, k8-all, pack-all). Sonnet (high) review: no critical;
  fixed a failed far write growing a file, the RNDR reseed not marking the
  generator seeded, ramfs heap use outside the quota, trailing slashes,
  exact tick conversion, chdir's in-place write (now a counted, shared
  string); design answers in decision 024 (jitter may seed and the boot
  line says when it alone did, overlays read-only through their prefix
  only). Jitter under HVF (24 MHz counter, big L1) first failed its health
  tests; the walk now reads across the kernel image and is sized to the
  counter. `small-ram` moved from 8 to 9 MiB (the 2 MiB initfs lives
  twice; G5 made the same change). **Mutation checks** (`tests/boot/k10_mutate.py`, 84 mutants, on a scratch copy): 78 caught (77 by their tests, `rfs-rename-parent` by timeout in a parent loop; 11 of them only after the tests the first run asked for), 4 equivalent (`fold-bmp-only`: the table holds only BMP keys; `walk-notdir`: the next lookup returns ENOTDIR anyway; `clock-sat`: the long division already gives all ones when the quotient needs over 64 bits, checked at 1, 3, 7, 1000 Hz and 24 MHz; `sys-open-mode`: `vfs_open_mode` refuses mode bits above 07777 itself), 2 not observable (`random-chunks`: only the lock hold time changes; `early-carry`: the carried early credit needs a DTB `rng-seed` of 8-31 bytes, and QEMU always replaces it with its own 32 or 64).
  See docs/modules/vfs-time-random.md, decision 024.

- **Disk lane D0 + D1** (2026-12-03, branch `claude/amazing-kepler-8b5120`, dev df14d7c merged in, since merged): plan approved by Lao (research/persistent-disk, decision 027: journal, per-directory folding, G-utm PCI forward, exFAT exchange partition, 9P shared folder right after D1). D1: the virtio-blk driver (`kernel/drivers/virtio_blk.cpp`, 32 request slots, sleeping callers, a broken device reset and failed for good), `kernel/blk/` (pure protocol + rules, `blk_read/write/flush`), `/dev/vdN` (whole blocks, seek, `devctl` 0x0301 INFO / 0x0302 FLUSH), new error `C2O_EIO` -32, `VOPS_POSITIONED` in the VFS (unlocked device I/O with a reserved file offset), 28 KiB pieces for positioned devices in `vmcall.c`, `virtio_abandon` safe on a device in use (queues off under the device lock, memory back after the reset), `tools/run-mac.sh --disk`. Tests: host `test_vblk` (527,349 checks), 13 boot cases in `cases.d/disk.sh` (round trips at three alignments, 8 and 40 threads, an 8-entry queue, two threads on one open file, a device killed in use, injected I/O errors through QEMU's blkdebug, legacy/modern, 4 KiB blocks, data across two boots, read-only, two disks, none, 9 MiB). HVF on the M3 by hand: `disk-rw`, `disk-write` then `disk-read` across a reboot. Sonnet (high) review: fixed `virtio_abandon` racing the queue users and the interrupt, the shared-offset race, 128 KiB heap blocks per 64 KiB call, a non-full `virtio_add` failure waiting forever, name/index drift when registering fails; no request timeout yet (documented). **Mutation checks** (`tests/boot/disk_mutate.py`, 55 mutants on a scratch copy): 46 caught (5 only after new tests: a non-power-of-two block size, devctl FLUSH counted, injected IOERR, the offset wound back after a failed read, the error path of `run_io`); 9 survive: 5 equivalent (a second guard refuses the same thing: `write-ro`, `dead-not-checked`, `abandon-keeps-nq`, `abandon-not-broken`, `add-after-abandon`), 3 not reachable with QEMU or today's callers (`drv-unset`, `drv-bad-seg`, `register-no-abandon`), 1 timing (`bury-no-wake`: needs a request in flight at the kill). Final full suite on the Mac: `make test-host` green and 225 boot cases green; `g5-rules` failed once in an earlier full run (`g5test kill`: paint didn't take the screen in time) and passed 3 of 3 alone: a timing flake, not the disk. See docs/modules/disk.md, decision 027.

- **Disk lane D7: the Mac's folder at /host** (2026-12-03, branch `claude/amazing-kepler-8b5120`, on top of D1 = dev 42ad879, since merged into dev): a 9P2000.L client: `kernel/fs/p9_msg.c` (pure codec, every reply checked field by field), `kernel/fs/p9fs.c` (a fid per vnode, lazily opened I/O fids, listings over Treaddir cookies, file I/O without the VFS lock, a bounce buffer for user memory), `kernel/drivers/virtio_9p.cpp` (device 9, 4 slots of 64 KiB, the share tagged `host` at `/host`, others at `/host1`..., a 30 s timeout that gives a silent host up), `C2O_FSK_9P` 4, `tools/run-mac.sh --host DIR`. VFS: appends on unlocked files are whole (size + write under the lock, a new optional `size` op that can fail); positioned devices with `C2O_O_APPEND` now write at the end. Message type numbers, errno and open-flag values aren't in any allowed document: used as interface facts and confirmed against QEMU's 9P server by the boot cases (docs/CLEANROOM.md, Records). Tests: host `test_p9` (97 checks + 300,000 mutated replies through every checker); 6 boot cases (`disk-9p-rw` at 4/1 CPUs and on the modern transport: 1 MiB read, 300-entry listings, two listings at once, a 255-byte name, a FIFO refused, 512 KiB written, rename/links/removes/modes/sizes/appends, 4 readers + 2 writers + 2 appenders at once, then every file checked on the Mac; `disk-9p-ro`, `disk-9p-two`, `disk-9p-none`); HVF on the M3 by hand. Full suite on the Mac: `make test-host` green, 231 boot cases green. Sonnet (high) review: fixed racy appends and a size of 0 on a failed stat, user-memory copies while holding a request slot, no timeout, the used length ignored, a zero-byte write accepted, a listing that could loop, a failed mount leaking its device, a failed create leaving a file, FIFOs holding a slot, unchecked `--host` paths, walk replies longer than asked; documented: EPERM/EACCES map to EROFS, fids from a 32-bit counter, no caching. **Mutation checks** (38 D7 mutants on a scratch copy; the first run never rebuilt the kernel for the 9P boot mutants, found and fixed in `disk_mutate.py`): 32 caught (`fs-readdir-reset` only after the two-listings test checked each name once); 6 survive: 1 equivalent (`drv-rlen`: the codec checks the header too), 1 equivalent in cost only (`fs-read-eof`: one extra read at the end), 4 not observable with QEMU's honest server (`fs-partial-walk`, `fs-zero-write`, `fs-dir-progress`, `drv-used-len`). See docs/modules/host-folder.md.

- **Disk lane D2: GPT partitions + `tools/mkdisk.py`** (2026-12-03, branch `claude/amazing-kepler-8b5120`, on top of D7 = dev 8820f5d, since merged into dev): `kernel/blk/gpt.c` (pure reader: the primary, else the backup; every header field, the array's place and CRC, partitions inside the usable range, no overlaps; an unreadable copy counts as bad; names without control characters), `kernel/lib/crc32.c` (CRC-32 for GPT, CRC-32C for c2fs), partitions as `/dev/vdNpM` (windows on their disk, at most 16 per disk, read-only with a read-only disk), `c2o_blk_info` gains part/start/type, the 64 KiB bounce buffer now made on first use and freed at the last close (one page when memory is short), `tools/mkdisk.py` (C2O's layout, `--layout test`, `--part`, `--block 4096`, `--seed`, `--list`). uefi.org's bot check blocks every automated reader, so the layout is checked by observation both ways: `test_gpt` reads an image macOS's `diskutil image create` makes, and macOS's `diskutil list` reads a `mkdisk.py` image (by hand, 2026-12-03). Tests: host `test_gpt` (4.67 million checks: good and damaged tables, 512 and 4096-byte blocks, both copies valid but different, unreadable blocks, names, the two foreign images, 400,000 mutated tables), `test_vblk` (partition info); 7 boot cases (`disk-gpt-ok`, `-4k`, `-backup`, `-ro`, `-gap`, `-bad`); HVF by hand. Full suite on the Mac: `make test-host` green, 236 boot cases green (before the last test-only additions: `disk-gpt-gap` and three host cases). Sonnet (high) review: no critical; fixed a read error on one copy losing the other, `/dev` filling from one table, console injection through names, partitions' index, the bounce buffer's memory, fixtures off a Mac, mkdisk details (CHS fields, sizes, names, the reader). **Mutation checks** (40 D2 mutants on a scratch copy): all 40 caught, 9 of them only after new tests (a bad signature with a good CRC, header fields isolated by recomputing the array CRC, a 128 KiB array, a 192-byte stride that would read fine, 64-byte entries filling the buffer so the overrun shows under ASan, a primary with overlapping partitions forcing the backup re-read, a lone surrogate before a look-alike, a gap in the slots, 4 KiB blocks for the scan); `bounce-cap` dropped (only shows when memory is short).

- **Disk lane D3: the buffer cache, the crash disk, request timeouts** (2026-12-03, branch `claude/amazing-kepler-8b5120`, on top of D2 = dev e99fa5d, since merged into dev): `kernel/blk/bcache.c` (pure: hash + LRU, dirty, pins, write lists, sync; held buffers are never written by sync or eviction; bc_get waits for a put when every buffer is held, `C2O_EAGAIN` only when every buffer is pinned; misuse reported), `kernel/blk/bcache_k.c` (the kernel's caches over block devices: 4 KiB pages, a rank-38 spinlock, a wait queue; 1/32 of RAM by default), `kernel/blk/crashdisk.c` (pure: what a power cut could leave, writes lost, kept, torn or reordered), `kernel/blk/crashdev.c` (the crash disk as a test block device), virtio-blk request timeouts (30 s without any answer, a last look at the used ring, a busy device moving the deadline). Tests: host `test_crashdisk` (20,079 checks) and `test_bcache` (1.37 million checks, with 8 real threads on shared blocks through 6 buffers and a deterministic put-wakes-a-waiter case); boot `disk-cache` (+ `-1cpu`), `disk-crash` (three power cuts, every sector at least as new as its writer's last sync), `disk-timeout`; HVF by hand. Full suite on the Mac: `make test-host` green, 241 boot cases green (then all 29 disk cases after test-only additions). Sonnet (high) review: fixed sync writing a buffer its holder was changing (and the flaky crash test it made), the crash model never reordering writes, a timeout racing a late answer and killing a busy device, double puts and unpins ignored, a failed eviction failing an unrelated get, closing a cache in use, block numbers wrapping when scaled; also EAGAIN when buffers were only held (found by the new thread test). **Mutation checks** (35 D3 mutants on a scratch copy): 33 caught (several only after the thread tests: `bc-hit-io`, `bc-put-wake`, `bc-victim-io`, and `bk-bounds` after a boot check of a huge block number); 2 survive, not observable in a test (`blk-progress`: needs a request waiting 30 s while others complete; `blk-last-look`: a race between the deadline and the interrupt).
- **Disk lane D4: c2fs, read-only** (2026-12-03, branch `claude/amazing-kepler-8b5120`, on top of D3, since merged into dev): the on-disk format `docs/modules/c2fs-format.md` (version 1; 75e584e, seq rule 3fde981, then the review's layout procedure: a volume fills its partition, the smallest G that fits, a short last group only if its metadata and one data block fit, binary search allowed), written twice from it: the kernel's pure reader `kernel/fs/c2fs_read.c` (every structure checked before use; a per-block mark in the buffer cache so a cached block is checksummed once) with read-only VFS glue `kernel/fs/c2fs_vfs.c` (`statfs` kind 3, RDONLY, FOLD), and `tools/c2fs.py` (mkfs from a folder, ls, get, info, fsck). Tests: host `test_c2fs` (2.02 million checks: a 2 GiB fixture manifest, damage sealed again with good checksums, 5,000 mutated volumes with per-block allocations under ASan, 454 layouts matched against the tool's), `test_c2fs_tool` (the tool's reader and fsck, 22 checks), `test_bcache` mark test; fsck on every fixture and boot image; boot `disk-c2fs-ro`, `-fold`, `-4k`, `-backup` (+ a directory seek back). Full suite on the Mac: `make test-host` green, 245 boot cases green. Sonnet (high) review, fixed: a valid primary with unknown features fell back to the backup (internal SB codes; ENOSYS at once), a hostile leaf chain could loop (keys must increase leaf to leaf; guard capped at the volume), fuzz never got past the checksums, layout oscillation and the short last group, the dead descend fallback (leftmost walk, child 0 is EIO), the tool's reader and fsck gaps (layout, L == partition, journal, free and dir counts, bitmap padding, backup superblock, separators, leaf chains, WTF-8 pairs), atomic marks; also: C rejected volumes needing more than 2^20 descriptor blocks (2^44 needs 8.4 million; found by the layout cross-check), statfs clamps, /data removed if a mount fails, the label sanitised on the console. **Mutation checks** (47 D4 mutants on a scratch copy): 44 caught; 3 equivalent (`c4-sb-nosys-backup`: SB_BAD and ENOSYS already differ; `c4-leftmost-child0`: block 0 is never a data block; `c4-lookup-chain-keys`: the guard capped at the volume ends the loop with the same EIO).
- **Disk lane D5: c2fs read-write** (2026-12-09, branch `claude/amazing-kepler-8b5120`, brought up to dev 96daef2, since merged into dev): the writer `kernel/fs/c2fs_write.c` and journal `c2fs_journal.c` (pure, `include/c2fs_rw.h`; whole metadata blocks logged, ordered data, commit block after a flush, checkpoint at half the log, freed blocks kept until the checkpoint, space reserved before any change), the orphan list and the `RECOVER` bit (format doc), a checker in C `c2fs_fsck.c` mirroring `tools/c2fs.py fsck` (which now replays a journal in memory), read-write VFS glue (one lock per volume, data through a 64 KiB buffer, a commit thread every 5 s, `c2fs_power_off` closes volumes cleanly before PSCI off), calls 72 `fsync`, 73 `sync`, 76 `link` (74, 75 kept for D6), `/bin/c2fsrw`. Tests: host `test_c2fs_rw` (2.33 million checks: three volumes against a model, 3,000 crash sequences with kept/lost/torn writes that must replay to a committed tree and check clean, recovered files grown and read as zeros, a hostile leaf, 3,000 damaged volumes changed by the writer, random allocation failures, a short write then grown), `test_c2fs_tool` runs the C fsck on planted problems (33 checks); boot `disk-c2fs-persist` (two boots), `-replay` (dirty power-off, then replay: fsync and sync survive), `-stress` (8 threads, 1,280 ops), `-full` (fill to ENOSPC and back), `-crash` (20 power cuts at boot, replayed and orphans finished, fsck each). Full suite on the Mac: `make test-host` green, 250 boot cases green. **Opus review**, fixed: overlapping leaf records overran the writer's table (format: records must not overlap; checked in C and the tool), half an operation could commit after an allocation failure (buffers made at mount; any failure after a change fails the volume), a truncate could commit its size without the orphan entry, fsync said yes after a failure (now EIO), a replay read error looked like the end of the log (now refuses the mount); nits (ENOMEM passed through rename, `link` to `name/` is ENOTDIR). The new tests found one more: old bytes past a file's size after a crash once it grew (growing zeroes the old last block and drops blocks past the size). **Mutation checks** (scratch copy): 32 D5 mutants, 31 caught, 1 equivalent (`c5-link-dir`: the writer refuses a directory with the same EISDIR); the 6 D4 mutants re-patterned for D5: 5 caught, 1 equivalent (`c4-next-chain-keys`: the leaf bound capped at the volume ends a loop with the same EIO). The script had skipped rebuilding the image for its new boot runner; fixed, and the four survivors it hid needed tests (`sync` alone, fsync after a failure). Open: test output shows commits and checkpoints of the last mount only.
- **Disk lane D6: /data at boot, packs on the disk, mount/umount** (2026-12-09, branch `claude/amazing-kepler-8b5120` on top of D5 5daeb2d, since merged into dev): the kernel mounts the first `c2o-data` partition (or `c2o.data=vdNpM`, or `none`) read-write at `/data` before init (`kernel/core/disk_boot.c`); `/packs` links to `/data/packs`; each installed pack is kept as `.store/<name>.c2pack` plus `.serials` (written `.new` + rename + sync) and installed again at boot in passes, checked again; stray trees removed, store files that will never load set aside as `.refused`; calls 74 `mount` and 75 `umount` (VFS `unmount` op for c2fs and empty ramfs; empty slots keep device numbers), `/dev/mounts`, `blk_claim` (one file system per device, no raw writers under it), `/bin/mount`, `umount`, `df`, `sync`. Tests: boot `disk-mnt-df`, `disk-mnt-busy`, `disk-mnt-cmds`, `disk-boot-data`, `disk-packs` (three boots); host `test_vfs_dev` checks `/dev/mounts`. Full suite on the Mac: `make test-host` green, `make test-k7` green, 255 boot cases green (`shell`, `k11a-stress-8cpu`, `k11b-timers-8cpu` timed out once while a second suite ran alongside, and passed alone). **Review** (Sonnet high), fixed: a mount became visible before its commit thread existed (an early umount freed it under them), an `EBUSY` from closing the volume would have kept a freed root in the table, `/data` could be unmounted from under the pack store (now pinned: `EBUSY`), unchecked trees under `/data/packs` survived, a stored pack that never loads was stuck, `/dev/mounts` took file system locks under the VFS lock, weak shell-output checks, user parsing of long paths. **Mutation checks** (scratch copy): 32 D6 mutants, 27 caught, 1 equivalent (`d6-ramfs-busy`: ramfs's node count already covers children), 4 not observable (`d6-root-refs`: a root reference only a concurrent sync holds; `d6-ebusy-map`: needs a leaked inode; `d6-passes`: the test packs come back in dependency order anyway; `d6-save-sync`: only a power cut right after an install shows it); `d6-slot-reuse` survived first and got a test (mounting 32 times). Open: no permission checks on mount/umount until users exist; 32 serial names at most, removed packs included; reloads rewrite every pack's files each boot.

- **U1, users and permissions in the kernel** (2026-12-23, decision 033, docs/modules/permissions.md): each process has an unchanging credential; owner/group/mode on every file operation, x to run a program, named privileges for packs, mounts, raw disks, the screen, urgent threads and other people's processes; the kernel says who sent each channel message; call 77 `getcred`, `spawnx` with `C2O_SPAWNX_CRED`, errors `EACCES`, `EPRIV`. Everything still starts as the system user until logins (U2). Security review (Sonnet, high): ten findings, none in the core rules, all fixed. Host `test_cred` (2,000,000 questions against a model), `test_vfs_perm` (300,000 random operations against a shadow tree); 82 mutants, 81 caught, 1 changes nothing; boot `permissions`, `permissions-1cpu`; all 302 boot cases pass (5 after correcting one outdated expectation, 3 that timed out on a busy Mac when run again).
- **G8, the window protocol** (2026-12-23, decision 030, docs/modules/window-protocol.md): c2o-win version 1, the messages between programs and the window server, with an encoder and decoder that check everything one record can show (`user/lib/win`). Opus review: memory-safe; its protocol findings settled before anything uses it. Host `test_win_codec` 5,053,599 checks, with 600,000 fuzz packets. The window server (G9) uses it.
- **U0, passwords and accounts** (2026-12-23, decision 032, docs/modules/auth.md): c2o-auth in `user/lib/auth`: Argon2id, the user database (uids never given twice), login delays and locks, the audit log. Pure and host-tested (about 7 million checks, 1.6 million mutated inputs); reviewed twice (Sonnet, high), all findings fixed. Nothing uses it yet: U2 builds the login service on it and has to keep the list "What U2 must do".
- **N0, the network core** (approved system services plan; decision 031, docs/modules/net.md): packet buffers, ARP, IPv4, ICMP, UDP, routes and loopback as pure code under `kernel/net/core`, with a simulated link, a fuzzer and a tcpdump check. Host only; not in the kernel image until N1. Opus review in two rounds (16 findings, all fixed and tested), 123 mutants, 118 caught, 5 equivalent.
- **N1, first packets** (2026-12-23, decision 034, docs/modules/net.md): a virtio-net driver (MMIO legacy and modern, PCI, INTx and MSI-X; MAC, STATUS, MTU), the N0 core in the kernel behind a sleeping lock and one urgent thread, sockets as file descriptors for UDP and ICMP echo (calls 78-85, errors -35 to -47), `c2o.net=`, `/bin/ping`, `/bin/netinfo`, `/bin/nettest`. `small-ram` moved from 9 to 10 MiB. Opus review (no memory or privilege hole, 9 findings) fixed 2026-12-24: the pool charges what the heap really gives up (`kmalloc_share`), every queue keeps room for one full datagram, 96 sockets per user, errors behind a batch stay in the socket, `c2o.net=` all or nothing, a cable bounce is noticed. Boot cases `net-*` (23, plus 3 under HVF); 54 more mutants, 53 caught. Second pass (3 findings, 2026-12-24): a datagram waits for ARP whole and arriving fragments are packed, so 65,507 bytes pass at every MTU even with a 1 MiB pool; a cable bounce is one core call that never shows the interface down, limited to one a second for a device that never stops; tests for the shared queue room on reading and, in boot, for each queue's minimum; 46 more mutants, 44 caught.
- **N2a, TCP in the network core** (2026-12-24, decision 036, docs/modules/net.md "TCP (N2a)"): the whole protocol as pure code with host tests. Reviewed twice (2026-12-24), findings fixed; owners' limits are in the core.
- **N2b, TCP for programs** (2026-12-24, decision 037, docs/modules/net.md "TCP sockets"): stream sockets on calls 78-85 and the new 86-88 (`listen`, `accept`, `shutdown`), errors -48 to -51, deadlines, `/bin/nc`, `/bin/tcptest`; TCP is always built in and gets 1/16 of the memory (28 MiB at most); the boot archive's pages go back file by file, so 10 MiB have room again. Host tests run the kernel's socket files with threads; 16 boot cases `net-tcp-*`. Reviewed 2026-12-25, seven findings fixed. **Next: N3** (`netd`, names).

## Done, latest
- **The one command `c2o`, first part** (2026-12-25, decision 038, docs/modules/commands.md): `/bin/c2o` with `net`, `net ping`, `net connect`, `net listen`, `disk`, `disk mount|unmount|sync`, `packs`, `packs install|remove`, `version`, `help`; `--json` for net, disk, packs, version. The eight programs `nc ping netinfo df hub mount umount sync` are gone: links to it, which take and print what they did. The library c2o-cmd (user/lib/cmd): table, parser, "did you mean", help, one form of error with the plan's exit codes, `[y/N]`, columns, JSON, cleaned text. The startup archive holds links (entry type 3, version 2). Host tests and a fuzzer (`make test-cmd`), boot cases `typed-*`. **Next:** the plan's spec files and completion; later parts with what they need (`update`, `set`, `programs`, `logs`, `power`); names for HOST with N3.
- **A rare hang fixed** (2026-12-25): `kmutex_unlock` frees the lock and then looks who waits. Under QEMU's emulation the look could come first, so a sleeper was missed and everything that needed that lock stood still, all CPUs idle. Seen for weeks as timeouts of `k11b-channels`, `k9-all-8cpu` and `k11a-stress-8cpu` and put down to a busy Mac. A full barrier between the two; 60 runs of the 8-CPU channel test without a hang, 1 in 2 to 7 before.
- **Kernel copies in words** (2026-12-24): `memcpy`, `memmove`, `memset` and `memcmp` in kernel/lib/string.c take 32 bytes a step instead of one; host `test_kstring` (every length to 200 at every alignment, overlaps, page edges; 20 mutants, those that change behaviour all caught). Programs' own copies in user/lib/lib.c are still by byte.
- **Timer jitter fixed** (2026-12-24): since the initfs gives its pages back it was no longer in the walk of random.c, which then stayed in the caches: machines without a better source often started weak. The early walk reads across it again, and the link checks that it follows the read-only data.
- **G9.4 done: the pointer and the keyboard** (2026-12-24, docs/modules/window-server.md "The pointer and the keyboard"; decision 035 "Choices in G9.4"). `desk` takes every device in `/dev/input` for the server; the console gets nothing of what is typed on the desktop and has its keyboard back however that ends, also when the server hangs (its second thread ends it after 4 s without a look at waiting input). Focus follows the press (with a pointer nobody has the keyboard before one; events of all devices in the order of their time; modifiers only for who has the keyboard), the pointer stays with a window while a button is held, `POINTER_CAPTURE`, serials, clicks, wheel, keys with text (US) and repeat, the state page, 19 own pointer shapes and programs' pictures drawn into the frame. **The way out, Ctrl+Alt+Backspace held for a second, is temporary (question 2 of the plan).** Kernel: `INPUT_INFO` says which lock keys are on; `ws.h` got `ws_sys.device` for it. Under the hypervisor a key is with its program in 0.1 ms, the pointer's first move after a rest on the screen in 0.2 (without `pace_hurry` 2 to 3.5, p95 12), steady movement within one frame (16.4 at most). Open: K5's other half (which keys are held after lost events), keyboards plugged in later (the kernel finds devices only at boot), a press doesn't raise a window (G9.5), pointer speed.
- **G9.3 done: many windows, damage, pace** (2026-12-24, docs/modules/window-server.md "Many windows"; decision 035 "Choices in G9.3"), with kernel request K3 first (FLUSH copies whole words: 1920x1080 in 0.3 ms instead of 2.4). Only what changed and can be seen is drawn (16 boxes, bands from the top down), ARGB is blended, other sizes are shown by the nearest pixel, frames come at 60 Hz from an urgent thread and `FRAME` is answered. p95 of a frame under the hypervisor: 0.09 ms for a part of one of three windows and 0.64 for a whole new 1920x1080 screen (budgets 2 and 5; up to 8 times as long on a Mac that is otherwise idle). K4 isn't needed for time. What programs can make a frame cost has a real limit since the review (at most 256 layers and 8 screens' worth of see-through area, a share for each program; page, "What a frame may cost"): the worst scene found takes 10 ms at 1280x800. `scene_order` is there for G9.5. Open: a program whose window can't be seen is still told to draw 60 times a second (for G9.5, minimised); the first frame after a rest waits for its time; blending in linear light and smoothing (G9.7). G9.4 and G9.6 can start.
- **G9.2, programs that misbehave: done** (2026-12-24, decision 035, docs/modules/window-server.md): turns limited in time (2 ms) and bytes besides packets, fair when time is up; 4 connections a process, none without a waiting `HELLO`, dead ones make room; limits over all programs that leave each its share; an event queue of 1,024 events or 128 KiB that joins moves and states; pings after input and `silent`; a process that is gone while its channel is held; descriptors closed on a second thread. Host `test_ws_out` and `test_ws_bad` (300,000 packets of whole sessions beside a good program), boot `g9-bad-*` with `/bin/winbad` in an image of its own. Open: a machine without memory ends the server when it touches a new page (kernel: reserve pages); four processes can take all of the kernel's messages (K11b).
- **G9, the window server, step G9.1 done** (2026-12-24, decision 035, docs/modules/window-server.md; steps in research/g9-window-server/RESEARCH.md): `desk` starts `/bin/winserver` as a service user and programs without privileges, and one program's picture is on the screen in a window. `ws.h` is the contract for the next steps, settled after a review: objects in slots that never move, ids never accepted again, pools and buffers that outlive their neighbours, every request of G9.2 to G9.7 checked, kept or passed on, a table of who builds what. A buffer is released once no surface has it. Programs and the server can't read the console any more; Ctrl-C lets the server end in order. The program library `win_client.c`, `/bin/winhello`, `/bin/wintest`, one heap for paint, textdemo and what follows. Then the contract was closed before several build on it: what is at a point (`scene_at`, `scene.frame.hit`), the calls of `seat.c` (focus, taking the pointer, "did the user do that") as stubs, `ws_pressed`, `ids_held` for limits; `CONFIGURE` serials are counted for each surface; `desk` ends in a second even with a stuck server; the session's random test checks against a model. One kernel change: `TTY_FOREGROUND` needs a descriptor open for reading. **`ws.h` is frozen.** Open: input stays with the console until G9.4; `/bin` has little room left on 10 MiB.

- **G7, the text library c2o-text** (approved with the desktop plan; steps in research/g7-text/RESEARCH.md, decision 029, docs/modules/text.md). **T1 done**: a font reader for untrusted TrueType fonts, tried on Inter 4.1 and JetBrains Mono 2.304. **T2 done**: variable fonts (weight, optical size), every advance equal to JetBrains Mono's static files. **T4 done**: line breaking and grapheme clusters, all of Unicode 18.0.0's test lines pass. **T5 done**: right-to-left text, the same. **T3 done**: shaping (kerning, ligatures, marks) from GSUB and GPOS, work per run bounded; Opus review fixed. **T6 done**: layout (lines shaped alone, both directions, ellipsis, hit testing, selection), a glyph cache, `/bin/textdemo` on the screen (`make FONT_DIR=<dir>` packs the fonts; development builds carry small test fonts); tested against a slow model, fuzzed, work and memory bounded; the small-RAM boot cases moved to 10 MiB. Reviewed by Opus and Sonnet, fixed; merged into dev 2026-12-24 (b616936).
- **G-utm part 1: PCIe + virtio-pci for UTM** (brief approved by Lao 2026-12-09, decision 028; branch `claude/g-utm-pci`, session `disk`). **P0 merged into dev (320f6d7)**: the device tree reads PCI host bridges (`fdt_pci_windows`, `fdt_pci_bus_range`, `fdt_pci_intx`, `fdt_pci_msi`), tested against QEMU's ITS and GICv2m trees and hand-made ones, fuzzed; Sonnet review fixed; 31 mutants, all caught. `virt-v2m.dtb` needs QEMU's new `msi=` option: an older QEMU on CI skips that tree. P1: the PCI core (bus 0 scanned, BARs sized and placed by C2O, memory decoding, capability lists), the ECAM driver called from `kmain`, register bits measured against QEMU (`pci-observe`, CLEANROOM.md); host `test_pci`, 9 boot cases, HVF by hand; Opus review fixed; 38 mutants all caught. docs/modules/pci.md. **P1 merged into dev (29e9b18).** P2: bridges (bus numbers depth first, stale numbers cleared, windows bottom up and placed top down, bridge registers written or closed), type 1 registers measured (`bridge-observe`, CLEANROOM.md); host `test_pci` about 49M checks (bridge-routing model, 20,000 random trees, forwarding checked end to end), boot `pci-bridge`, `pci-bridge-buses`; Opus review fixed; 45 mutants all caught. **P2 merged into dev (a69275d).** P3: virtio over PCI with INTx (virtio core behind `struct virtio_ops`, modern virtio-pci transport, bus mastering, shared INTx lines routed through bridges, devices on the heap); measured by `intx-observe` (CLEANROOM.md); host `test_pci` about 50M checks; boot `virtio-pci.sh` runs every driver over PCI; Opus review fixed; 277 boot cases. **P3 merged into dev (5904c80).** P4: MSI-X through GICv2m (a vector for the configuration and each queue, else one for all, else INTx; SPIs given out under `pci_lock`, never returned), measured by `msix-observe` (CLEANROOM.md); host `test_pci` 51,361,177 checks; 17 new boot cases (294 in all); every virtio driver also run under HVF on MSI-X; Opus review fixed; 54 mutants all caught. **P4 merged into dev.** **P5 done (2026-12-23): C2O boots in UTM 5.0.9** to the shell with screen, disk and RNG on MSI-X (docs/modules/pci.md, "In UTM"); the boot timer self-test no longer panics on a slow host (`timer_check`, host test `test_timercheck`). G-utm part 2 (USB) is parked.
- dev also holds the website session's commits, which Lao hasn't cleared for
  publishing; main gets kernel commits by cherry-pick.

## Next

After the lanes above are reviewed, booted and merged:

- Windows (popups and scale, G9.7 and G9.8) and restart (G9.9); then the toolkit.
- Logins and the `admin` command (U2, U3); the network service; IPv6.
- TLS in use, then the update system (`c2o update`, two system slots).
- Windows threads (W4); Mac processes and signals (M4).
- A settings store, kernel statistics and a shell language.
- Before the first real support pack: a streaming install (packs over 4 MiB),
  the release key (made offline by Lao) and the index `serial`/`expires`
  (website, schema 2). The highest serials are already kept on `/data`.

## Open questions

For Lao (research/g9-window-server/RESEARCH.md, section 10):

- May the two fonts (Inter, JetBrains Mono, with their licences) go into the
  repository and every build? A normal build has none today.
- Is Ctrl+Alt+Backspace, held for a second, the final way out of the desktop?
- Should the desktop start by itself, or only when `desk` is typed?

## Repo

- Public: https://github.com/LAOUUUUU/C2O (`main` + `dev`), commits as the
  GitHub no-reply address. The old code lives in the private `LAOUUUUU/MacxOS`.
- Licence: PolyForm Noncommercial 1.0.0 (2026-12-02), so the code is
  source-available.
- Builds run on the Mac; the build box is set in `tools/box.conf` (not
  committed).

## Tech debt

Most items were written when that milestone finished.

- `c2o`: a start takes 5 to 7 us longer than one of the small programs it replaced (33 us for 28): exec copies every page of the file first (accepted, decision 038; later: exec maps pages on first touch). `user/c2o/c2o.ld`'s layout would save about 8 KiB in the image for each of the other programs, too. HOST is an address only until N3.
- N2b: the Internet checksum goes two bytes at a time (N5); QEMU's user network takes one frame at a time, which limits TCP to about 800 Mbit/s without segmentation offload (N5); no per-process limit for TCP sockets; every wake-up of a socket wakes all who wait on it.
- N2a: urgent data not supported, no pacing, no undo of needless reductions, no path MTU cache or upward probing, `NET_TCP_IW` 10 is RFC 6928's (Experimental), kept on purpose.
- N0, N1: no PMTU cache for UDP, whose DF is never set; no offloads and one interrupt per frame while the net thread runs (N5); a dead network device stays dead; programs' output copies the whole datagram once; no DHCP, so a real network needs `c2o.net=` (netd); not yet built or run on Linux; a 1514-byte frame costs a whole page (a heap class of about 2 KiB that fits twice would halve that); a largest datagram needs up to 435 KiB of the pool for a moment when it leaves in fragments, so a small pool that is mostly full refuses it (`ENOMEM`).
- **`ls` shows 0 bytes for files on 9P** (`/host`): `p_readdir` gives size 0,
  since a `Treaddir` entry has none, and asking per entry would cost round
  trips. A fix belongs in the shell's `ls` (stat each file), or listings must
  say that the size is unknown. `stat` is right.
- **The smallest machine is 10 MiB.** Since 2026-12-24 the archive's pages are
  given back once it is unpacked (`pmm_give`, 2.6 MiB), but while unpacking
  both copies are there, and at 9 MiB that runs out. Fix: give pages back as
  the files are copied. Fonts packed with `FONT_DIR` (1.2 MB) need about
  2.4 MB more until then.
- Mac (M2): dyld maps `/usr/lib/<name>` only (no `@rpath`, frameworks,
  re-exports, `dlopen`, TLV, opcode tables: M3); the program's slide is
  fixed and dyld's cycles through 16 places, and `getentropy` needs RNDR
  (EIO otherwise), not yet switched to K10's CSPRNG; `pread` is seek-read-seek (needs a native positioned
  read before K9's threads share fds); no Darwin path overlay (K10);
  stdout is always line-buffered (no `isatty` yet); the Mac boot cases
  can't check that every page comes back (installed pack files stay in the
  RAM file system); the shell prints a BADSYS kill as `exited with -130`.
- K10: no
  settable clock (needs privileges) and no EL0 counter reads (KP9: an arch
  Request); the wall clock is whole seconds at boot; virtio-rng is asked
  once at boot (no periodic refill yet; RNDR reseeds every 5 minutes);
  no seed file (needs the disk); interrupt timings aren't mixed in;
  Windows names of 255 UTF-16 units can exceed 255 bytes; NFC/NFD names
  differ (unlike APFS); a working directory follows its path string, not
  the directory; mount points and overlay prefixes match their exact
  spelling (also on folding mounts); per-process EL0 PAuth keys and stack
  randomisation still to come; mounts can't be undone.
- M1: static Mach-O only (dyld, the Darwin start-up stack and TPIDRRO_EL0
  come in M2 on K8's hooks); the Mac boot cases can't check that every
  page comes back (installed pack files stay in the RAM file system); the
  shell prints a BADSYS kill as `exited with -130`.
- Panic QR: the CoreImage oracle
  exists only on macOS (elsewhere the boot cases check the printed URL, and
  `test_qr` still runs the golden symbols).
- K11a: no copy-on-write mappings of an object, no resizing, no names in
  the kernel; no shared futexes (K9's waits are private to a process);
  `vm_stats` open to any pid until users exist; the page array is one
  `kmalloc` (a 256 MiB object needs a 1 MiB contiguous block).
- K9: signals not queued, no
  stop/continue, process groups or console Ctrl-C; interrupted calls
  don't restart; no close-on-exec; futexes private to a process (shared
  ones with K11a); user I/O copies through a kernel buffer; 64 KiB per
  pipe; the kernel stack-slot tables grow with the most threads ever live.
  The old K8 mutation harness (`k8_mutate.py`) has 3 anchors K9 removed
  (`ops-version`, `vfs-io-no-prefault`, `ua-file-in-vfs`): they now report
  BADMUT; `k9_mutate.py` covers those spots.
- K8 part b: file mappings are private copies (no shared mappings, no page
  cache); the view window means a big exec briefly holds the whole file in
  RAM. (K9 added the address-space lock and guard-hit reports.)
- K8 part a: packs from before API 2 must be rebuilt. (K10 made
  placement random.)
- G10 host part: the per-pixel composite is double precision and scalar
  (about five times the plan's glass budget for a sidebar); the floor is
  recomputed for the whole region every frame (no per-tile reuse); the
  reach is a safe bound about 1.5 times the measured support (so a
  larger backdrop than needed is recomposed, and a mutation shaving a reach
  term can't be caught); the
  blur is sized in device pixels (half as wide in logical pixels at scale
  2); no drop shadow, no pointer-following rim; starting values not yet
  tuned by eye on a real screen; not linked into any program until the
  window server (G9).
- G6: no dashes, hairlines or mipmapped downscaling; bilinear sampling and
  the non-src-over blend modes are scalar (no NEON); one thread; coverage is
  exact only for outlines that don't overlap themselves inside one pixel;
  paths are capped at 4M points.
- W0: `pe.c` doesn't read the load configuration, resources, debug data or
  certificates; only lld-link images were checked against the oracle (no
  Microsoft-linked image yet); raw data offsets must be file-aligned
  (packers may break that); the ARM64X/ARM64EC fixtures have no load config;
  `__chkstk` is assembled but not executed until W1.
- W1: only ntdll imports; one thread; a static 16 KiB TLS block (its
  alignment unchecked); images whose `SizeOfImage` is past the kernel
  heap's largest block (about 4 MiB) fail with ENOMEM (laid out whole for
  fixup and binding); the kernel slides only upward, so images linked
  above 0x700000000000 are refused (ask k8 for downward slides); a moved
  image's header keeps its old `ImageBase`; delay-load and bound imports
  unbound; the SVC check is by address only (each new call must check its
  arguments as if called directly); no user program can see a 32-bit exit
  value yet; `tests/boot/run.sh` removes its log folder before sourcing
  `cases.d` (win.sh makes its own; one-line fix for k8).
- K8 part a: the program file is read whole (4 MiB) and every page is
  committed at exec (part b); placement is deterministic (no CSPRNG); one
  thread per process, so `thread_start`/`thread_exit` run once; packs from
  before API 2 must be rebuilt.
- G4: no colours on the console (escape sequences skipped), no scrollback,
  one keyboard layout (US), arrow keys type nothing; under a flood of output
  the screen catches up a few ticks later.
- G1-G3: one primary display and one scanout; no EDID; the frame is
  physically contiguous (a resize past it can fail on fragmented memory);
  `display_flush` sleeps (the G4 console flushes from its own thread); the cursor
  move waits for its answer; one kernel input queue for all devices (G5
  splits it); no USB input yet (parked);
  the input scripts wait a fixed 0.3 s after sending events.
- K7: modules import kernel functions only (no module-to-module exports,
  no kernel data); veneers have no BTI landing pad (BTI is off
  kernel-wide); module pages keep a RW alias in the linear map (W^X per
  address, as for user pages); format probes run under the registry
  spinlock; packs are read whole (4 MiB at most); the highest-serial table
  keeps every name ever seen (32 at most; on `/data` since D6, else in RAM);
  `mkpack.py`'s Python Ed25519 is not constant-time (`--openssl` exists);
  the index needs `serial` and `expires` (schema 2) before the first
  release, for the website session. Not in K7 (Mac/Windows asks): path
  overlays, case-insensitive mounts, personality hooks, post-map fixups,
  mmap, threads, signals.
- K6: no general
  redirection in the shell (zombies handed to the shell while it waits for
  typing are reaped at the next command); exec reads the whole program into
  one heap block (4 MiB max); the initfs archive stays in the kernel image;
  one global VFS lock; a failed copy after a console line is taken would
  lose it. (Links, owners, permissions, `dup2`, pipes and signals came with
  K9, K10 and U1.)
- K5: no fork (K9 adds threads, signals and kill from outside). (PAN is
  on since the hardening work; the registries got their lock in K7.) An ELF
  without a C2O note is refused.
- PL011 baud rate isn't set (needs the clock from the DTB); fine on QEMU.
- Device interrupts (SPIs) all go to CPU 0; no balancing.
- One global run queue and lock; no tickless idle (idle CPUs tick at
  100 Hz; K11b: the sleep queue is a sorted list, an insert walks it with
  interrupts off); at most 8 CPUs; a thread that is never joined keeps its stack.
- DTB and kernel must be in RAM 1-2 GiB at boot (boot tables).
- Hardening (decision 008): the PAuth keys come from RNDR, the DTB's seeds
  and the counter; where only the counter exists they are guessable (the
  boot line says "weak"): K10's CSPRNG. One kernel key for the boot and all
  threads (per-thread keys later); EL0 has one per-boot key, no per-process
  keys or B/data keys until arm64e; `cpu_switch` contexts and trap frames
  (saved ELR) are not signed. No BTI (needs the GP bit on kernel text in
  `vm.c`, landing pads in assembly and K7 veneers, GP on module text).
  `fdt_reg` translates at most 2 address cells per level (no PCI).
- fdt_find_compatible restarts from the top each call (fine at DTB sizes).
