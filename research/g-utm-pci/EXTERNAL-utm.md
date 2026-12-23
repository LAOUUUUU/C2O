# External research: UTM ARM64 "Virtualize" (QEMU backend) for C2O
**Date:** 2026-12-09

Method: docs.getutm.app pages, GitHub release pages, QEMU docs/release notes, and UTM source read through a summarizing fetch (raw.githubusercontent, branch HEAD, Configuration/). Source facts are from summaries of the raw files, not byte-exact reads. Re-check exact strings with a local clone of utmapp/UTM before relying on them.

## Key findings
- Latest UTM seen: v5.0.9-2 (GitHub release page lists it as Latest; date shown "18 Nov", year not shown, 2026 assumed UNVERIFIED). v5.0.9 dated 16 Nov. (https://github.com/utmapp/UTM/releases, https://github.com/utmapp/UTM/releases/tag/v5.0.9)
- Bundled QEMU version: UNVERIFIED. Source default machine is `virt` = alias of `virt-10.0`. QEMU 11.1.0 released 2026-08-11 (https://www.qemu.org/2026/08/11/qemu-11-1-0/). Older App Store text says QEMU 10.0.2 (date unknown).
- Machine: `virt` (aarch64). Enum in QEMUConstantGenerated.swift also lists virt-2.6..virt-10.0 (https://raw.githubusercontent.com/utmapp/UTM/HEAD/Configuration/QEMUConstantGenerated.swift).
- Disk: default interface `virtio` for disk images; `usb` for CD/DVD; `nvme`/`scsi`/`ide` selectable (UTMQemuConfigurationDrive.swift, HEAD). Exact QEMU device (virtio-blk-pci vs -mmio) UNVERIFIED; PCI likely.
- Display: default `virtio_ramfb` for virt (UTMQemuConfigurationDisplay.swift, HEAD). Underlying QEMU device name UNVERIFIED. virtio-gpu-pci / virtio-gpu-gl-pci selectable (https://docs.getutm.app/guest-support/linux/).
- Network: default `virtio_net_pci` for virt (UTMQemuConfigurationNetwork.swift, HEAD). Mode default `.emulated` (`.shared` on macOS).
- Input: USB bus default `usb3_0` on virt (UTMQemuConfigurationInput.swift, HEAD). No VirtIO input default found. Keyboard/tablet device names UNVERIFIED (https://docs.getutm.app/settings-qemu/input/).
- Sound: source says `intel_hda` for virt (UTMQemuConfigurationSound.swift, HEAD). Low value for C2O.
- RNG: `hasRNGDevice` true for virt (UTMQemuConfigurationQEMU.swift, HEAD).
- Serial: default mode `builtin` (built-in terminal); also tcpClient/tcpServer; pty on macOS (UTMQemuConfigurationSerial.swift, HEAD; https://docs.getutm.app/advanced/serial/).
- Machine props: default `gic-version=3` for aarch64 virt; `highmem` not set on current OS; `virtualization=on` when not using hypervisor (UTMQemuConfiguration+Arguments.swift, HEAD).
- Accel: `-accel hvf` when `system.architecture.hasHypervisorSupport && qemu.hasHypervisor`; else `-accel tcg` (same file).
- UEFI: `hasUefiBoot` true for virt if arch supports; pflash `edk2-aarch64` code / `edk2-arm` vars (UTMQemuConfigurationQEMU.swift, HEAD).
- Interrupts: UTM v5.0.9 notes (macOS 15 item) say "Better performance on Apple Silicon with the Hypervisor.framework built-in interrupt controller" (https://github.com/utmapp/UTM/releases/tag/v5.0.9). So HVF vGIC is likely used on macOS 15+ (UNVERIFIED in source).
- GIC: GICv3 default for ARM64 since v5.0.5 (https://newreleases.io/project/github/utmapp/UTM/release/v5.0.5; date not shown).
- QEMU 11.1 adds "hvf accelerator now supports nested virtualization and vGIC" (https://www.qemu.org/2026/08/11/qemu-11-1-0/).
- Platform vGIC on HVF = GICv3 only; "cleanly fail on attempt to use the platform vGIC together with ITS" (patch v18 cover letter, 2026-03-07: https://patchew.org/QEMU/20260307153143.76893-1-mohamed@unpredictable.fr).
- QEMU virt doc: ITS is default with GICv3 when available; GICv2m is used only with GICv2 (https://www.qemu.org/docs/master/system/arm/virt.html, page says QEMU 11.1.93-dev, 2026).

## Current best practices
- Plan for GICv3 with no ITS (platform vGIC), so expect no GICv2m and likely no MSI/MSI-X. Use INTx or polling in the kernel. Inference, UNVERIFIED on UTM's build.
- Treat `-kernel` boot in UTM as a debug path. Prefer a "Linux Kernel" drive type (below) over raw args.
- For the tester preview, ship a .utm with a qcow2 disk (default) or raw (option). Keep images inside the bundle.
- Use a PTY serial device on macOS and attach with `screen /dev/ttysNNN` (docs).
- Check the Command Line view (QEMU tab) to see the exact QEMU command UTM builds for the version testers use.

### Q3 details: kernel boot in UTM QEMU backend
- Drive types "BIOS", "Linux Kernel", "Linux RAM Disk", "Linux Device Tree Binary" exist for QEMU VMs. They emit `-bios`, `-kernel`, `-initrd`, `-dtb`. Docs call them deprecated (https://docs.getutm.app/settings-qemu/drive/drive/, undated). Source: emitted only when not external and imageURL set (UTMQemuConfiguration+Arguments.swift, HEAD).
- A `.linuxKernel` drive makes UTM skip the default UEFI pflash pair ("hasCustomBios"). So with a kernel drive, no UEFI firmware (same file).
- Apple-backend "Boot" page (Linux kernel, "Ramdisk", "Boot arguments", `console=hvc0 root=/dev/vda`) applies to Apple Virtualization, not QEMU (https://docs.getutm.app/settings-apple/boot/, undated). Kernel must be uncompressed there.
- Custom args: QEMU tab > Custom Arguments > "Use Custom Arguments" > Arguments list (New/Edit/Move/Delete). Appended after UTM-generated args (UTMQemuConfiguration+Arguments.swift). Docs: "for debugging only" (https://docs.getutm.app/settings-qemu/qemu/, undated).
- QEMU Machine Properties: extra `-machine` props; overlapping names override UTM defaults. Machine type name is a System setting, not editable from there (https://docs.getutm.app/settings-qemu/system/).
- `-device virtio-*-device` (mmio) via Arguments: possible in principle (appended). Mixing with UTM's PCI devices: UNVERIFIED; not tested.
- Firmware-less `-kernel` (no UEFI): UTM does this when a Linux Kernel drive is set. BAR assignment then falls to the guest, as C2O needs. UNVERIFIED in practice.

### Q4 details: bundles and images
- Config stored as PLIST in the .utm bundle (https://raw.githubusercontent.com/utmapp/UTM/HEAD/AGENTS.md). File name `config.plist` UNVERIFIED.
- Disk: qcow2 default; "Raw Image" option gives raw (sparse on APFS) (drive docs).
- On macOS, host files reach the QEMU process via security-scoped bookmarks (Configuration summary, HEAD). Files outside the bundle may not be portable to another Mac. UNVERIFIED for a shipped bundle.

### Q5 details: serial
- Built-in terminal is the default serial mode. TCP client/server also exist (UTMQemuConfigurationSerial.swift, HEAD).
- PTY: path known only after start, not saved; attach with `screen /dev/ttysNNN` (https://docs.getutm.app/advanced/serial/, undated).
- Serial device type for aarch64 (pl011 vs virtio-serial): UNVERIFIED.

## Breaking changes / gotchas
- v5.0.9: ARM64 SCSI drives move to a VirtIO SCSI controller. Suspended VMs from older versions must have saved state deleted before they start (https://github.com/utmapp/UTM/releases/tag/v5.0.9).
- v5.0.9-2: reverts a ProMotion frame-rate change (startup crashes, blurred Retina output). Mirrors disagree on its other notes (https://github.com/utmapp/UTM/releases).
- Black screen on Install with QEMU backend (openSUSE, 2025-12-30): workaround was display virtio-gpu-gl-pci plus extra packages. Suspected spice-vdagent, not tested per package (https://forums.opensuse.org/t/utm-tumbleweed-arm64-on-apple-silicon/190780).
- UTM attaches PCI devices by default; a machine without a PCI bus breaks (Raspberry Pi, GitHub #4827, opened 2022-12-20, still open per June 2026 comment; https://github.com/utmapp/UTM/issues/4827). Not C2O's case, but shows PCI is assumed.
- ITS + platform vGIC fails. UTM's default machine props do not set `its` or `msi` (UTMQemuConfiguration+Arguments.swift). If QEMU picks ITS, boot may fail. Set `msi=off` or `its=off` via machine properties if needed. UNVERIFIED on UTM's build.
- Custom args are "not guaranteed" across versions (docs).
- UTM version and bundled QEMU version may differ. Check About UTM in the build testers use (https://docs.getutm.app/advanced/version/).
- Discussion 7801 (UTM v5.0.4 beta, 2026-08-01): no PCI, serial, or Linux-boot answers (https://github.com/utmapp/UTM/discussions/7801).

## Observed on UTM 5.0.9 (2026-12-23, our own run)
- Bundled QEMU 10.0.12. Command line (from the VM's debug log):
  `-machine virt,gic-version=3 -accel hvf`, `virtio-gpu-pci`, `virtio-blk-pci`,
  `virtio-rng-pci`, `virtio-serial`, `nec-usb-xhci` with `usb-tablet`,
  `usb-mouse`, `usb-kbd`, and `qemu-xhci` for USB sharing. No `its=` or `msi=`.
- The device tree has a GICv2m frame at 0x8020000 (SPIs 80-143) and MSI-X
  works, so the "expect no GICv2m" inference above was wrong.
- The serial port is a PL011. A `LinuxKernel` drive works and skips UEFI;
  `config.plist` is the settings file's name; an edited bundle imports.

## Unverified (before that run; see above for what it settled)
- UTM's exact QEMU version (any 11.x vs 10.x) for v5.0.9.
- Whether UTM uses the Apple hv_gic (platform vGIC) on macOS 15+ vs QEMU's own GIC emulation.
- Whether ITS/MSI is off in UTM's arg set; whether GICv2m exists (likely not).
- Exact QEMU device names: virtio-blk-pci vs -mmio; virtio_ramfb; keyboard/tablet device; aarch64 serial type.
- Whether the `.linuxKernel` drive is visible for QEMU in the current UI (docs call it deprecated).
- Whether `-device virtio-*-device` args coexist with UTM's PCI devices.
- Whether a prebuilt .utm bundle with `config.plist` imports cleanly on another Mac.
- Release year of v5.0.9-2 and date of v5.0.5.

## Sources
- https://docs.getutm.app/settings-qemu/qemu/: QEMU tab (Tweaks, Machine Properties, Custom Arguments, Command Line). Undated.
- https://docs.getutm.app/settings-qemu/drive/drive/: drive types, deprecated Linux/BIOS, raw vs qcow2. Undated.
- https://docs.getutm.app/settings-qemu/devices/display/: display notes, Linux VirGL/Venus. Undated.
- https://docs.getutm.app/settings-qemu/devices/devices/: device list (no details). Undated.
- https://docs.getutm.app/settings-qemu/input/: USB bus, Force PS/2. Undated.
- https://docs.getutm.app/settings-qemu/system/: architecture/machine type. Undated.
- https://docs.getutm.app/settings-apple/boot/: Apple-backend kernel/initrd/boot args. Undated.
- https://docs.getutm.app/advanced/serial/: serial modes, PTY, screen. Undated.
- https://docs.getutm.app/guest-support/linux/: Linux guest drivers, virtio-gpu-gl-pci. Undated.
- https://docs.getutm.app/updates/v5.0/: v5.0 features (GICv3 for ARM64). Undated.
- https://docs.getutm.app/advanced/version/: how to find version. Undated.
- https://github.com/utmapp/UTM/releases: v5.0.x dates (5.0.6 24 Sep; 5.0.7 16 Oct; 5.0.8 17 Oct; 5.0.9 16 Nov; 5.0.9-2 18 Nov; year assumed 2026).
- https://github.com/utmapp/UTM/releases/tag/v5.0.9: HVF built-in interrupt controller, SCSI change, min macOS 12. Dated 16 Nov (year not shown).
- https://newreleases.io/project/github/utmapp/UTM/release/v5.0.5: GICv3 default for ARM64; date not shown.
- https://github.com/utmapp/UTM/tree/main/Configuration: file list (HEAD, read 2026-12-09).
- https://raw.githubusercontent.com/utmapp/UTM/HEAD/AGENTS.md: repo layout, plist config, bookmarks.
- https://raw.githubusercontent.com/utmapp/UTM/HEAD/Configuration/ (UTMQemuConfigurationSystem.swift, ...Display.swift, ...Input.swift, ...QEMU.swift, ...Drive.swift, ...Network.swift, ...Serial.swift, ...Sound.swift, UTMQemuConfiguration+Arguments.swift, QEMUConstantGenerated.swift): source facts, HEAD, undated, read via summarizer.
- https://www.qemu.org/docs/master/system/arm/virt.html: GIC/ITS/MSI defaults; page says QEMU 11.1.93-dev (2026).
- https://www.qemu.org/2026/08/11/qemu-11-1-0/: QEMU 11.1.0, 2026-08-11; HVF vGIC.
- https://patchew.org/QEMU/20260307153143.76893-1-mohamed@unpredictable.fr: HVF platform vGIC v18 cover letter, 2026-03-07; GICv3 only, no ITS.
- https://forums.opensuse.org/t/utm-tumbleweed-arm64-on-apple-silicon/190780: black screen, QEMU backend, 2025-12-30.
- https://github.com/utmapp/UTM/issues/4827: PCI-less machines, opened 2022-12-20; open.
- https://github.com/utmapp/UTM/discussions/7801: v5.0.4 beta discussion, 2026-08-01; no relevant answers.
