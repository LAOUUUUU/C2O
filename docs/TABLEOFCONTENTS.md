# Docs

## Start here
- `../STATUS.md` (kept on the build Mac, not in the repository): live board: who is working on what, claims, rules for parallel accounts, number registries
- [state.md](state.md): what is done, in progress, and known debt
- [roadmap.md](roadmap.md): the phases, in order, with honest sizes
- [CLEANROOM.md](CLEANROOM.md): which sources we may use
- [LESSONS-from-MacxOS.md](LESSONS-from-MacxOS.md): traps learned in the old codebase

## Modules
- [modules/](modules/): one page per module or subsystem
- [modules/boot.md](modules/boot.md): boot path, files, tests (K1)
- [modules/interrupts.md](modules/interrupts.md): exceptions, GICv3, timer, console input (K2)
- [modules/memory.md](modules/memory.md): page allocator, page tables, MMU (K3a, K3b)
- [modules/smp.md](modules/smp.md): threads, scheduler, spinlocks, SMP, exception stacks (K4)
- [modules/processes.md](modules/processes.md): user processes, system calls, personalities, ELF/binfmt (K5)
- [modules/files.md](modules/files.md): heap, wait queues, VFS, ramfs, devfs, initfs, console terminal, shell (K6)
- [modules/modules-packs.md](modules/modules-packs.md): module loader, `.c2pack` packs, signatures, mkpack (K7 part 1)
- [modules/exec.md](modules/exec.md): exec build, personality hooks, service table, static PIE, spawnx/execx, exit values (K8 part a)
- [modules/user-vm.md](modules/user-vm.md): regions, demand paging, mmap/munmap/mprotect, guard pages, file mappings, exec without the 4 MiB limit (K8 part b)
- [modules/threads.md](modules/threads.md): threads in a process, futex waits, signals and user exceptions, kill from outside, pipes, `dup2`, children's descriptors (K9)
- [modules/shm.md](modules/shm.md): shared-memory objects, read-only fds, shared mappings, `vm_stats` (K11a)
- [modules/channels.md](modules/channels.md): messages between programs with descriptors and sender credentials (K11b)
- [modules/waiting.md](modules/waiting.md): deadlines between ticks, timer descriptors, `wait_many` (K11b)
- [modules/vfs-time-random.md](modules/vfs-time-random.md): VFS limits, links, rename, metadata, case-insensitive mounts, overlays, wall clock, random numbers (K10)
- [modules/hardening.md](modules/hardening.md): PAN, kernel pointer authentication, `ranges` in `fdt_reg`
- [modules/panic.md](modules/panic.md): the panic QR code: report in a URL, the URL format, boot options, safety in the panic path
- [modules/disk.md](modules/disk.md): the persistent disk: virtio-blk, /dev/vdN, block I/O (D1), GPT, the block cache, c2fs and mounts (D2-D6); the exchange partition `/xfer` (D8) is not built
- [modules/c2fs-format.md](modules/c2fs-format.md): c2fs on-disk format, version 1 (the specification both the kernel and tools/c2fs.py follow)
- [modules/host-folder.md](modules/host-folder.md): the Mac's folder at /host through virtio-9p and 9P2000.L (D7)
- [modules/pci.md](modules/pci.md): PCIe and virtio over PCI: the host bridge, bridges, INTx and MSI-X, for UTM's default machine (G-utm part 1)
- [modules/display.md](modules/display.md): display API, ramfb, virtio core, virtio-gpu 2D, virtio-input, boot frame (G1-G3)
- [modules/devices.md](modules/devices.md): /dev/display0 and /dev/input/N for one program, devctl, /bin/paint (G5)
- [modules/gfx.md](modules/gfx.md): c2o-gfx, the CPU drawing library: formats, paths, rasteriser, strokes, canvas, tests (G6)
- [modules/glass.md](modules/glass.md): Twinlight's glass material for the window server: pipeline, guarantees, tests (G10 host part)
- [modules/text.md](modules/text.md): c2o-text, the text library: font reader, outlines, variable fonts, shaping (kerning, ligatures, marks), line breaking, grapheme clusters, right-to-left text, paragraph layout, hit testing, glyph cache, drawing and `/bin/textdemo` (G7, steps T1 to T6)
- [modules/window-protocol.md](modules/window-protocol.md): c2o-win, how programs and the window server talk (G8)
- [modules/window-server.md](modules/window-server.md): the window server, `desk`, and how programs get a window (G9)
- [modules/net.md](modules/net.md): the network: the virtio-net driver, sockets for TCP, UDP and ping (calls 78-88), limits, and the pure core: packet buffers, ARP, IPv4, ICMP, UDP, routes, TCP (N0, N1, N2)
- [modules/auth.md](modules/auth.md): c2o-auth: passwords, the user database, login throttling, the audit log (U0)
- [modules/permissions.md](modules/permissions.md): users, groups, modes and privileges, what each operation needs (U1)
- [modules/commands.md](modules/commands.md): `c2o` and its library: commands, short names, errors, JSON, adding a command
- [modules/mac-darwin.md](modules/mac-darwin.md): the mac pack: Mach-O format and Darwin personality (Mac track M1)
- [modules/mac-dyld.md](modules/mac-dyld.md): c2o-dyld and libSystem v0: ordinary Mac programs (Mac track M2)
- [modules/pe.md](modules/pe.md): the PE32+ parser and the ARM64 Windows test kit (W0)
- [modules/nt.md](modules/nt.md): the NT personality and our ntdll: ARM64 console `.exe` files run (W1) and load DLLs (W2)
- [modules/ci.md](modules/ci.md): GitHub CI, leak checks, the local hooks (CI task)

