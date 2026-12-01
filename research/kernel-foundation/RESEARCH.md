# Research: C2O kernel foundation (milestones K1-K7)
**Date:** 2026-11-30
**Status:** Complete, waiting for Lao's approval
**Researcher:** Claude Code

## Question
How should the fresh C2O kernel be built, booted and tested, and how should
it be shaped so that Mac, Windows and Linux programs can plug in later
without a rewrite?

## Context
Phase 2 of [docs/roadmap.md](../../docs/roadmap.md). Lao chose to start fresh
(no code from MacxOS), so this brief also decides what the old design got
right and should be redone the same way, and what should change. Choices
here (toolchain, image format, how system calls are routed) are expensive to
change later.

## Findings

### Internal
- `~/C2O` has docs and research only, no code.
- [docs/LESSONS-from-MacxOS.md](../../docs/LESSONS-from-MacxOS.md): HVF needs
  cache maintenance after copying code and plain LDR/STR for MMIO; HVF only
  offers GICv3; threads made during driver start never ran; a shared static
  syscall buffer broke under SMP.
- The old MacxOS brief (`~/Documents/MacxOS/research/kernel-boot`, Lao's own
  project) settled on Clang + LLD, a raw arm64 Image with our own header,
  and an EL2-to-EL1 drop. That worked and is kept. What changes: the old
  kernel moved to the high half, GICv3 and SMP-safe locks only in milestones
  3-4, and some of that was painful to retrofit. C2O starts with all three.
- Machines (checked 2026-11-30):
  - minipc: Clang 21.1.8, LLD 21.1.8, QEMU 10.2.1, 20 cores, 343 GB free.
  - Mac: Apple M3, macOS 27.2.1, QEMU 11.1.3 (Homebrew).

### External
- **Releases:** QEMU 11.1.0 (2026-08-11) is the current stable line;
  Homebrew has 11.1.3. LLVM 23.1.6 (2026-11-17) is the newest LLVM.
- **QEMU 11.1 + HVF:** the `hvf` accelerator now supports Apple's in-kernel
  vGIC and nested virtualization. Nested virt (EL2 in the guest) needs
  macOS 15+ and reportedly M3 or later; it is nVHE only. Lao's Mac is an M3
  on macOS 27, so we can boot at EL2 under HVF and test the EL2-to-EL1 drop
  on real Apple hardware, not only under TCG.
- **HVF limits:** only simple load/store MMIO is emulated (no ISV-less
  accesses such as LDP/STP); cache maintenance on MMIO is ignored.
- **arm64 boot protocol:** 64-byte Image header, `ARM\x64` magic at offset
  56, x0 = DTB. QEMU, U-Boot, UEFI shims and Apple Silicon chainloaders all
  speak it.
- **How each OS's programs enter the kernel:**

  | ABI | Instruction | Number in | Args | Source quality |
  |---|---|---|---|---|
  | Linux | `svc #0` | x8 | x0-x5 | man syscall(2) |
  | Darwin | `svc #0x80` | x16 (negative = Mach trap) | x0-x7 | Go runtime, xnu mirror |
  | Windows NT | `svc` | w8 | x0-x7 | third-party write-ups only |

  The Darwin error convention (carry flag) is not yet confirmed.
- **Windows system call numbers change with every Windows build.** Real
  programs call `ntdll.dll` exports, never raw numbers. So C2O ships its own
  ntdll, and the NT personality's call numbers are C2O's own choice. Darwin
  is similar: programs go through libSystem, though some (Go) use raw calls.
- **Personality references:**
  - FreeBSD: the image activator sets `p_sysent` (a `sysentvec` table) at
    exec, chosen by binary type.
  - Linux: `personality(2)` is a per-process execution domain.
  - WSL1: the NT kernel sees a pico process and hands every system call to
    the registered pico provider.
  - All three pick the ABI once, at exec, from the binary, and keep it on the
    process.
- **Apple M3 bare metal:** Asahi added base M3 (t8122) in September 2026;
  display, NVMe and GPU are still in progress there. Bare-metal M3 is
  possible but late (phase 9).

### Lao's design goal (2026-11-30): a light base and a Hub
Lao: the OS must be "super lightweight", and a **hub program** installs
support for .exe, Linux files, Mac files "and anything else we might add
like drivers". So nothing foreign is built in: the base system is the
kernel, the native C2O personality, ELF, the window server and core apps.
Everything else is a **support pack** installed from the Hub.

