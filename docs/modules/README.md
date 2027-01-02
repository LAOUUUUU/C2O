# docs/modules/

One page per kernel module: how the code works, the files and tests that belong to it, and the traps found. Pages are written when a milestone lands, in the style of [memory.md](memory.md).

## Files
| File | What |
|---|---|
| [boot.md](boot.md) | K1. The boot path from `start.S` to `kmain`: Image header, EL2 to EL1 drop, DTB checks, driver start, banner, PSCI power-off; file list and tests. |
| [interrupts.md](interrupts.md) | K2. Exception vectors and trap frames, the IRQ layer, the GICv3 driver, the 100 Hz virtual timer and UART receive interrupts; tests and the HVF timer trap. |
| [memory.md](memory.md) | K3a and K3b, plus K4 additions. The buddy page allocator, boot memory setup from the DTB, page-table builder, kernel address space, W^X, stack slots; host and boot tests. |
| [processes.md](processes.md) | K5. User processes at EL0, the native system calls, personalities, the binary format registry and ELF loader, checked user pointers, FP/SIMD switching; tests. |
| [modules-packs.md](modules-packs.md) | K7. The module loader, `.c2pack` checker, signature blocks, SHA-512 and Ed25519, `tools/mkpack.py`; how a pack is checked and a module linked; installing, removing and listing packs; tests incl. the ld.lld oracle; traps. |
| [smp.md](smp.md) | K4. Threads, the scheduler, ticket spinlocks and lock ranks, PSCI CPU bring-up, per-CPU data, exception stacks; tests. |
| [hardening.md](hardening.md) | PAN, kernel pointer authentication (pac-ret, keys, EL0's own key, EL2 drop, fault reports) and `fdt_reg` translating through `ranges`; tests. |
| [pe.md](pe.md) | W0. The PE32+ parser shared by the Windows pack's kernel module and ntdll (its rules and walkers), the ARM64 PE test kit, tests against `llvm-readobj` and the fuzzer. |
| [nt.md](nt.md) | W1 and W2. The Windows Support pack: the `pe` format and `nt` personality module, our ntdll, how a program starts (binding, the PEB/TEB/parameters block, TLS), DLLs at start and at run time, the memory calls, the call table, tests and limits. |
| [mac-darwin.md](mac-darwin.md) | M1 and M2. The signed `mac` pack: the Mach-O parser, the Darwin personality (`svc #0x80`), how a dynamic program starts, the Darwin calls, tests and limits. |
| [mac-dyld.md](mac-dyld.md) | M2. Our dyld and libSystem v0: how an ordinary Mac program starts, building, tests and limits. |
| [ci.md](ci.md) | CI. The GitHub workflows (leaks, build, website, CodeQL, Scorecard), Dependabot, `tools/ci/` (the private-values checker, wrangler and workflow lints, the local hooks), how to run them, first-run risks. |
| [files.md](files.md) | K6. The kernel heap, wait queues and sleeping locks, the VFS, ramfs, devfs and the initfs archive, the console terminal and line discipline, spawn/exec by path with arguments, the new system calls, `/bin/sh` as init; tests. |
| [exec.md](exec.md) | K8 part a. How a program file becomes an address space (`exec_build`), the personality hooks and service table for pack modules, module API 2, static PIE, `spawnx`/`execx`, 32-bit exit values, the SPSR rule; tests. |
| [user-vm.md](user-vm.md) | K8 part b. The user address space: regions (anon, file, reserved, guard), pages on first touch, mmap/munmap/mprotect (calls 25-27), guard pages and stack growth, private file mappings, faults, the `vm_*` services, exec through the file view window; tests. |
| [threads.md](threads.md) | K9. Threads in a process (create/exit/join, ids, per-thread registers, exit/exec/kill with threads), interruptible waits, futex waits, signals and user exception delivery (native frames, the personality `fault`/`signal` hooks, sanitised returns), pipes, `dup2`, spawn fd maps, the address-space lock; calls 28-41; tests. |
| [shm.md](shm.md) | K11a. Shared-memory objects: eager zeroed pages, references, limits, driver-owned objects, fds and read-only fds, `C2O_MAP_SHARED` (`UVM_SHM` regions), `vm_stats`; calls 44-46; tests. |
| [window-protocol.md](window-protocol.md) | G8. c2o-win, the protocol between programs and the window server: the connection, buffers and pacing, windows, popups, input, clipboard and drags, what the server protects, what the codec checks. |
| [channels.md](channels.md) | K11b. Channels: messages with descriptors and sender credentials, the two rules that stop cycles, locking, calls 68-70; tests. |
| [waiting.md](waiting.md) | K11b. Deadlines between ticks, kernel timers without a thread, timer descriptors (calls 66-67), `wait_many` (call 65) and the watches behind it; tests. |
| [panic.md](panic.md) | The panic QR code. Panics and fatal exceptions draw a QR code on the serial console with the whole report in a URL; the URL format (the spec for the website decoder), boot options, the panic-path safety rules, tests. |
| [gfx.md](gfx.md) | G6. c2o-gfx, the CPU drawing library: pixel formats and linear-light blending, paths and Twinlight's rounded rectangle, the rasteriser, strokes, the canvas; tests, speed, limits. |
| [text.md](text.md) | G7. c2o-text, the text library: fonts and variable fonts, shaping, Unicode line breaking and both writing directions, paragraph layout, hit testing, the glyph cache and drawing; limits, bounds and measured speed. |
| [glass.md](glass.md) | G10 (host part). Twinlight's glass material: how the window server is to use it, variants and levels, the pipeline (blur pyramid, lift, contrast floor, foreground, lens, rim), the tests and the speed. |
| [display.md](display.md) | G1-G4. The kernel display API (ramfb through fw_cfg DMA, virtio-gpu 2D), the frame carve-out, the boot frame with the C2O mark, the virtio core (MMIO and PCI transports, checked split rings), virtio-input and the kernel input event, the text console; golden screendumps, damage, hot resize, panic takeover, QMP input scripts; traps. |
| [devices.md](devices.md) | G5. `/dev/display0` and `/dev/input/N` for one program: exclusive opens, `devctl` (call 64: INFO, MAP, FLUSH, WAIT, input INFO/SET_FLAGS), kernel-owned buffers, generations, the console stepping aside, `/bin/paint`; tests and traps. |
| [vfs-time-random.md](vfs-time-random.md) | K10. VFS limits, the component walk (mounts, symbolic links, overlays), rename and metadata, case-insensitive mounts and the fold rule, the PL031 wall clock and ns clocks, the kernel CSPRNG and its sources, `getentropy`, calls 48-58; tests and traps. |
| [disk.md](disk.md) | Disk lane D1-D6 (decision 027). The virtio-blk driver and `/dev/vdN`, GPT partitions, the buffer cache and the crash disk, c2fs read and write with its journal, `/data` at boot, packs kept on it, `mount`/`umount`/`df`/`sync`; tests and traps. |
| [c2fs-format.md](c2fs-format.md) | Disk lane D4. c2fs, C2O's own file system, version 1: the on-disk format (blocks, checksums, superblock, groups, inodes, extents, directories, the orphan list, the journal area, what a reader checks). The specification `kernel/fs/c2fs_*.c` and `tools/c2fs.py` are both written from. |
| [host-folder.md](host-folder.md) | Disk lane D7. The Mac's folder at `/host` through virtio-9p and 9P2000.L: using it, how fids map to vnodes, unlocked file I/O, listings, tests, traps. |
| [pci.md](pci.md) | G-utm part 1. PCIe: the host bridge from the device tree, ECAM, enumeration, BAR sizing and placement by C2O, memory decoding, capability lists, virtio over PCI with INTx and MSI-X, running in UTM; register numbers by observation (clean room); tests. |
| [permissions.md](permissions.md) | U1. Users, groups, modes and privileges: who a process is, what each file operation, signal and privileged call asks, the calls, tests. |
| [auth.md](auth.md) | U0. c2o-auth: password hashing, the user database, login delays, the audit log; what the login service must do. |
| [net.md](net.md) | N0, N1, N2. The network: `c2o.net=`, the virtio-net driver, the socket calls for TCP, UDP and ping (78-88), memory and limits, measurements; the pure core, its behaviour and API. |
| [window-server.md](window-server.md) | G9. The window server: `desk`, who starts whom, the loop and its parts, building on it, what each request does so far, tests. |
| [commands.md](commands.md) | The one command `c2o` (decision 038): what there is, its short names, errors, exit codes, JSON, cleaned text; the library c2o-cmd and how to add a command; links in the startup archive. |