## Decisions
- [decisions/](decisions/): one file per design decision
- [decisions/001](decisions/001-toolchain-boot-and-drivers.md): toolchain, Image format, driver model
- [decisions/002](decisions/002-kernel-address-space.md): kernel address space, MMU bring-up
- [decisions/003](decisions/003-threads-scheduler-smp.md): threads, scheduler and SMP
- [decisions/004](decisions/004-processes-personalities-binfmt.md): processes, personalities, binary formats
- [decisions/005](decisions/005-vfs-ramfs-initfs-tty.md): VFS, RAM file system, initial archive, console terminal
- [decisions/006](decisions/006-modules-and-packs.md): modules, support packs and C2O signatures
- [decisions/007](decisions/007-pe-parser-and-test-kit.md): one PE parser for the kernel module and ntdll; a test kit with no Microsoft files
- [decisions/008](decisions/008-pan-pauth-ranges.md): PAN, PAuth keys (EL0's own key), `ranges`
- [decisions/009](decisions/009-personality-services-v2.md): personality services v2, module API 2, exec hooks, SPSR rule
- [decisions/010](decisions/010-user-vm.md): user VM: lazy regions, private file mappings, one-shot guard pages, TLBI by ASID, exec through a view window
- [decisions/011](decisions/011-panic-qr-code.md): panics end with a QR code; data in the URL fragment; our own encoder and compressor
- [decisions/012](decisions/012-mach-o-and-darwin-personality.md): Mach-O loading and the Darwin personality as a pack
- [decisions/013](decisions/013-ci-and-leak-checks.md): leak checks over full history, hardened workflows, no deploy job
- [decisions/014](decisions/014-nt-personality-w1.md): the NT personality and our ntdll, SVCs only from ntdll (W1)
- [decisions/015](decisions/015-display-input-virtio.md): one kernel display, a contiguous frame, one virtio core, one input event
- [decisions/016](decisions/016-gfx-cpu-drawing-library.md): one deterministic CPU drawing library in 16-bit linear light
- [decisions/018](decisions/018-threads-signals-pipes.md): user threads reaped before counted out, one-thread rule for exit/exec/kill, interruptible blocks, futex buckets, signals with a program's restorer, `fault`/`signal` hooks, sanitised frames, pipes as two vnodes, one lock per address space
- [decisions/019](decisions/019-dyld-and-libsystem-v0.md): our own dyld and libSystem, the start-up stack, the fixed M2 slide
- [decisions/020](decisions/020-dlls-and-the-ntdll-loader.md): DLLs: the kernel maps images, our ntdll links them (W2)
- [decisions/021](decisions/021-glass-material.md): the glass material: aligned pyramid, per-texel contrast floor, server-coloured foreground
- [decisions/022](decisions/022-text-console.md): the text console: our own font, a second console sink, the keyboard in the kernel, the panic QR on screen
- [decisions/023](decisions/023-shared-memory-objects.md): shared memory: fixed-size objects with eager pages, fds as handles, never executable
- [decisions/024](decisions/024-vfs-time-random.md): lexical paths with links spliced in, the frozen fold rule, overlays, the CSPRNG and its sources
- [decisions/025](decisions/025-devices-for-one-program.md): devices for one program: exclusive opens, devctl, kernel-owned buffers copied on flush, generations
- [decisions/026](decisions/026-channels-waiting-urgent.md): channels, waiting, deadlines and the urgent class
- [decisions/027](decisions/027-persistent-disk.md): the persistent disk: layers, explicit flushes, raw devices, C2O GPT type GUIDs, c2fs with a journal, numbers
- [decisions/028](decisions/028-pci-and-virtio-pci.md): PCIe and virtio over PCI: C2O assigns the resources itself; INTx first, then MSI-X
- [decisions/029](decisions/029-text-library.md): our own text library in steps; TrueType only; fonts are untrusted
- [decisions/030](decisions/030-window-protocol.md): our own window protocol over one channel; packets of records; ids never reused
- [decisions/031](decisions/031-network-core.md): the network core as pure code: who gives memory and time, ARP protection, strong host, limits
- [decisions/032](decisions/032-accounts-and-passwords.md): accounts, passwords and the audit log: formats, limits, what damage does
- [decisions/033](decisions/033-permissions.md): privileges instead of an all-powerful user, no set-user-id, checked when a file is opened
- [decisions/034](decisions/034-first-packets.md): the first packets: driver, memory budgets, lock, socket calls
- [decisions/035](decisions/035-window-server.md): the window server: one thread, pure parts, a supervisor with the devices, a lifeline
- [decisions/036](decisions/036-tcp-core.md): TCP in the core: memory, floods, what departs from the plan and the RFCs
- [decisions/037](decisions/037-stream-sockets.md): TCP for programs: calls 86-88, deadlines, locks, limits by user, memory on small machines
- [decisions/038](decisions/038-one-command.md): one command, `c2o`, for everything typed; short names are links to it

## Research
- [../research/](../research/): the research briefs and external notes behind the plans