How other systems split this (for shape, not code):
- Linux and FreeBSD load kernel modules at run time (`binfmt_misc`,
  `linux.ko` for FreeBSD's Linux layer is a loadable module).
- WSL1 keeps a small kernel hook (the pico provider) and puts the rest in
  ordinary files.
- Darling and Wine put almost everything in user space: libraries plus a
  helper server.

## Sources
| Source | URL | Key takeaway |
|---|---|---|
| QEMU 11.1.0 release | https://www.qemu.org/2026/08/11/qemu-11-1-0/ | hvf gains vGIC + nested virt |
| Homebrew qemu | https://formulae.brew.sh/formula/qemu | 11.1.3 current |
| LLVM | https://llvm.org/ | 23.1.6 newest (2026-11-17) |
| Apple Hypervisor updates | https://developer.apple.com/documentation/updates/hypervisor.md | vGIC, EL2 added June 2024 |
| QEMU hvf vGIC/nested patches | https://patchew.org/QEMU/20260316130642.13246-1-mohamed@unpredictable.fr | nVHE only, kernel-irqchip=on |
| hvf cache ops on MMIO | https://lore.kernel.org/qemu-devel/20211025191349.52992-1-agraf@csgraf.de/T/ | cache ops on MMIO ignored |
| Booting AArch64 Linux | https://docs.kernel.org/arch/arm64/booting.html | Image header, x0 = DTB |
| QEMU virt docs | https://www.qemu.org/docs/master/system/arm/virt.html | only RAM/flash fixed; read the DTB |
| syscall(2) | https://man.archlinux.org/man/syscall.2.en | Linux arm64: svc #0, x8 |
| Go runtime darwin/arm64 | https://go.googlesource.com/go/+/e3869a6b65bb0f95dac7eca3d86055160b12589f/src/runtime/sys_darwin_arm64.s | Darwin: svc #0x80, x16 |
| Raymond Chen on ARM64 svc | https://devblogs.microsoft.com/oldnewthing/20220726-00/?p=106898 | svc immediate is free for the OS |
| FreeBSD sysentvec | https://lists.freebsd.org/pipermail/freebsd-arch/2016-March/017725.html | ABI table chosen at exec |
| personality(2) | https://man7.org/linux/man-pages/man2/personality.2.html | per-process execution domain |
| WSL system calls | https://learn.microsoft.com/archive/blogs/wsl/wsl-system-calls | pico provider gets every call |
| Asahi M3 support | https://asahilinux.org/docs/platform/feature-support/m3/ | M3 basic, display/NVMe/GPU WIP |

## Recommendation
1. **Toolchain:** Clang + LLD 21 from Ubuntu on the minipc, target
   `aarch64-none-elf`, plain Make. LLVM 23 brings nothing the kernel needs;
   revisit when the Objective-C frameworks start.
2. **Image:** link an ELF (kept for GDB), `objcopy` to `build/c2o.img` with
   our own arm64 Image header. `start.S` drops EL2 to EL1.
3. **From day one, not retrofitted:**
   - hardware from the DTB (no hard-coded UART address beyond the earliest
     print);
   - GICv3 first, GICv2 later if ever needed;
   - kernel in the high half, MMU on early;
   - SMP-safe ticket locks with ranks, per-CPU data;
   - MMIO only through `mmio_read32/write32` (inline-asm LDR/STR);
   - `sync_icache(addr, len)` called by every loader.
4. **Personalities (the core design):**
   - `struct personality { name; svc_imm; nr_reg; dispatch(frame); }` on
     every process. The binary loader sets it once at exec (FreeBSD style).
   - The SVC handler reads the immediate from ESR_EL1 and checks it against
     the process's personality: a mismatch kills the process instead of
     running the wrong ABI.
   - Native C2O ABI: `svc #0xC2`, number in x8, args x0-x5. Its own
     immediate never collides with Linux (#0) or Darwin (#0x80).
   - K5 ships only the native personality, plus a test personality that
     proves two tables can coexist. Darwin, NT and Linux register their
     tables in later phases.
5. **Binary formats:**
   - `struct binfmt { name; probe(head, len); load(file, image) }`, kept in a
     registry and tried in order.
   - ELF (`7F 'ELF'`) goes in at K5. Mach-O (`FEEDFACF`, fat `CAFEBABE`) and
     PE (`MZ`, then `PE\0\0`) register later.
   - The probe step is shared with the format registry from phase 7.
6. **Milestones:**

   | # | What |
   |---|---|
   | K1 | Boot, serial "Hello from C2O", DTB reader, Image header, C++ global constructors, EL2-to-EL1 drop |
   | K2 | Exception vectors and fault reports, GICv3, timer, PSCI power-off |
   | K3 | Page allocator, MMU (W^X, high half, null guard) |
   | K4 | Kernel threads, scheduler, SMP on all cores |
   | K5 | EL0 processes, personality table, native syscalls, ELF via binfmt |
   | K6 | VFS, RAM disk, console input, a shell |
   | K7 | Loadable modules, signed `.c2pack` packs, the `hub` command |

   Each milestone is merged into `main` when its tests pass.
7. **Support packs and the Hub (Lao's goal):**
   - A pack is one signed file (`.c2pack`: a header, a manifest, then files)
     that holds:
     - a small **kernel module**: the personality table and/or binary loader
       and/or driver, registered through the same `personality` and
       `binfmt` registries as built-in ones;
     - the **user-space part**, which is most of it: for example Windows
       Support = our ntdll/kernel32/user32 + msiexec; Mac Support = libSystem
       + Foundation/AppKit; Linux Support = the vDSO + a Wayland bridge; the
       x86-64 translator is its own pack that Windows and Mac packs depend on.
   - Packs are signed with Ed25519; the kernel refuses an unsigned module.
     Removing a pack unloads its module once no process uses it.
   - **The Hub** is a native app (plus a `hub` command): browse, install,
     update and remove packs, with categories for compatibility, drivers,
     file formats and apps. Packs come from getc2o.com.
   - The base image stays small: the same kernel, nothing foreign loaded
     until a pack asks for it. Double-clicking an `.exe` with no Windows
     Support installed opens the Hub on that pack.
   - Order: the registries exist from K5 (built-in entries only); **K7** adds
     loadable modules, the pack format and signing, and the `hub` command
     (the GUI Hub follows once the window server exists). The Mac and Windows
     tracks then ship as packs from their first milestone.
8. **Workflow:**
   - Edit on the Mac in `~/C2O`.
   - `tools/box.sh <target>` rsyncs to `/root/c2o-work` on the minipc and
     runs make there.
   - A bare repo `/srv/git/c2o.git` on the box is the `minipc` remote.
   - `tools/run-mac.sh [--hvf] [--el2]` boots on the Mac.
   - Builds never run on the Mac.

## Test plan sketch
- [ ] Boot test (fails first): `make test-boot` runs QEMU with a timeout and
      fails unless `Hello from C2O` appears and the kernel powers off cleanly.
- [ ] Host tests: `kprintf` formatting; DTB reader against QEMU's dumped DTB
      (`-machine dumpdtb=`) and a broken one.
- [ ] Image header check: magic at 56, image_size, 2 MB alignment.
- [ ] EL test: `virtualization=on` under TCG on the box, and `--el2` under
      HVF on the Mac by hand; both report EL1 after the drop.
- [ ] C++ test: a driver's global constructor prints at boot.
- [ ] Later (K7): an unsigned or tampered pack is refused; a module can't be
      unloaded while a process uses its personality; install then remove
      leaves no files behind.
- [ ] Later (K5): wrong SVC immediate kills only that process; the binfmt
      probe picks ELF, refuses truncated or garbage headers (host fuzz).

## Risks & unknowns
- Kernel modules run with full kernel rights, so signing is the only guard
  against a bad pack. Keep modules small and the bulk in user space.
- A stable module interface is a promise: keep it small and versioned so old
  packs keep loading after kernel updates.
- EL2 under HVF on M3 is new (QEMU 11.1, nVHE only). One forum report says a
  vCPU still started at EL1. Fallback: test EL2 under TCG only.
- The Darwin error convention and the NT stub details are unconfirmed; they
  must be checked before phases 3 and 4, not now.
- The minipc's QEMU (10.2.1) lacks the 11.1 hvf work, but the box can't use
  HVF anyway. TCG there is enough.
- The GitHub repo name is still open (`LAOUUUUU/C2O` holds the old code).

## Next steps
- [ ] Lao approves or changes this brief.
- [ ] Set up the box: `/srv/git/c2o.git`, `/root/c2o-work`, `tools/box.sh`.
- [ ] K1 with `/tdd-cycle`, starting from the failing boot test.
