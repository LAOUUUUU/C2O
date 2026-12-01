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
Kernel milestone K1: boots on QEMU `virt` (emulated, and on Apple's
hypervisor on an M3 Mac), drops from EL2 to EL1, finds its UART and memory in
the device tree, prints `Hello from C2O` and powers off. The plan is in
[docs/roadmap.md](docs/roadmap.md); the research behind it is in
[research/](research/).

## Building and running
Builds and tests run on the build box (the minipc), never on the Mac:

```sh
tools/box.sh test          # host unit tests + QEMU boot tests on the box
tools/box.sh               # just build build/c2o.img
tools/fetch-build.sh       # copy the image to the Mac
tools/run-mac.sh           # boot it here (emulated)
tools/run-mac.sh --hvf     # boot on the real CPU (Apple's hypervisor)
tools/run-mac.sh --hvf --el2   # start at EL2 (QEMU 11.1+, M3 or later)
```

Box needs: clang, lld, llvm (objcopy), make, python3, qemu-system-aarch64.
The Mac needs QEMU (`brew install qemu`) and rsync.

## Layout
| Folder | What's in it |
|---|---|
| `docs/` | roadmap, state, clean-room rules, decisions, module pages |
| `research/` | research briefs with their sources |
| `brand/` | logo and brand files |
| `kernel/` | the kernel: `arch/arm64`, `core` (C), `drivers` (C++), `lib`, `include` |
| `tests/` | `host/` unit tests, `boot/` QEMU boot tests |
| `tools/` | build-box, run and image-check scripts |

## Rules
Everything is our own code, written from public specs. See
[docs/CLEANROOM.md](docs/CLEANROOM.md).
