# C2O

An operating system written from scratch, in C (the kernel) and C++ (the
drivers), for ARM64 and Apple Silicon Macs first. The goal is to accept
everything: Windows `.exe` and `.msi`, Mac `.app`, Linux programs and the
common file formats, all through our own code.

The base system stays light: nothing foreign is built in. Support for other
systems and for hardware comes as signed **packs**, installed when you need
them.

**[getc2o.com](https://getc2o.com)** · [docs](https://getc2o.com/docs/) ·
[roadmap](docs/roadmap.md) · [state](docs/state.md) ·
[licence](LICENSE.md) (source-available, noncommercial)

## What works today

C2O boots on QEMU's `virt` machine, under Apple's hypervisor on an M3 Mac and
in UTM. There is no image to download yet: you build it yourself.

| Area | What is there | Read more |
|---|---|---|
| Kernel | Every CPU core, preemptive threads, W^X memory protection, demand paging, pointer authentication and PAN; a panic draws a QR code holding the report | [boot](docs/modules/boot.md), [memory](docs/modules/memory.md), [hardening](docs/modules/hardening.md), [panic](docs/modules/panic.md) |
| Programs | Processes with their own address spaces, threads, futexes, signals, pipes, shared memory, messages between programs | [processes](docs/modules/processes.md), [threads](docs/modules/threads.md), [shm](docs/modules/shm.md), [channels](docs/modules/channels.md) |
| Files and disks | A shell, a RAM file system, our own journaled file system (c2fs) on virtio disks, `/data` kept across reboots, a folder of the host at `/host` | [files](docs/modules/files.md), [disk](docs/modules/disk.md), [host folder](docs/modules/host-folder.md) |
| Network | A virtio network card, UDP, `ping` and TCP sockets. No DHCP, DNS or TLS yet: you give the address at boot | [net](docs/modules/net.md) |
| Users | Every file has an owner and a mode that are enforced; named privileges guard packs, mounts, disks and the screen. No logins yet | [permissions](docs/modules/permissions.md), [accounts](docs/modules/auth.md) |
| Desktop | Display and input drivers, a text console in our own font, our own 2D and text libraries, a window server where the pointer and keyboard work. No title bars or moving windows by hand yet | [window server](docs/modules/window-server.md), [display](docs/modules/display.md), [text](docs/modules/text.md) |
| Packs | `.c2pack` files signed with Ed25519, kernel modules, install and remove | [modules and packs](docs/modules/modules-packs.md) |
| Mac programs | ARM64 command-line programs, through our own dyld and part of libSystem | [Mach-O and Darwin](docs/modules/mac-darwin.md), [dyld](docs/modules/mac-dyld.md) |
| Windows programs | ARM64 console `.exe` files with DLLs, through our own ntdll. Programs that need kernel32 or a C runtime don't run yet | [NT personality](docs/modules/nt.md), [PE parser](docs/modules/pe.md) |

Nothing with windows of its own from Windows, Mac or Linux runs yet. Linux
programs, Intel (x86-64) programs and bare-metal Macs are later phases of the
[roadmap](docs/roadmap.md).

## Try it

On an Apple Silicon Mac, install the tools, then build and boot:

```sh
brew install qemu llvm lld
export PATH=$PATH:/opt/homebrew/opt/llvm/bin
make -j3
tools/run-mac.sh --hvf
```

Keep Apple's clang first in `PATH` (that is why Homebrew's goes at the end):
Homebrew's clang pulls libc++ headers into the C++ drivers. The system
`make` 3.81 works. The first build makes a signing key in `build/keys/dev.key`
(never committed) that the kernel trusts and the test packs are signed with.

You get `c2o:/$`, the shell, running as the first program. `exit` powers off.

### The shell and `c2o`

The shell has `cd`, `pwd`, `ls`, `cat`, `echo` (with `>` and `>>`), `mkdir`,
`rm`, `exec`, `exit` and `help`, and runs anything in `/bin`. One command,
`c2o`, looks at the machine and changes it:

```
c2o                          lists what there is
c2o net                      interfaces, addresses and routes
c2o net ping 10.0.2.2        asks a host to answer, and times it
c2o net connect 10.0.2.2 80  a TCP connection; c2o net listen 7000 takes one
c2o disk                     what is mounted and what is free
c2o packs                    support packs; packs install FILE, packs remove NAME
c2o version
```

`c2o help net ping` explains a command; `--json` gives `net`, `disk`, `packs`
and `version` to programs. `ping`, `nc`, `netinfo`, `df`, `mount`, `umount`,
`sync` and `hub` are its short names ([commands](docs/modules/commands.md)).

To run a Mac or a Windows test program (development builds):

```
hub install /share/packs/mac.c2pack
/packs/mac/test/hello

hub install /share/packs/windows-support.c2pack
/share/win/w1/w1-hello.exe
```

### The desktop

Start QEMU with a screen, a keyboard and a pointer:

```sh
qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a76 -m 512M -serial stdio -device virtio-gpu-device -device virtio-keyboard-device -device virtio-tablet-device -kernel build/c2o.img
```

At the shell, `desk winhello` starts the window server and one program with a
window; `desk "wintest try"` starts one with two windows, which prints what
they are told. Hold
Ctrl+Alt+Backspace for a second to leave (temporary; Ctrl-C does it from the
serial line). `paint` draws on the screen without the window server.

`textdemo` shows laid-out text. The fonts it is made for (Inter 4.1 and
JetBrains Mono 2.304) are not in the repository: build with
`make FONT_DIR=<dir>`, where `<dir>` holds `inter/InterVariable.ttf` and
`jetbrains/JetBrainsMono[wght].ttf`. An image with them needs 12 MiB of RAM.

