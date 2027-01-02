# Roadmap

C2O's phases, in order. "Runs everything" is the size of Wine, Darling,
Rosetta and Asahi together, so each milestone must run something real and
testable, and every layer reuses the one before it.

Decided by Lao on 2026-11-30: start fresh (no code from the old MacxOS repo),
Mac `.app` and Windows `.exe` before Linux, ARM64-native programs before the
x86-64 translator.

## Targets (Lao, 2026-12-01)
- The end goal is a desktop: C2O boots to a GUI.
- The OS image stays **under 700 MB**, and the base system runs in
  **under 200 MB of RAM**. Every milestone reports what it costs, and
  anything foreign stays in Hub packs, off the base image.

## Key design choices
- **Everything is delivered from getc2o.com** (Lao, 2026-11-30). A
  Cloudflare Worker serves the website, the downloads and the Hub's package
  API; the files live in Cloudflare R2 (object storage). That is why the base
  image stays small: OS images per device (QEMU/UTM, Apple Silicon Macs,
  other laptops later), Hub packs (`.c2pack`), drivers and firmware, and
  their signed index all come from there. The Hub and the installer fetch the
  signed index, pick what fits the machine, verify each file's Ed25519
  signature and hash, then install. R2 layout and API are decided in phase 10.
- **A light base and a Hub** (Lao, 2026-11-30). The base system has no
  foreign support built in. The Hub app installs signed support packs:
  Windows Support, Mac Support, Linux Support, the x86-64 translator,
  drivers, file formats. A pack holds a small kernel module (personality,
  binary loader or driver) plus its user-space libraries. Opening an `.exe`
  with no Windows Support offers that pack in the Hub.
- **Personalities.** Each process carries an ABI tag (native C2O, Darwin, NT,
  Linux) and the kernel routes its system calls to that personality, like
  WSL1 pico processes or FreeBSD's Linux layer. Built in from the first
  system call.
- **One translator, two targets.** A single x86-64 to ARM64 JIT runs both x64
  `.exe` files and Intel Mac apps.
- **Formats as plugins.** A type registry sniffs magic bytes, then the
  extension; decoders are plugins; containers stay apart from codecs.

## Phases

Where each one stands (2027-01-02; details in [state.md](state.md)):

| Phase | Status |
|---|---|
| 0. Setup | Done |
| 1. Brand | Done: the C·2·O mark ([brand/](../brand/README.md)) |
| 2. Kernel foundation | Done through K11b; now grows with what the tracks ask for |
| 3. Mac track | Command-line programs run (M1, M2) |
| 4. Windows track | Console programs and DLLs run (W1, W2) |
| 5. x86-64 translator | Planned |
| 6. Linux personality | Planned |
| 7. Formats everywhere | Planned |
| 8. Graphics and games | Desktop under way: window server with input (G1-G9.4) |
| 9. Bare-metal Apple Silicon | Planned |
| 10. getc2o.com | Site is live; no images or packs to download yet |

Beside these, three lines of work came out of the approved plans: a disk with
its own file system (done), networking (UDP, ping and TCP done) and users,
logins and updates (users and permissions done).

### 0. Setup (done 2026-11-30)
Repository, docs layout, three research write-ups, the
[clean-room rules](CLEANROOM.md) and the
[lessons from the old codebase](LESSONS-from-MacxOS.md).

### 1. Brand (done 2026-12-01)
The C·2·O mark: two hexagons in the C and C++ colours spelling C, 2 and O, with
a smaller form for small sizes. Our own drawing, no traced logos; plain look
with no gradients, glows or pills. Files and coordinates: [brand/](../brand/README.md).

### 2. Kernel foundation (done through K11b)
Built from a research brief, in milestones:
- boot on QEMU virt and HVF, exceptions, DTB, GICv3, timer, MMU (W^X), page allocator, SMP threads, processes at EL0, VFS + RAM disk, console
- **personality table in the process struct from the first syscall:** the native C2O ABI is just personality 0
- generic binary loader interface: ELF first, with Mach-O and PE plugged in later
- K7: loadable kernel modules, signed `.c2pack` packs, the `hub` command (GUI Hub once the window server exists)
- phases 3-9 each ship as Hub packs (Mac Support, Windows Support, x86-64 translator, Linux Support, format and driver packs)

### 3. Mac track (ARM64 first)
1. Mach-O loader: static ARM64 console binary, load commands, chained fixups.
2. Darwin personality: BSD syscalls + Mach traps, ports/messages (a subset driven by test programs). Then a libSystem subset and a dyld-like dynamic loader.
3. Our own ObjC runtime (Apple ABI), CoreFoundation/Foundation subset, then an AppKit subset over the C2O window server. `.app` bundle launch from the Dock. `.dmg`/`.pkg` (XAR + cpio) open.

### 4. Windows track (ARM64 first)
1. PE loader: ARM64 console `.exe`, relocations, imports, TLS, `.pdata` unwinding.
2. NT personality: ntdll/kernel32 subset (files, console, heap, threads, registry hive).
3. user32/gdi32 over the window server, then common controls.
4. `.msi`: CFB reader, tables, CAB (MSZIP, then LZX), files and registry, custom actions. Then Inno Setup and NSIS unpackers.

### 5. Shared x86-64 translator
JIT first (AOT cache later). TSO via barriers under HVF and via the ACTLR bit on bare metal. Unlocks x64 `.exe` and Intel Mac apps. ARM64EC-style thunks let translated code call native C2O DLLs and frameworks.

### 6. Linux personality
Static, then dynamic (PT_INTERP, auxv, vDSO, TLS), then a Wayland compositor (`wl_shm` + `xdg_shell`) on the window server. Then `.deb`/`.rpm`/AppImage install.

### 7. Formats everywhere
Type registry + sniffing + plugin decoders. Builds the priority-15 list first (text, PNG, JPEG, GIF, BMP, ZIP, gzip/tar, WAV, FLAC, MP3, Opus, PDF, WebP, TTF/OTF, ISO). Then zstd/xz, OOXML/ODF text, MP4/MKV demux, AV1/VP9. Patent codecs stay behind a flag.

### 8. Graphics and games
virtio-gpu, then our own 2D/3D API. Later, D3D9/11 and Metal translated onto it.

### 9. Bare-metal Apple Silicon
M1/M2 first: our own first-stage loader, ADT parsing, AIC, DART, NVMe (ANS), display, keyboard/trackpad. Asahi docs for facts only.

### 10. getc2o.com (Cloudflare Worker + R2)
Live at [getc2o.com](https://getc2o.com) since 2026-12-01.
- Worker: the site, `/dl/...` downloads streamed from R2, and the Hub API
  (signed pack index, per-device image list). The code is in `website-c2o/`.
- R2 bucket: OS images per device, `.c2pack` packs, driver and firmware packs,
  signed indexes. **Still empty.**
- A plain static site: home, roadmap, compatibility, the Hub, download, the
  panic code reader and the docs (built from `docs/`). Screenshots and a
  changelog are still to come.
- Deploys are by hand, and only when Lao says so.
