# C2O

An operating system written from scratch in C (core) and C++ (drivers), for
ARM64 and Apple Silicon Macs first. C2O's goal is to accept everything:
Windows `.exe` and `.msi`, Mac `.app`, Linux programs, and every common file
format, all through our own code.

The base system stays light: nothing foreign is built in. The **Hub** app
installs signed support packs (Windows, Mac and Linux support, the x86-64
translator, drivers, file formats) only when you need them.

Website: [getc2o.com](https://getc2o.com) (not live yet).

## Status
Kernel milestone K5: boots on QEMU `virt` (emulated, and on Apple's
hypervisor on an M3 Mac), drops from EL2 to EL1, reads the device tree,
turns on interrupts, the MMU and a page allocator, starts every CPU and
runs preemptively scheduled threads on all of them. User programs run at
EL0 as processes with their own address spaces: static ELF64 files loaded
through a binary-format registry, each with a personality (the system call
ABI it speaks; native C2O is `svc #0xC2`). A program that faults or uses
another ABI's system call gate is killed and reported; the kernel carries
on. The plan is in
[docs/roadmap.md](docs/roadmap.md); the research behind it is in
[research/](research/).

## Building and running
Builds and tests run on a Linux build box over SSH, never on the Mac. Copy
`tools/box.conf.example` to `tools/box.conf` and point it at your box, then:

```sh
tools/box.sh test          # host unit tests + QEMU boot tests on the box
tools/box.sh               # just build build/c2o.img
tools/fetch-build.sh       # copy the image to the Mac
tools/run-mac.sh           # boot it here (emulated)
tools/run-mac.sh --hvf     # boot on the real CPU (Apple's hypervisor)
tools/run-mac.sh --hvf --el2   # start at EL2 (QEMU 11.1+, M3 or later)
tools/run-mac.sh --hvf --smp 8 --append c2o.test=threads   # a boot test
tools/run-mac.sh --hvf --append c2o.test=user-all          # every user-program test
```

Box needs: clang, lld, llvm (objcopy), make, python3, qemu-system-aarch64.
The Mac needs QEMU (`brew install qemu`) and rsync.

## Layout
| Folder | What's in it |
|---|---|
| `docs/` | roadmap, state, clean-room rules, decisions, module pages |
| `research/` | research briefs with their sources |
| `brand/` | logo and brand files |
| `kernel/` | the kernel: `arch/arm64`, `core` (C), `drivers` (C++), `lib`, `include`, `mm` |
| `user/` | test programs that run at EL0, embedded in the kernel image for now |
| `tests/` | `host/` unit tests, `boot/` QEMU boot tests |
| `tools/` | build-box, run and image-check scripts |

## What runs today
Our own test programs at EL0 (hello, system calls, faults, FP/SIMD), built
from `user/` and embedded in the kernel image; native system calls are
listed in [docs/modules/processes.md](docs/modules/processes.md). Nothing
foreign yet: the kernel is at milestone K5 of the
[roadmap](docs/roadmap.md). Windows, Mac and Linux support come later as Hub
packs.

## Repository map
- [brand/](brand/README.md): logo directions.
- [docs/](docs/README.md): roadmap, state, clean-room rules, decisions, module pages.
- [kernel/](kernel/README.md): the kernel (arch, core, drivers, include, lib, mm).
- [research/](research/README.md): research briefs with their sources.
- [tests/](tests/README.md): host unit tests and QEMU boot tests.
- [tools/](tools/README.md): build-box, run and image-check scripts.
- [user/](user/README.md): EL0 test programs and their small library.

## Rules
Everything is our own code, written from public specs. See
[docs/CLEANROOM.md](docs/CLEANROOM.md).
