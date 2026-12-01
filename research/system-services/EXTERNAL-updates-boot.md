# External research: A/B system updates, boot success, integrity, update metadata, deltas, boot paths

Gathered 2026-12-01 by a research agent. Web sources only; no source code of Linux, Android, ChromeOS, systemd or bootloaders was read or quoted. Anything not checked against a source is marked **unconfirmed**. Where a claim came only from a search snippet (not a fetched page), it is marked "(snippet)".

---

## 1. A/B designs and boot success

### 1a. Android A/B (seamless) updates
- Each slot has attributes: bootable, successful, active/preferred. The "successful" attribute is set by user space and matters only if the slot is bootable. A bootable slot not marked successful after several attempts is marked unbootable by the bootloader. https://source.android.com/docs/core/ota/ab
- At the start of an update, `markBootSuccessful()` marks the current (source) slot successful so the bootloader does not fall back to the unused slot. After reboot into the new slot, the slot is marked successful after post-reboot checks; `update_verifier` runs the dm-verity check and then marks the boot successful. https://source.android.com/docs/core/ota/ab
- The framework (through the boot control HAL) calls `markBootSuccessful`; the bootloader must never mark a slot successful itself. https://source.android.com/docs/core/architecture/bootloader/updating (snippet)
- Retry counter: `slot-retry-count:<slot>` is reset to a positive value (usually 3) by the HAL `setActiveBootSlot` callback or by `fastboot set_active`. If a boot happens without success, the count goes down; at zero the slot is marked unbootable and the bootloader picks a slot that is marked successful. Setting the active slot is the only way to clear unbootable. https://source.android.com/docs/core/architecture/bootloader/updating (snippet); https://source.android.com/docs/core/ota/ab/ab_implement (snippet)
- The page itself gives no fixed retry number ("some number of attempts"). Where the counter physically lives (bootloader environment/misc partition) is **unconfirmed** from these sources.
- "Booted" = the framework reached the point where it calls markBootSuccessful after the post-reboot checks above.

### 1b. Android Virtual A/B (snapshots), and why Google moved to it
- Virtual A/B replaced Legacy A/B in Android 10 (page states this). https://source.android.com/docs/core/ota/ab
- Stated reason: it exists "to reduce the space overhead of updates"; non-A/B is deprecated in Android 15 for the same reason. It duplicates only bootloader-used partitions; other partitions are snapshotted. https://source.android.com/docs/core/ota/virtual_ab
- Example table on that page: Virtual A/B about 8.3 GB (super + data) vs A/B 9 GB vs non-A/B 5.9 GB; compressed snapshots about 6.6 GB; compression cuts snapshot size roughly 45% (full OTA) and 55% (incremental). https://source.android.com/docs/core/ota/virtual_ab
- The update is written to a snapshot (COW); snapshot is merged into the base partition after a successful boot; a merge interrupted by reboot resumes. Runtime I/O is routed by dm-user to a snapshot daemon. https://source.android.com/docs/core/ota/virtual_ab
- Virtual A/B has no extra slot in `super`; dynamic partitions are dm-linear with dm-verity on top. https://source.android.com/docs/core/ota/virtual_ab

### 1c. ChromeOS (kernel partitions in GPT attributes)
- Kernel state is in the 64-bit GPT attribute field: priority bits 48-51, tries bits 52-55, success bit 56; reserved above. Priority and tries are 0-15. (cgptlib header; snippet) https://fuchsia.googlesource.com/third_party/vboot_reference/+/refs/heads/main/firmware/include/gpt_misc.h (snippet only)
- Marking good: the `chromeos-setgoodkernel` script sets success=1, tries=0 with `cgpt add`, then makes that kernel highest priority with `cgpt prioritize`. (snippet) https://chromium.googlesource.com/chromiumos/platform2/+/master/installer/chromeos-setgoodkernel
- Boot logic: kernels are tried in decreasing priority; a successful partition ignores tries; an unsuccessful one loses a try per attempt and is treated as bad when tries run out. (snippet) https://fuchsia.googlesource.com/third_party/vboot_reference/+/c324fbfb6d37aa62b0e6e2f22dae7c949896ddef/firmware/lib/cgptlib/cgptlib.c
- Official ChromeOS disk-format doc page returned 404; the above is from mirrored source headers, so treat exact behavior as **unconfirmed for current releases**.