### Network and disks

```sh
tools/run-mac.sh --hvf --disk FILE    # a raw disk image as /dev/vdN (tools/mkdisk.py makes partitioned ones)
tools/run-mac.sh --hvf --host DIR     # share a folder as /host
tools/run-mac.sh --hvf --pci          # devices on PCI, as in UTM
```

`run-mac.sh` starts without a network and takes no option for one. For a
network, start QEMU yourself, then try `ping 10.0.2.2` ([net](docs/modules/net.md)):

```sh
qemu-system-aarch64 -machine virt,gic-version=3 -accel hvf -cpu host -smp 4 -m 512M -nographic -netdev user,id=n0 -device virtio-net-device,netdev=n0 -append "c2o.net=10.0.2.15/24,10.0.2.2" -kernel build/c2o.img
```

For UTM, see [docs/modules/pci.md](docs/modules/pci.md), "In UTM".

## Testing

```sh
make -j3 test-host     # host unit tests
make test-boot         # boot tests in QEMU (several hundred cases)
make -j3 test-k7       # modules, packs, signatures (needs openssl 3)
make test-display-boot # only the display and input cases
make test-mac          # the Mac track's host tests
```

The heavy ones are kinder to a laptop with `nice -n 10`.
`tools/run-mac.sh --hvf --append c2o.test=NAME` runs one boot test on the real
CPU (`user-all`, `fs-all`, `threads`, `pauth-cpus`, ...), and `--el2`,
`--smp N` and `--mem M` change the machine.

**Boot options:** `c2o.panic_qr=0` turns the panic QR code off,
`c2o.panic_qr=plain` draws it without colour codes, `c2o.panic_qr_max=N` sets
the largest QR version (1-40, default 15). `c2o.data=` picks the disk
partition mounted at `/data`, or `none`. `tools/panic-decode.py URL` reads a
panic link on the command line.

**A Linux build box** works too: copy `tools/box.conf.example` to
`tools/box.conf`, then `tools/box.sh test` builds and tests over SSH and
`tools/fetch-build.sh` brings the image back. It needs clang, lld, llvm
(objcopy, nm, readelf, lld-link, llvm-dlltool, llvm-readobj), make, python3,
`qemu-system-aarch64` and openssl 3.

The Mac track's Mach-O test programs are committed (`tests/fixtures/mac`);
only rebuilding them needs Apple's linker (`tools/mac/mkfixtures.sh`).

## CI and security checks

The public repository is checked on GitHub (workflows in `.github/`) and
locally (`tools/ci/`); see [docs/modules/ci.md](docs/modules/ci.md).

- **Leaks:** gitleaks and a C2O pattern check (home paths, Tailscale addresses
  and names, e-mail addresses, key and environment files, commit identities)
  scan the **full history**. Run the second one yourself:
  ```sh
  tools/ci/check-private.sh                 # history of every local ref + the working tree
  tools/ci/check-private.sh --history --rev origin/main --rev origin/dev   # only what is published
  tools/ci/test-check-private.sh            # the checker's own tests
  ```
- **Local hooks** (recommended): `tools/ci/install-hooks.sh` installs
  `pre-commit`, `pre-merge-commit`, `commit-msg` and `pre-push` hooks that run
  the same check. Private checks of your own (a box address, account names)
  stay outside the repo: patterns in `~/.config/c2o/private-patterns.txt`,
  scripts in `~/.config/c2o/hooks.d/`.
- **Build and tests** run on ARM64 Linux runners with the same `make` targets;
  the website job runs `npm test`, the type check and `npm audit`. There is no
  deploy job: deploys are by hand.
- **CodeQL** and **OpenSSF Scorecard** run weekly and on pushes;
  **Dependabot** proposes dependency updates. Every workflow has a read-only
  token, no secrets and SHA-pinned actions.
- Report a security problem privately: see [SECURITY.md](SECURITY.md).

## Repository map

| Folder | What's in it |
|---|---|
| [docs/](docs/README.md) | roadmap, state, clean-room rules, one page per module and per design decision |
| [research/](research/README.md) | research briefs with their sources |
| [brand/](brand/README.md) | the C2O mark: colours, construction, coordinates, icons |
| [kernel/](kernel/README.md) | the kernel: `arch/arm64`, `core`, `drivers`, `fs`, `lib`, `mm`, `include` |
| [user/](user/README.md) | the shell, the `c2o` command, the window server, libraries and test programs |
| [rootfs/](rootfs/README.md) | other files of the initial file system |
| [packs/](packs/README.md) | sources of the support packs (not in the base image): Mac and Windows |
| [tests/](tests/README.md) | host unit tests and QEMU boot tests |
| [tools/](tools/README.md) | build, run and image scripts, `mkpack.py`, the Mac and Windows test kits |
| [mk/](mk/README.md) | make fragments, one per part of the system |
| `website-c2o/` | getc2o.com: a Cloudflare Worker and the static pages; see [its README](website-c2o/README.md) |
| [.github/](.github/README.md) | CI workflows, the toolchain action, Dependabot |

## Rules

Everything is our own code, written from public specifications. See
[docs/CLEANROOM.md](docs/CLEANROOM.md).

## Licence

C2O is source-available under the
[PolyForm Noncommercial License 1.0.0](LICENSE.md). You may use, study,
change and share it for personal, hobby, research and other noncommercial
purposes, and noncommercial organizations (schools, charities, public
bodies) may use it too. Commercial use is not allowed without separate
permission from Lao. Generated third-party files keep their own licence
notices (for example `website-c2o/worker-configuration.d.ts`, generated by
Cloudflare's tools under Apache 2.0).
