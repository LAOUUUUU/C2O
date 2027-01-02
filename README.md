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
Kernel milestone K6: boots on QEMU `virt` (emulated, and on Apple's
hypervisor on an M3 Mac), drops from EL2 to EL1, reads the device tree,
turns on interrupts, the MMU and a page allocator, starts every CPU and
runs preemptively scheduled threads on all of them. User programs run at
EL0 as processes with their own address spaces: static ELF64 files loaded
through a binary-format registry, each with a personality (the system call
ABI it speaks; native C2O is `svc #0xC2`). A program that faults or uses
another ABI's system call gate is killed and reported; the kernel carries
on. Programs are files: a RAM file system (unpacked at boot from an archive
in the kernel image) holds `/bin`, `/etc` and `/tmp`, `/dev/console` is a
terminal with line editing, and the first program is a small shell.
K7 (on its own branch for now) adds support packs: `hub install FILE`
checks a signed `.c2pack` (our own Ed25519) against the keys built into
the kernel, refuses older versions, installs its files under
`/packs/<name>/` and loads its kernel module (which can add a personality
or a binary format); `hub remove NAME` undoes it, refused while a program
still uses the module.
K8 part a (also on its own branch) gives those modules more to work with:
module API 2 and a versioned service table, exec hooks on a personality
(extra mappings, an interpreter image, its own stack layout, thread and
exit hooks), static PIE ELF files placed at a slide, and `spawnx`/`execx`
(calls 23 and 24) that pass an environment, so native programs start with
x2 = envp. K8 part b adds user memory: `mmap`, `munmap` and `mprotect`
(calls 25-27), pages that arrive on first touch, guard pages, and programs
larger than 4 MiB. K9 (on its own branch) adds threads in a process
(create, exit, join, per-thread registers; exit, exec and kills with
threads running), waits on user addresses (futex-style, with timeouts),
signals with handlers and masks, a program's own faults delivered to a
handler or to its personality (for SEH and stack overflows), kill from
outside, pipes, `dup2` and children's descriptors by map (calls 28-41,
[docs/modules/threads.md](docs/modules/threads.md)). K11a (on its own
branch) adds shared memory between processes: `shm_create` gives an fd on a
new object, `mmap` with `C2O_MAP_SHARED` maps it in every process that
holds such an fd (passed to children by the fd map), `shm_restrict` gives
a read-only fd, and `vm_stats` counts each process's memory (calls 44-46,
[docs/modules/shm.md](docs/modules/shm.md)). K10 (on its own
branch) brings names up to 255 bytes and paths up to 4 KiB, 256 open files,
symbolic links, `rename`, owners, modes and file times, `statfs`,
case-insensitive mounts (one fixed rule: Unicode 17.0 upper case per
UTF-16 unit), path overlays a personality's programs see first (read-only),
the wall clock from the RTC, nanosecond clocks and a kernel random number
generator with `getentropy` (calls 48-58,
[docs/modules/vfs-time-random.md](docs/modules/vfs-time-random.md)). K11b (on
its own branch) wakes sleepers at their deadline instead of
the next 10 ms tick and adds timer descriptors, `wait_many` and channels: messages between programs that
carry open files and name their real sender (calls 65-70,
[docs/modules/waiting.md](docs/modules/waiting.md),
[docs/modules/channels.md](docs/modules/channels.md)), and an urgent thread class
for the window server (call 71). The disk lane (on its own branch) starts with
virtio block devices: each disk QEMU gives is `/dev/vd0`, `/dev/vd1`...,
read and written in whole blocks, with `devctl` for its size and a flush;
GPT partitions appear as `/dev/vd0p1`... (`tools/mkdisk.py` makes images)
([docs/modules/disk.md](docs/modules/disk.md), decision 027); `tools/run-mac.sh
--disk FILE` boots with one. A folder on the Mac shows up as `/host`
(read-write, through virtio-9p: `tools/run-mac.sh --host DIR`,
[docs/modules/host-folder.md](docs/modules/host-folder.md)), the way to
get files in and out of a running C2O. Partitions, a file system that
survives a reboot and an exchange partition follow: C2O's own file
system, c2fs, reads volumes `tools/c2fs.py` makes from a folder
([docs/modules/c2fs-format.md](docs/modules/c2fs-format.md)) and, since
D5, writes them: a journal makes every change all-or-nothing across a
power cut, a removed file that is still open is finished at the next
mount, `fsync` (call 72) and `sync` (73) wait for the disk, `link` (76)
gives a file a second name, and volumes are closed cleanly at power-off.
Since D6 the kernel mounts the disk's `c2o-data` partition at `/data`
before the shell starts (`c2o.data=` picks another device or none),
installed packs live there and come back after a reboot, and
`mount`/`umount` (calls 74/75), `df`, `sync` and `/dev/mounts` manage
and show the mounts. The first
packets (N1): with `-netdev user,id=n0 -device virtio-net-device,netdev=n0`
and `c2o.net=10.0.2.15/24,10.0.2.2` on the kernel's command line C2O is on a
network: TCP, UDP and ping sockets as file descriptors (calls 78-88)
([docs/modules/net.md](docs/modules/net.md)). No DHCP yet.
Everything typed to look at the system or change it is one command, `c2o`
([docs/modules/commands.md](docs/modules/commands.md)); `ping`, `nc`, `netinfo`,
`df`, `mount`, `umount`, `sync` and `hub` are its short names.
The kernel is
hardened with PAN (it can't touch user memory except through its checked
copy routines) and pointer authentication of its return addresses, where
the CPU has them ([docs/modules/hardening.md](docs/modules/hardening.md)).
A panic or fatal
exception ends with a QR code on the serial console holding the whole
report (message, registers, build, log lines) as a getc2o.com link; the
data is in the URL fragment ([docs/modules/panic.md](docs/modules/panic.md)).
The desktop's first steps (G1-G3, on their own branch) put pixels and keys in: with
`-device ramfb` or `-device virtio-gpu-device` the kernel draws the C2O mark
on the screen at boot, and virtio keyboards, mice and tablets deliver
events to one kernel queue ([docs/modules/display.md](docs/modules/display.md)).
With G4 the shell runs on the screen: a text console in our own font shows
everything the serial console prints, a virtio keyboard types into it, and
a panic draws its QR code on the screen.
With G5 a program draws on the screen itself: `paint` (type it at the
shell, with `-device virtio-tablet-device` or `virtio-mouse-device`) opens
`/dev/display0` and an input device, maps a buffer the kernel gives it,
paints with c2o-gfx and flushes what changed; Esc ends it and the console
comes back. One program at a time holds each device
([docs/modules/devices.md](docs/modules/devices.md)).
With G7 it shows real text: `textdemo` lays out and draws paragraphs in
several sizes, weights and scripts with c2o-text
([docs/modules/text.md](docs/modules/text.md)). The fonts (Inter 4.1 and
JetBrains Mono 2.304) are not in the repository: build with
`make FONT_DIR=<dir>`, where `<dir>` holds `inter/InterVariable.ttf` and
`jetbrains/JetBrainsMono[wght].ttf`. An image with them needs 12 MiB of RAM.
With G9 begins the desktop: `desk winhello` starts the window server and a
program with a window, both without the system's rights; hold Ctrl+Alt+Backspace
for a second to end them (temporary; Ctrl-C does it over the serial line)
([docs/modules/window-server.md](docs/modules/window-server.md)). The pointer and the
keyboard (US layout) work in windows: `desk "wintest try"` has two, which print on the
serial line what they are told (click one before typing). Windows
lie over each other and move at 60 frames a second (`desk "wintest pace"`); a
program that breaks the rules or never reads is ended, and the others go on.
Title bars, moving windows by hand and the rest come step by step.
The plan is in
[docs/roadmap.md](docs/roadmap.md); the research behind it is in
[research/](research/).
The Mac track runs ordinary Mac programs (M2): a `mac` pack whose kernel
module adds the Mach-O format and the Darwin personality (`svc #0x80`,
number in x16), with our own dyld and libSystem (clean-room, built with
clang + ld64.lld, no Apple files). Command-line programs built by Xcode
that use stdio, printf, malloc, strings and files print the same bytes on
C2O as on macOS; see [docs/modules/mac-darwin.md](docs/modules/mac-darwin.md)
and [docs/modules/mac-dyld.md](docs/modules/mac-dyld.md).