### 1d. systemd-boot Automatic Boot Assessment (fetched, systemd.io)
- Counters live in the boot entry filename: `+N` (tries left) and optional `-M` (tries done) just before `.conf`/`.efi`. Example progression: `+3` -> `+2-1` -> `+1-2` -> `+0-3`. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- The boot loader (systemd-boot) decrements tries left and increments tries done by renaming the entry file on each attempt. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- Success: the counter tags are dropped from the filename (e.g. `+1-2.conf` -> `.conf`), the entry is good, counting stops. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- Bad: when tries left reaches zero, the entry sorts after all non-bad entries (fallback to next entry). `systemd-bless-boot bad` marks current entry bad immediately. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- `boot-complete.target` is the success signal: units that must succeed are ordered before it and pulled in with `Requires=`, so the target is unreachable if they fail. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- `systemd-bless-boot.service` is ordered after and requires `boot-complete.target`; once reached it removes the counter tags of the booted entry (marks it good). It does not decrement counters. A generator pulls it in when counting is detected. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- Initial tries value: `kernel-install` takes it from `/etc/kernel/tries` when an entry is created. https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT
- "Booted" = `boot-complete.target` reached (required units succeeded).

### 1e. RAUC (fetched docs, latest basic page + reference snippets)
- RAUC is user space and does not choose the slot; the bootloader does (GRUB, Barebox, U-Boot, or EFI with bootchooser-style scripting). The bootloader must expose variables user space can change. https://rauc.readthedocs.io/en/latest/basic.html
- Commands `status mark-good` and `status mark-bad` report boot outcome through the bootloader interface. https://rauc.readthedocs.io/en/latest/basic.html
- Slot status lives in a central statusfile (recommended) or per-slot files on persistent storage. (snippet) https://rauc.readthedocs.io/en/latest/reference.html
- Supported bootloader values: barebox, grub, uboot, efi, custom, noop. (snippet) https://rauc.readthedocs.io/en/stable/reference.html
- U-Boot: boot-attempts setting (default 3) applied when a slot is marked good; U-Boot's own bootmethod uses a LEFT counter decremented per attempt. (snippet) https://rauc.readthedocs.io/en/stable/reference.html ; https://docs.u-boot.org/en/latest/_sources/develop/bootstd/rauc.rst.txt
- EFI: option `efi-use-bootnext` controls whether the BootNext variable selects the primary slot; tooling listed is efibootmgr. (snippet) https://rauc.readthedocs.io/en/stable/reference.html
- GRUB: environment via grub-editenv (snippet). Exact GRUB/EFI counting behavior **unconfirmed**.
- Detecting a failed boot is often impossible (nothing boots, or crash later); RAUC docs recommend a hardware watchdog during boot, and treating watchdog resets as failed boots. https://rauc.readthedocs.io/en/latest/basic.html

### 1f. SWUpdate, Mender
- SWUpdate: **unconfirmed** (not searched in this pass).
- Mender: community posts say power loss or reset during most client states triggers rollback (ArtifactReboot is the exception); a Mender maintainer says Mender does not configure the watchdog in U-Boot or the kernel (device side). These are forum statements, not official docs. https://hub.mender.io/t/mender-automatic-fallback/1816 ; https://hub.mender.io/t/mender-rollback-reset-occurs-before-successful-rollback/283 (search snippets)
- Mender docs (docs.mender.io) not fetched; the integration requirement (bootloader integration plus partition layout) is stated in a mirror README (snippet) https://github.com/PADL/mender

### 1g. Who marks success, summary table (what "booted" means)
| System | Counter location | Decremented by | Marked success by | "Booted" means |
|---|---|---|---|---|
| Android A/B | slot metadata via boot control HAL (location **unconfirmed**) | bootloader | framework via `markBootSuccessful` after checks | post-reboot checks passed (update_verifier + framework) |
| ChromeOS | GPT attribute bits 48-56 | bootloader (cgptlib) | userspace `chromeos-setgoodkernel` | script ran after boot |
| systemd-boot | entry filename `+N-M` | systemd-boot at each attempt | `systemd-bless-boot` after `boot-complete.target` | required units succeeded |
| RAUC | bootloader env / central statusfile | bootloader | `status mark-good` via bootloader | bootloader-specific |

---

## 2. Integrity of the installed system

