# Research

Research briefs written before each phase of the [roadmap](../docs/roadmap.md), each in its own folder as a `RESEARCH.md` with its sources (a folder with only web notes has an `EXTERNAL.md`). Briefs are approved before code is written.

| Brief | Topic |
|---|---|
| [windows-layer](windows-layer/RESEARCH.md) | PE loader, x86-64 translation, Win32, MSI |
| [mac-linux-layers](mac-linux-layers/RESEARCH.md) | Mach-O, Darwin syscalls, Linux personality, bare-metal Apple Silicon |
| [kernel-foundation](kernel-foundation/RESEARCH.md) | boot, toolchain, personalities, binfmt, K1-K6 |
| [windows-track](windows-track/RESEARCH.md) | Windows track plan (phase 4, approved 2026-12-01): PE for ARM64, NT personality, kernel32/CRT/registry, user32/gdi32, .msi; milestones W0-W9 |
| [ci-security](ci-security/RESEARCH.md) | GitHub CI and security for the public repo: leak scanning, runners, CodeQL, Scorecard, pinned actions; [SETTINGS.md](ci-security/SETTINGS.md) is the proposal for the repository settings and ruleset (secret scanning and the rulesets have been on since 2026-12-02) |
| [file-formats](file-formats/RESEARCH.md) | formats, patents, packages, plugin design |
| [hardening](hardening/RESEARCH.md) | PAN, PAuth (pac-ret, keys, EnIA covers EL0, HCR_EL2.APK/API, FPAC), BTI cost, `ranges` translation |
| [k7-modules-packs](k7-modules-packs/RESEARCH.md) | K7: module format (ELF `ET_REL`, AArch64 relocations), `.c2pack` container, Ed25519 signing, trust model, anti-rollback |
| [k9-threads-signals](k9-threads-signals/RESEARCH.md) | K9: threads in a process, futex waits, user exception delivery, signals, kill from outside, pipes; facts from official docs in `EXTERNAL.md` |
| [k11a-shm](k11a-shm/RESEARCH.md) | K11a: shared-memory objects (fixed size, eager pages, fds as handles, read-only fds, never executable); prior art from NT sections, XNU/Mach, memfd seals and Zircon VMOs in `EXTERNAL.md` |
| [k11b-channels](k11b-channels/RESEARCH.md) | K11b (approved 2026-12-02): channels with descriptor passing and sender credentials, wait-many, sub-tick deadline timers, an urgent scheduling class; web facts in `EXTERNAL.md` |
| [k8-personality-services](k8-personality-services/RESEARCH.md) | K8 part a: exec and personality hooks for the Mac and Windows packs, service table, static PIE, user address space; ARM details in `EXTERNAL-arm.md` |
| [panic-qr](panic-qr/RESEARCH.md) | Panic QR code (2026-12-01): QR facts, a compact URL format, compression, what fits, safety in the panic path |
| [k10-vfs-time-entropy](k10-vfs-time-entropy/RESEARCH.md) | K10: VFS limits, lexical paths with links spliced in, the fold rule, overlays, metadata, the PL031 clock, the CSPRNG and its sources; web facts in `EXTERNAL-fold.md` and `EXTERNAL-entropy.md` |
| [persistent-disk](persistent-disk/RESEARCH.md) | Persistent disk (approved by Lao 2026-12-03: journal, per-directory folding, exFAT exchange partition, G-utm PCI pulled forward): virtio-blk, block layer and cache, GPT, c2fs (ext2-shaped, checksummed journal, per-directory folding), crash testing, `mkdisk.py`/`c2fs.py`, virtio-9p at `/host`; milestones D0-D8 |
| [g9-window-server](g9-window-server/RESEARCH.md) | G9 (2026-12-24): the window server in nine steps, inside the approved desktop plan: how programs find it, its parts, limits for hostile programs, kernel requests K1-K5, budgets, three questions for Lao |
| [mac-track](mac-track/RESEARCH.md) | Mac track plan (phase 3, approved 2026-12-01): Mach-O, the Darwin personality, dyld and libSystem, the Objective-C runtime, Foundation, AppKit, `.app` and `.dmg`; milestones M1-M11; web notes in `EXTERNAL-*.md` |
| [desktop](desktop/RESEARCH.md) | The desktop (approved 2026-12-01): C2O's design language, Twinlight, and what is under it (drivers, drawing, text, window server, toolkit, shell, first apps); milestones G1-G16; web notes in `EXTERNAL-*.md` |
| [native-apps](native-apps/RESEARCH.md) | C2O's own commands, shell and first apps (plan approved 2026-12-01): one command family, settings, budgets, the web-browser question; milestones A1-A16 |
| [system-services](system-services/RESEARCH.md) | Network stack, users and admin rights, and system updates (approved 2026-12-01); milestones N0-N9, U0-U7, S0-S6 and B1 |
| [g-utm-pci](g-utm-pci/RESEARCH.md) | G-utm part 1 (approved 2026-12-09): the PCIe host bridge and virtio over PCI, for UTM's default machine |
| [g-utm-usb](g-utm-usb/RESEARCH.md) | G-utm part 2, USB input (xHCI and HID): parked 2026-12-23, no code written; typing in UTM works with virtio input devices |
| [g7-text](g7-text/RESEARCH.md) | G7: the text library `c2o-text` in steps; web notes in `EXTERNAL-opentype.md` and `EXTERNAL-unicode.md` |
| [website](website/RESEARCH.md) | getc2o.com as a Cloudflare Worker with static assets and R2 (2026-11-30) |
| [website-design](website-design/RESEARCH.md) | What makes developer, OS and docs sites read well, for the getc2o.com redesign (2026-12-01) |
| [website-glass](website-glass/EXTERNAL.md) | A translucent glass material on a static website: browser support, fallbacks, accessibility (2026-12-25) |