Since U1 the kernel has users and permissions
([docs/modules/permissions.md](docs/modules/permissions.md), decision 033):
every file has an owner, a group and a mode that are enforced, programs
need the x bit, and named privileges guard packs, mounts, raw disks, the
screen and other people's programs. There is no login yet, so everything
still starts as the system user.

## Building and running
Builds and tests run on a Linux build box over SSH, never on the Mac. Copy
`tools/box.conf.example` to `tools/box.conf` and point it at your box, then:

```sh
tools/box.sh test          # host unit tests + QEMU boot tests on the box
tools/box.sh               # just build build/c2o.img
tools/fetch-build.sh       # copy the image to the Mac
tools/run-mac.sh           # boot it here (emulated): you get the shell; `exit` powers off
tools/run-mac.sh --hvf     # boot on the real CPU (Apple's hypervisor)
tools/run-mac.sh --hvf --el2   # start at EL2 (QEMU 11.1+, M3 or later)
tools/run-mac.sh --hvf --pci   # every device on PCI, as in UTM (docs/modules/pci.md, "In UTM")
tools/run-mac.sh --hvf --smp 8 --append c2o.test=threads   # a boot test
tools/run-mac.sh --hvf --append c2o.test=user-all          # every user-program test
tools/run-mac.sh --hvf --append c2o.test=fs-all            # every file, terminal and shell test
tools/run-mac.sh --hvf --append c2o.test=pauth-cpus        # PAuth keys on every CPU, EL0's own key
tools/run-mac.sh --hvf --append c2o.test=pauth-ret         # a forged return address must fault
tools/box.sh test-k7       # module loader, packs and signature tests (K7)
tools/box.sh test-mac      # Mac track host tests: Mach-O parser, Darwin calls, dyld, libSystem
tools/box.sh test-mac-boot # only the Mac boot cases (also in `test`)
```