### 2a. dm-verity (fetched, kernel docs)
- Read-only device-mapper target; hash tree over blocks; each block verified on read; I/O fails if verification fails up to the root. https://docs.kernel.org/admin-guide/device-mapper/verity.html
- Root hash is the trust anchor: the kernel doc says it must be trusted, nothing else gives authenticity beyond it. https://docs.kernel.org/admin-guide/device-mapper/verity.html
- Optional root-hash signature check (PKCS#7 in a kernel keyring), gated by a kernel config option; `require_signatures` can be forced. https://docs.kernel.org/admin-guide/device-mapper/verity.html
- Optional Reed-Solomon FEC, used only when a read or hash check fails. https://docs.kernel.org/admin-guide/device-mapper/verity.html
- Format version 1 is "current for new devices". https://docs.kernel.org/admin-guide/device-mapper/verity.html
- Note: the kernel page does not say "Merkle tree"; it says hash tree. Concept is the same.

### 2b. fs-verity (fetched, kernel docs)
- Per-file Merkle tree enabled by ioctl; file becomes read-only; reads are checked (including mmap). Supported by ext4, f2fs, btrfs. https://www.kernel.org/doc/html/latest/filesystems/fsverity.html
- Gives a file digest in constant time (FS_IOC_MEASURE_VERITY); fs-verity alone gives integrity against accidental corruption and is meant for authentication or auditing with a separate signature scheme. https://www.kernel.org/doc/html/latest/filesystems/fsverity.html
- Optional built-in PKCS#7 signature check (config option); the page warns about limitations and prefers userspace verification. https://www.kernel.org/doc/html/latest/filesystems/fsverity.html

### 2c. Android Verified Boot 2.0 rollback index
- Each VBMeta struct has a rollback index. The device keeps the last index seen in tamper-evident storage and rejects images whose index is below the stored value. https://android.googlesource.com/platform/external/avb/+/refs/heads/master/README.md (snippet via search)
- The stored index is raised over time. (snippet) https://android.googlesource.com/platform/external/avb/+/84e267cb0aa88997f314fd2b9aa97354b036592d/README.md
- The README has sections "Rollback Protection", "Tamper-evident Storage", "Updating Stored Rollback Indexes", "Recommended Bootflow". The body of "Updating Stored Rollback Indexes" was not reached (page is ~876 KB, only the first 100k chars read). **Unconfirmed**: whether the stored index is raised only after a successful boot. Next step: read that section (WebFetch with offset) before any design decision.
- Tamper-evident storage without TPM: AVB README names the requirement; the concrete options (replay-protected flash, secure element, a locked boot-loader partition) are **unconfirmed** from these sources.

### 2d. ChromeOS verified boot
- Not researched beyond the GPT attribute bits in 1c. **Unconfirmed**: its rootfs verification details.

### 2e. Read-only system image vs writable data
- dm-verity and fs-verity both assume read-only content (sections above). Android uses dm-verity on system partitions and the update_verifier check (section 1a). Writable data is a separate partition; no further source checked.

---

## 3. Update metadata security (TUF, Uptane, signing)

### 3a. TUF specification (fetched, theupdateframework.github.io/specification/latest)
- Spec version shown: **1.0.37, last modified 8 October 2026**. A search snippet showed 1.0.36 dated 2026-08-05 (older master snapshot). https://theupdateframework.github.io/specification/latest/ (redirect from theupdateframework.io/specification/latest/)
- Required top-level roles: root, targets, snapshot, timestamp. Optional: mirrors. https://theupdateframework.github.io/specification/latest/
- Threshold: each role has one or more keys and a threshold (at least 1); a key counts once; single-key setups are called insecure. https://theupdateframework.github.io/specification/latest/
- Root rotation: root N+1 must be signed by a threshold of keys from root N and a threshold from N+1. Clients fetch each intermediate root in sequence until none is available. https://theupdateframework.github.io/specification/latest/
- Expiry: EXPIRES in ISO 8601 UTC; clients must not trust expired metadata. https://theupdateframework.github.io/specification/latest/
- If timestamp or snapshot keys rotate, clients delete trusted timestamp/snapshot metadata to recover from fast-forward attacks. https://theupdateframework.github.io/specification/latest/
- Attacks the spec lists: arbitrary installation, endless data, extraneous dependencies, fast-forward, indefinite freeze, malicious mirrors preventing updates, mix-and-match, rollback, key compromise (fewer than threshold), wrong software installation. https://theupdateframework.github.io/specification/latest/
- Minimal subset for a single-vendor OS (design judgement, not a source claim): keep timestamp + snapshot + targets with expiry (defeats freeze and rollback), and a root with offline keys and a rotation path. Multi-role/threshold machinery is optional for one vendor. Not confirmed by a source.

### 3b. Uptane
- Not researched in this pass. **Unconfirmed**: director vs image repo split (Uptane is an automotive TUF extension; name is widely used but no fetched source here).

### 3c. Apple and Microsoft signing (public docs only)
- Apple: **unconfirmed**; no public source read in this pass. (Do not describe Apple personalized signing from memory.)
- Microsoft: Windows Update security page says the device validates the TLS server certificate and that its issuer is genuine Microsoft Windows Update (delivery trust). https://learn.microsoft.com/en-us/windows/deployment/update/windows-update-security (snippet)
- Microsoft Update Catalog packages are listed per product, release and CPU architecture; signing details of .msu/.cab packages were **not** found in public Learn pages in this pass. https://learn.microsoft.com/en-us/windows/deployment/update/windows-update-security (snippet)
- Microsoft support note: Windows Production PCA 2011 expires on October 19, 2026; apps should rely on Windows trust decisions rather than hard-coded certificate assumptions. https://support.microsoft.com/help/5125813 (snippet)

---

## 4. Delta updates

### 4a. bsdiff
- License: copyright 2003-2005 Colin Percival; FreeBSD tags it BSD-2-Clause-FreeBSD (snippet). Authoritative license text on the author's site **not checked**. https://cgit.freebsd.org/src/tree/usr.bin/bsdiff/bspatch/bspatch.c (snippet)
- Memory: man page says bsdiff needs about 17x the old file size, minimum working set 8x (snippet). A fork gives max(17n, 9n+m)+O(1) for new size n and old size m (snippet). Applying a patch needs roughly old+new size. https://manpages.debian.org/jessie/bsdiff/bsdiff.1.en.html (snippet); https://github.com/thoughtpolice/minibsdiff (snippet)
- Format: 32-byte header with magic `BSDIFF40`, then three 8-byte fields (control length, diff length, new size); control and diff blocks are bzip2-compressed in the classic format (snippet). https://android.googlesource.com/platform/external/bsdiff/+/01a8c86/bspatch.cc (snippet)

### 4b. Courgette and Zucchini (Chromium)
- Courgette: 2009 launch numbers: bsdiff update about 704,512 bytes vs Courgette about 78,848 bytes (Chromium blog, 2009). https://blog.chromium.org/2009/07/smaller-is-faster-and-safer-too.html (snippet)
- Design doc: converting to assembly first gave about 30% smaller bsdiff output; absolute addresses (about half a million in a chrome.dll-size program) are replaced by labels. https://www.chromium.org/developers/design-documents/software-updates-courgette (snippet)
- Early Courgette supported only Windows x86 (2009 design doc). (snippet)
- Third-party Firefox test (Mozilla bug 504624): partial MAR 10,244,590 -> 8,414,954 bytes (-17%) when switching from bsdiff to Courgette; no gain on non-executable data. https://bugzilla.mozilla.org/show_bug.cgi?id=504624 (snippet)
- Zucchini / Puffin (Chrome successor) numbers: **unconfirmed** (not fetched).

### 4c. zstd --patch-from
- Long-distance matching window (up to 2 GB) was introduced in v1.3.2; decompressor accepts up to 128 MB by default, raise with `--memory` (snippet). https://github.com/facebook/zstd/releases/tag/v1.3.2
- `--patch-from` uses the long-distance window; 128 MB default dictionary limit can be overridden by the window parameter (snippet, from an old man page excerpt). https://github.com/facebook/zstd/wiki/Zstandard-as-a-patching-engine (snippet)
- Exact version that introduced `--patch-from`: **unconfirmed**. The zstd patching wiki mentions compression-ratio improvements from v1.4.5 to v1.4.7, which implies the feature existed by 1.4.5 but does not state it. Check the v1.4.5 release notes before relying on it.

### 4d. Android update_engine payload operations (format level)
- Operation types include REPLACE, SOURCE_COPY, BSDIFF (and SOURCE_BSDIFF, BROTLI_BSDIFF), PUFFDIFF, ZUCCHINI, LZ4DIFF variants. https://android.googlesource.com/platform/system/update_engine/+/HEAD/update_metadata.proto (snippet)
- Operation support depends on payload major/minor version. Minor-version gating numbers for PUFFDIFF/ZUCCHINI/LZ4DIFF were given inconsistently in snippets: **unconfirmed**; read the proto on a fixed tag.
- SOURCE_COPY copies extents from the source partition to the target; older proto revision says the minor version introduced is 2 (snippet, **unconfirmed** for current proto).
- `src_length` is used only for BSDIFF-family ops (snippet).
- Executor dispatch code was seen only in search snippets; per the clean-room rule it is not summarized here.

### 4e. casync / desync chunking
- **Not researched** in this pass. **Unconfirmed**.

### 4f. OSTree static deltas
- Static deltas are pre-generated deltas between two commits; the client fetches only objects not on the system. (snippet) https://ostreedev.github.io/ostree/copying-deltas
- Generated with `ostree static-delta generate --to=REV` (parent is the default source unless `--from` or `--empty`). Self-contained offline deltas use `--min-fallback-size=0` and can be applied with `static-delta apply-offline`. (snippet) https://manpages.ubuntu.com/manpages/lunar/man1/ostree-static-delta.1.html
- The repo summary must be regenerated whenever a delta is added; the on-disk format is an implementation detail per the OSTree notes. (snippet) https://docs.foundries.io/92/reference-manual/ota/static-deltas.html
- Typical delta size vs full image: **unconfirmed** (no measured numbers fetched).

### 4g. Typical delta sizes vs full images
- Only the Chromium 2009 and Firefox figures above are measured numbers. Android incremental vs full OTA sizes: the Virtual A/B page gives compression savings (45% full, 55% incremental) for snapshots, not delta sizes. (section 1b)

---

## 5. Booting the right slot on our targets

### 5a. QEMU virt with `-kernel` (fetched, Linux arm64 boot protocol)
- The arm64 kernel protocol: the loader must set up RAM and a DTB; enter the Image with x0 = DTB physical address; x1-x3 zero; MMU off; DAIF masked; entry at EL2 (non-secure) or EL1. https://www.kernel.org/doc/html/latest/arch/arm64/booting.html
- Image header: 64 bytes, magic 0x644d5241 ("ARM\x64" little-endian), an optional PE header offset; EFI stub entry is found through the PE header. https://www.kernel.org/doc/html/latest/arch/arm64/booting.html
- So `-kernel` boots without firmware and gives no slot choice. Options: (1) our own tiny first-stage loader that selects slot A or B and passes a DTB; (2) EDK2 with a UEFI application or the EFI stub. Option (1) is the direct fit for `-kernel`.
- QEMU virt + HVF + UEFI firmware: practical guides use a read-only firmware image as pflash plus a writable per-VM vars copy (snippet, gists/blogs, not QEMU docs). https://gists.github.com/citruz/9896cd6fb63288ac95f81716756cb9aa (snippet). Whether `-bios` on virt maps to pflash with persistent variables is **unconfirmed**.
- QEMU docs list HVF as the accelerator on macOS (Arm hosts too) (snippet). https://www.qemu.org/docs/master/system/arm/vmapple.html
- The `vmapple` machine uses Apple's AVPBooter boot ROM via `-bios`, a different machine model from `virt` (snippet). https://www.qemu.org/docs/master/system/arm/vmapple.html
- The entitlement/codesign requirement for HVF on macOS is mentioned in a 2020 gist (snippet); exact current requirement **unconfirmed**.

### 5b. UTM on Apple Silicon
- Apple Virtualization framework: `VZEFIBootLoader` with a `variableStore` for Linux guests; EFI support arrived in macOS 13 (Ventura) (Apple developer forum/docs snippets). https://developer.apple.com/documentation/virtualization/vzlinuxbootloader.md (snippet)
- macOS guests use `VZMacOSBootLoader` with no variable store (Apple docs snippet).
- UTM's own choice (QEMU EDK2 vs Apple backend details): **unconfirmed**; no UTM source or doc fetched.
- A LKML thread reports Apple's direct kernel loader (`VZLinuxBootLoader`) rejected a kernel whose EFI stub minor version differed (tested on macOS 13.4 x86_64). Related, not the same path. (snippet) https://lore.kernel.org/lkml/?q=VZLinuxBootLoader (LKML thread on the EFI stub version)

### 5c. UEFI facts for the boot choice
- BootNext: one-shot override of BootOrder for the next boot; the firmware deletes it and then tries the Boot#### entry it names. https://manpages.debian.org/testing/efibootmgr/efibootmgr.8.en.html (snippet); https://tianocore-docs.github.io/edk2-UefiDriverWritersGuide/draft/3_foundation/315_platform_initialization/31511_boot_manager_bootnext_processing.html (snippet)
- BootOrder is left alone by BootNext use (snippet, efibootmgr man page).
- Firmware pruning of referenced Boot#### entries varies in practice (a 2024-era hardware report, snippet); a Linaro list post argues firmware should not prune referenced entries (non-normative). https://lists.linaro.org/archives/list/linaro-uefi@lists.linaro.org/message/VXZD7R5WQYX6EZIVWICJBE6FK2VQOLAI (snippet)
- The UEFI spec Boot Manager chapter (uefi.org) returned HTTP 403; ESP/FAT32 path rules (EFI/BOOT/BOOTAA64.EFI) and the exact BootOrder/BootNext normative text are **unconfirmed**.
- EFI stub concept: the arm64 Image has a PE header with the EFI entry point, so a kernel Image can be started as an EFI application (section 5a, arm64 doc).

### 5d. Apple Silicon bare metal
- Asahi boot chain (Asahi docs snippets): Apple firmware -> m1n1 stage 1 (installed from recovery, signed with a machine-specific Apple key) -> m1n1 stage 2 -> device tree + U-Boot -> GRUB -> Linux. https://asahilinux.org/docs/alt/boot-process-guide/ (snippet)
- iBoot is described as having two stages, able to boot from internal NVMe; the first stage finds an OS, the second starts coprocessor firmware and boots XNU or m1n1. https://asahilinux.org/docs/platform/pc-boot-differences/ (snippet); https://asahilinux.org/docs/sw/m1n1-user-guide/ (snippet)
- Stage 1 passes the EFI system partition PARTUUID to the device tree as `asahi,efi-system-partition` (snippet). https://asahilinux.org/docs/platform/open-os-interop/ (snippet)
- The Asahi docs/boot-process page fetch was blocked (HTTP 403 on a GitHub wiki mirror); details beyond the snippets are **unconfirmed**.

---

## 6. Image sizes, slot budgets and compression

- A/B doubles the system partition: Android A/B needs about 9 GB in the Pixel example vs 5.9 GB non-A/B, and Virtual A/B about 8.3 GB (section 1b). https://source.android.com/docs/core/ota/virtual_ab
- Compressed snapshots: about 6.6 GB total; compression reduces snapshot size about 45% (full) and 55% (incremental) (section 1b).
- ChromeOS slot sizing: **unconfirmed** (not fetched).
- EROFS (read-only, kernel): per-file transparent compression with LZ4, MicroLZMA, DEFLATE and Zstandard in the v7.1 kernel docs; the 5.18-era docs list LZ4 only. https://www.kernel.org/doc/html/v7.1/filesystems/erofs.html (snippet); https://kernel.org/doc/html/v5.17/filesystems/erofs.html (snippet). Exact version where Zstandard was added: **unconfirmed**.
- EROFS is positioned for immutable system images and read-only embedded use. https://docs.kernel.org/next/filesystems/erofs.html (snippet)
- SquashFS: **unconfirmed** (not searched in this pass).
- Userspace tools: mkfs.erofs, fsck.erofs, dump.erofs from erofs-utils (snippet). https://docs.kernel.org/next/filesystems/erofs.html (snippet)

---

## 7. Failure tests in the wild

- RAUC: the docs require a watchdog and say failed boots are often undetectable without one (section 1e). No documented kill-the-new-slot test was found in this pass.
- Mender: community claims that power loss during most client states rolls back; the Ubuntu package description says the dual A/B rootfs layout keeps a rollback possible even when power is lost during update (snippet). Test procedure details **unconfirmed** from official docs (docs.mender.io not fetched).
- A third-party article suggests power-cut tests during download, write, and swap, plus boot-loop and watchdog-triggered rollback checks, using a programmable relay (not an official source; anecdotal). (snippet, mender-related search)
- Android: update_verifier (dm-verity check before markBootSuccessful) is itself the post-reboot health gate (section 1a).
- systemd: boot-complete.target with Requires= on critical units is the in-band health gate (section 1d).
- Watchdog: RAUC docs recommend it; Mender maintainer states Mender does not configure it. Device-side configuration is the integrator's job.

---

## Notes for C2O (design judgement, not source claims)
- Our slot-select point is the first-stage loader (5a option 1). It should implement tries-left/success the way systemd-boot and ChromeOS do: decrement on each attempt, clear on a success mark from userspace after health checks, fall back at zero.
- Rollback index storage without a TPM is still open (2c, 2a). Needs its own research before any design decision.
- Update metadata: a TUF-style subset (timestamp, snapshot, targets, offline root, expiry) is the likely minimum; to confirm against the spec before adopting.

---

## Sources

| Source | URL | What it gave |
|---|---|---|
| Android A/B system updates | https://source.android.com/docs/core/ota/ab | slot attributes, markBootSuccessful flow, update_verifier |
| Android bootloader updating (search snippet) | https://source.android.com/docs/core/architecture/bootloader/updating | retry count reset to 3, unbootable rule, fastboot variable |
| Android Implement A/B (search snippet) | https://source.android.com/docs/core/ota/ab/ab_implement | slot-retry-count, set_active behavior |
| Android Virtual A/B | https://source.android.com/docs/core/ota/virtual_ab | why Virtual A/B (space), size table, snapshots, merge after success |
| ChromeOS cgptlib header (snippet) | https://fuchsia.googlesource.com/third_party/vboot_reference/+/refs/heads/main/firmware/include/gpt_misc.h | GPT attribute bit layout (priority 48-51, tries 52-55, success 56) |
| ChromeOS setgoodkernel (snippet) | https://chromium.googlesource.com/chromiumos/platform2/+/master/installer/chromeos-setgoodkernel | marking good: success=1 tries=0, prioritize |
| ChromeOS cgptlib (snippet) | https://fuchsia.googlesource.com/third_party/vboot_reference/+/c324fbfb6d37aa62b0e6e2f22dae7c949896ddef/firmware/lib/cgptlib/cgptlib.c | boot walk order and tries logic |
| systemd Automatic Boot Assessment | https://systemd.io/AUTOMATIC_BOOT_ASSESSMENT | filename counters, bless-boot, boot-complete.target, kernel-install tries |
| systemd-bless-boot man page (snippet) | https://man7.org/linux/man-pages/man8/systemd-bless-boot.8.html | bless-boot behavior |
| RAUC basic (latest) | https://rauc.readthedocs.io/en/latest/basic.html | bootloader selects slot, mark-good/bad, watchdog |
| RAUC reference (snippets) | https://rauc.readthedocs.io/en/stable/reference.html | bootloader list, statusfile, boot-attempts, efi-use-bootnext |
| U-Boot RAUC bootmethod (snippet) | https://docs.u-boot.org/en/latest/_sources/develop/bootstd/rauc.rst.txt | LEFT counter decremented per attempt |
| Mender fallback forum (snippets) | https://hub.mender.io/t/mender-automatic-fallback/1816 | power loss rollback claim; watchdog not configured by Mender |
| dm-verity (kernel) | https://docs.kernel.org/admin-guide/device-mapper/verity.html | hash tree, root hash trust, table parameters, root-hash signature option, FEC |
| fs-verity (kernel) | https://www.kernel.org/doc/html/latest/filesystems/fsverity.html | per-file Merkle tree, digest, optional builtin signatures |
| AVB README (master, snippet) | https://android.googlesource.com/platform/external/avb/+/refs/heads/master/README.md | stored rollback index, tamper-evident storage; post-boot rule unconfirmed |
| TUF specification (1.0.37) | https://theupdateframework.github.io/specification/latest/ | roles, thresholds, expiry, root rotation, listed attacks |
| Microsoft Windows Update security (snippet) | https://learn.microsoft.com/en-us/windows/deployment/update/windows-update-security | TLS and issuer validation for update delivery |
| Microsoft support 5125813 (snippet) | https://support.microsoft.com/help/5125813 | Windows Production PCA 2011 expiry 2026-10-19 |
| bsdiff memory and format (snippets) | https://manpages.debian.org/jessie/bsdiff/bsdiff.1.en.html | 17x/8x memory; BSDIFF40 header |
| FreeBSD bspatch (snippet) | https://cgit.freebsd.org/src/tree/usr.bin/bsdiff/bspatch/bspatch.c | BSD-2-Clause-FreeBSD tag |
| Chromium Courgette blog (snippet) | https://blog.chromium.org/2009/07/smaller-is-faster-and-safer-too.html | 704,512 vs 78,848 bytes (2009) |
| Courgette design doc (snippet) | https://www.chromium.org/developers/design-documents/software-updates-courgette | assembly ~30% smaller; absolute addresses; x86 Windows only |
| Mozilla bug 504624 (snippet) | https://bugzilla.mozilla.org/show_bug.cgi?id=504624 | Firefox MAR 10,244,590 -> 8,414,954 bytes |
| zstd v1.3.2 release (snippet) | https://github.com/facebook/zstd/releases/tag/v1.3.2 | long-distance mode, 2 GB window, 128 MB default decompress limit |
| zstd patching wiki (snippet) | https://github.com/facebook/zstd/wiki/Zstandard-as-a-patching-engine | patch-from and window size |
| Android update_metadata.proto (snippet) | https://android.googlesource.com/platform/system/update_engine/+/HEAD/update_metadata.proto | operation types (version gating unconfirmed) |
| OSTree copying deltas | https://ostreedev.github.io/ostree/copying-deltas | client fetches only missing objects |
| OSTree static-delta man page (snippet) | https://manpages.ubuntu.com/manpages/lunar/man1/ostree-static-delta.1.html | generate --to, offline apply |
| Foundries OSTree static deltas (snippet) | https://docs.foundries.io/92/reference-manual/ota/static-deltas.html | summary must be regenerated; format is implementation detail |
| Linux arm64 boot protocol | https://www.kernel.org/doc/html/latest/arch/arm64/booting.html | x0 = DTB, Image header, EFI stub, entry EL1/EL2 |
| QEMU vmapple (snippet) | https://www.qemu.org/docs/master/system/arm/vmapple.html | HVF on Arm macOS; vmapple AVPBooter model |
| edk2 pflash on HVF (gist, snippet) | https://gists.github.com/citruz/9896cd6fb63288ac95f81716756cb9aa | read-only code + writable vars pflash pattern |
| Apple VZLinuxBootLoader (docs, snippet) | https://developer.apple.com/documentation/virtualization/vzlinuxbootloader.md | Linux boot loader; EFI option in Virtualization framework |
| LKML EFI stub thread (snippet) | https://lore.kernel.org/lkml/?q=VZLinuxBootLoader (LKML thread on the EFI stub version) | VZLinuxBootLoader EFI stub version rejection |
| efibootmgr man page (snippet) | https://manpages.debian.org/testing/efibootmgr/efibootmgr.8.en.html | BootNext one-shot, deleted after first use |
| EDK2 BootNext processing (snippet) | https://tianocore-docs.github.io/edk2-UefiDriverWritersGuide/draft/3_foundation/315_platform_initialization/31511_boot_manager_bootnext_processing.html | firmware deletes BootNext then boots entry |
| Asahi boot process guide (snippet) | https://asahilinux.org/docs/alt/boot-process-guide/ | Apple firmware -> m1n1 stage 1/2 -> U-Boot -> GRUB -> Linux |
| Asahi pc boot differences (snippet) | https://asahilinux.org/docs/platform/pc-boot-differences/ | iBoot two stages, NVMe boot |
| Asahi open OS interop (snippet) | https://asahilinux.org/docs/platform/open-os-interop/ | asahi,efi-system-partition in device tree |
| EROFS kernel docs v7.1 (snippet) | https://www.kernel.org/doc/html/v7.1/filesystems/erofs.html | LZ4, MicroLZMA, DEFLATE, Zstandard per file |
| EROFS kernel docs v5.17 (snippet) | https://kernel.org/doc/html/v5.17/filesystems/erofs.html | LZ4-only era |
| UEFI spec Boot Manager | https://uefi.org/specs/UEFI/2.10/03_Boot_Manager.html | **not read** (HTTP 403) |
| Asahi boot process wiki mirror | https://github.com/AsahiLinux/docs/wiki/Boot-Process | **not read** (HTTP 403) |
| ChromeOS disk format doc | https://www.chromium.org/chromium-os/chromiumos-design-docs/disk-format/ | **not read** (HTTP 404) |
