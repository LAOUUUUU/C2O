# Mac .app, Linux and bare-metal Apple Silicon

Research pass 2026-11-30. This is research, not legal advice. Items marked
*unverified* need checking before code.

## Mac apps
- Mach-O headers in Apple's open source carry APSL 2.0; newer XNU files carry
  APPLE_OSREFERENCE. Asahi's rule, adopted here: APSL code may be read as a
  reference, never copied. https://asahilinux.org/copyright
- dyld source: https://github.com/apple-oss-distributions/dyld (APSL 2.0).
- arm64e pointer authentication ABI:
  https://clang.llvm.org/docs/PointerAuthentication.html
- *Unverified*: two-level namespace, code signature blob, chained-fixups
  layout. Learn from public docs and our own test binaries.
- Darling (GPL-3, scope reference only): Mach-O loader + `darlingserver`
  implementing Mach IPC and Darwin syscalls; Mach traps use negative numbers.
  https://docs.darlinghq.org/internals/basics/system-call-emulation.html
- Open pieces: swift-corelibs-foundation (Apache-2.0), Swift runtime,
  CF-Lite. Closed: AppKit, SwiftUI, Metal.
- Apple's SLA ties macOS to Apple hardware; no ruling found on clean-room
  reimplementation of macOS APIs. Open legal question.
- Realistic scope: console + Foundation subset first; AppKit-level apps are
  the largest single job.

## Linux programs
- Same pattern everywhere: a per-process personality that routes syscalls.
  - WSL1 pico processes: https://learn.microsoft.com/archive/blogs/wsl/pico-process-overview
  - FreeBSD Linuxulator (arm64 static/dynamic since ~2019).
  - gVisor (user-space kernel): https://gvisor.dev/docs/user_guide/compatibility/
  - illumos LX: https://smartos.org/man/7/lx
- Hard parts: futex/clone, signals and rt_sigreturn, epoll, /proc, ptrace,
  io_uring.
- AArch64 numbers from asm-generic unistd.h (check before use): read 63,
  write 64, openat 56, close 57, mmap 222, clone 220, exit 93, exit_group 94,
  futex 98, execve 221, clock_gettime 113, getrandom 278.
- Dynamic binaries: PT_INTERP, auxv (AT_SYSINFO_EHDR = vDSO base,
  https://man7.org/linux/man-pages/man7/vdso.7.html), TLS via tpidr_el0
  (Arm aaelf64 psABI).
- GUI: Wayland, not X11. Minimum: wl_display, wl_registry, wl_compositor,
  wl_shm, xdg_shell.

## Bare-metal Apple Silicon
- Asahi: M1/M2 mature, M3 basic (GPU unfinished), M4/M5 early (Nov 2026).
- Asahi is moving from MIT to GPL-2.0-or-later (announced Nov 2026); use docs
  for facts only.
- Boot chain: Apple firmware, then our own stage loader in place of m1n1.
  It parses the Apple Device Tree (ADT). https://github.com/AsahiLinux/m1n1
- Devices: AIC interrupt controller (`apple,t8103-aic`), DART IOMMU, SART (DMA
  filter, needed by NVMe), ANS NVMe with its NVMMU. *Unverified*: DCP display,
  SPI/MTP keyboard and trackpad.
- Asahi policy, adopted: probing and tracing are fine; disassembling GPU
  userspace binaries is not; leaked material is forbidden.

## Milestones (recommended)
1. Static Mach-O console binary + a few Mach traps / libSystem entries.
2. Darwin personality grows by test list; dyld-like loader.
3. ObjC runtime + Foundation subset; then AppKit subset.
4. Linux: static, then dynamic, then Wayland.
5. Bare metal M1/M2 last.