The Mac track's Mach-O test programs are committed (`tests/fixtures/mac`);
only rebuilding them needs a Mac (`tools/mac/mkfixtures.sh`, Apple's `ld`).
`python3 tools/mac/macho_oracle.py` compares the Mach-O parser with
`llvm-objdump`.

Box needs: clang, lld, llvm (objcopy, nm, readelf; and lld-link,
llvm-dlltool, llvm-readobj for the Windows test kit that `test-host`
builds), make, python3, qemu-system-aarch64, and openssl 3 or
later for the K7 tests. The first
build makes a signing key in `build/keys/dev.key` (never committed) that
the kernel trusts and the test packs are signed with; put your own in
`keys/dev.key` to use that instead (`python3 tools/mkpack.py keygen keys/dev.key`).
The Mac needs QEMU (`brew install qemu`) and rsync.

Without the box, the Mac can build and test too (Apple clang, plus
Homebrew `llvm` and `lld`; the system `make` 3.81 works). Keep Apple clang
first in `PATH`, because Homebrew's clang pulls libc++ headers into the C++ drivers:

```sh
export PATH=$PATH:/opt/homebrew/opt/llvm/bin
nice -n 10 make -j3 test-host   # host unit tests
nice -n 10 make test-boot       # QEMU boot tests (about 2 minutes on an M3)
nice -n 10 make -j3 test-k7     # modules, packs, signatures (needs openssl, about 1.5 minutes)
nice -n 10 make test-display-boot   # display and input cases alone (also part of test-boot)
```

To see the boot frame, add a display (QEMU opens a window):

```sh
qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a76 -m 512M -serial stdio \
  -device virtio-gpu-device -device virtio-keyboard-device -device virtio-tablet-device -kernel build/c2o.img
```

Boot options for the panic QR code (kernel command line): `c2o.panic_qr=0`
turns it off, `c2o.panic_qr=plain` draws it without colour codes,
`c2o.panic_qr_max=N` sets the largest QR version (1-40, default 15). Try it
with `tools/run-mac.sh --append c2o.test=panic`; `tools/panic-decode.py URL`
reads a link on the command line.

## CI and security checks
The public repository is checked on GitHub (workflows in `.github/`) and locally (`tools/ci/`); see [docs/modules/ci.md](docs/modules/ci.md).

- **Leaks:** gitleaks and a C2O pattern check (home paths, Tailscale addresses and names, e-mail addresses, key and environment files, commit identities) scan the **full history**. Run the second one yourself:
  ```sh
  tools/ci/check-private.sh                 # history of every local ref + the working tree
  tools/ci/check-private.sh --history --rev origin/main --rev origin/dev   # only what is published
  tools/ci/test-check-private.sh            # the checker's own tests
  ```
- **Local hooks** (recommended): `tools/ci/install-hooks.sh` installs `pre-commit`, `pre-merge-commit`, `commit-msg` and `pre-push` hooks that run the same check on what you are about to commit, merge or push. Extra private checks of your own (the real box address, account names) go outside the repo: patterns in `~/.config/c2o/private-patterns.txt`, scripts in `~/.config/c2o/hooks.d/`.
- **Build and tests** run on ARM64 Linux runners with the same `make` targets as above; the website job runs `npm test`, the type check and `npm audit`. There is no deploy job: deploys stay manual.
- **CodeQL** and **OpenSSF Scorecard** run weekly and on pushes; **Dependabot** proposes dependency updates. Every workflow has a read-only token, no secrets and SHA-pinned actions.
- Report a security problem privately: see [SECURITY.md](SECURITY.md).

## Layout
| Folder | What's in it |
|---|---|
| `docs/` | roadmap, state, clean-room rules, decisions, module pages |
| `research/` | research briefs with their sources |
| `brand/` | logo and brand files |
| `kernel/` | the kernel: `arch/arm64`, `core` (C), `drivers` (C++), `fs`, `lib`, `include`, `mm` |
| `user/` | the shell, the `c2o` command and the test programs that run at EL0 (they become `/bin`) |
| `rootfs/` | other files for the initial file system (`/etc/motd`) |
| `tests/` | `host/` unit tests, `boot/` QEMU boot tests |
| `tools/` | build-box, run and image-check scripts, `mkpack.py` (make and sign support packs), `win/` (the ARM64 Windows test kit) |
| `packs/` | sources of the Hub support packs (not in the base image): the Windows pack (PE parser, `nt` module, ntdll) |
| `mk/` | make fragments (`k7.mk`: module and pack tests; `win.mk`: the Windows test kit, the Windows Support pack and their tests; `display.mk`: display and input tests; `gfx.mk`: the drawing library's tests; `auth.mk`: password and audit log tests; `panic.mk`: panic QR tests) |
| `.github/` | CI workflows (leaks, build, website, CodeQL, Scorecard), the toolchain setup action, Dependabot |

## What runs today
Boot with no options and you get `c2o:/$`, the C2O shell, running as the
first process. It has `cd`, `pwd`, `ls`, `cat`, `echo` (with `>` and `>>`),
`mkdir`, `rm`, `exec`, `exit` and `help`, and runs anything in `/bin`: our
own test programs (hello, system calls, faults, FP/SIMD, files, exec).
Files you make live in RAM and are gone at power-off.

**Using it: `c2o`.** One command looks at the machine and changes it. `c2o` alone lists what there is, and every
command explains itself (`c2o help net ping`, or `--help` behind it):
```
c2o net                      interfaces, addresses and routes
c2o net ping 10.0.2.2        asks a host to answer, and times it
c2o net connect 10.0.2.2 80  a TCP connection; c2o net listen 7000 takes one
c2o disk                     what is mounted and what is free; mount, unmount, sync
c2o packs                    support packs; packs install FILE, packs remove NAME
c2o version
```
`--json` gives `net`, `disk`, `packs` and `version` to programs. A mistyped word gets a suggestion, never a guess;
what can't be undone asks first, or wants `--yes`. The short names `ping`, `nc`, `netinfo`, `df`, `mount`, `umount`,
`sync` and `hub` do what they always did. More: [docs/modules/commands.md](docs/modules/commands.md).

The native system
calls are listed in [docs/modules/processes.md](docs/modules/processes.md)
and [docs/modules/files.md](docs/modules/files.md). On the K7 branch,
`c2o packs`, `c2o packs install /share/packs/pktest-2.c2pack` and
`c2o packs remove pktest` list, install and remove a signed test pack whose kernel
module adds a personality (`/packs/pktest/bin/pktest` runs through it);
see [docs/modules/modules-packs.md](docs/modules/modules-packs.md). The K8
exec and personality services are in [docs/modules/exec.md](docs/modules/exec.md)
and the user address space in [docs/modules/user-vm.md](docs/modules/user-vm.md);
threads, signals and pipes in [docs/modules/threads.md](docs/modules/threads.md);
shared-memory objects in [docs/modules/shm.md](docs/modules/shm.md).
Windows, Mac and Linux support come as Hub packs (see the
[roadmap](docs/roadmap.md)). Both foreign tracks run their first programs.
**Windows (W1, W2):** in a dev-key build, `hub install /share/packs/windows-support.c2pack`
installs the signed Windows Support pack (the `nt` kernel module and our
own ntdll), and our ARM64 console test programs then run from the shell,
e.g. `/share/win/w1/w1-hello.exe`. Since W2 they load DLLs: at start
(`/share/win/w2/w2-load.exe` pulls in five, each `DllMain` in dependency
order) and at run time (`LdrLoadDll`, forwarders, API sets, delay-loads,
DLL TLS), plus `NtAllocateVirtualMemory`-style memory
([docs/modules/nt.md](docs/modules/nt.md)). They are built with clang and
lld-link and no Microsoft files ([docs/modules/pe.md](docs/modules/pe.md));
programs that need kernel32 or a C runtime come with W3.
**Mac (M1):** `hub install /share/packs/mac.c2pack` installs the Mac pack, and
`/packs/mac/test/hello` is a static Mach-O program running through the Darwin
personality ([docs/modules/mac-darwin.md](docs/modules/mac-darwin.md)); ordinary Mac
programs need dyld (M2 onward). Linux support comes later.
**Desktop (G6, G10):** c2o-gfx, a CPU drawing library in `user/lib/gfx/`
([docs/modules/gfx.md](docs/modules/gfx.md); `/bin/paint` draws with it on
the screen since G5), c2o-text, a text library in `user/lib/text/` (fonts,
shaping, both writing directions, layout and a glyph cache; G7), and the
algorithms of Twinlight's
glass material that the window server will use
([docs/modules/glass.md](docs/modules/glass.md)).
**Accounts (U0):** c2o-auth in `user/lib/auth/`, the tested core for
passwords, the user list and the audit log
([docs/modules/auth.md](docs/modules/auth.md)). There is no login yet.

## Repository map
- [brand/](brand/README.md): the C2O mark (full and small), colours, construction and coordinates, icons.
- [docs/](docs/README.md): roadmap, state, clean-room rules, decisions, module pages.
- [kernel/](kernel/README.md): the kernel (arch, core, drivers, fs, include, lib, mm).
- [packs/](packs/README.md): Hub support pack sources (Mac: the `mac` pack, M1; Windows: the PE parser, the `nt` module and our ntdll with its DLL loader, W0-W2).
- [rootfs/](rootfs/README.md): extra files for the initial file system.
- [research/](research/README.md): research briefs with their sources.
- [tests/](tests/README.md): host unit tests and QEMU boot tests.
- [tools/](tools/README.md): build-box, run and image-check scripts, `mkpack.py`, `win/` (Windows test kit), `mac/` (Mac track tools).
- [mk/](mk/README.md): make fragments (K7 tests, the Windows test kit, panic QR tests, the Mac track, display and input tests).
- [SECURITY.md](SECURITY.md): how to report a vulnerability privately.
- [.github/](.github/README.md): CI workflows, the toolchain action, Dependabot.
- [user/](user/README.md): the shell, the `c2o` command, EL0 test programs and their libraries.

## Rules
Everything is our own code, written from public specs. See
[docs/CLEANROOM.md](docs/CLEANROOM.md).

## Licence
C2O is source-available under the
[PolyForm Noncommercial License 1.0.0](LICENSE.md). You may use, study,
change and share it for personal, hobby, research and other noncommercial
purposes, and noncommercial organizations (schools, charities, public
bodies) may use it too. Commercial use is not allowed without separate
permission from Lao.
Generated third-party files keep their own licence notices (for example
`website-c2o/worker-configuration.d.ts`, generated by Cloudflare's tools
under Apache 2.0).
