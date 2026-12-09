# External research: virtio over PCI transport (OASIS virtio 1.3)
**Date:** 2026-12-09

**Primary source read:** OASIS "Virtual I/O Device (VIRTIO) Version 1.3", title page says *Committee Specification Draft 01, 06 October 2023*.
- HTML: https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html (read through a summarizing fetch in ~100 KB chunks; the tool truncated at ~334 KB, so the appendices and section 6 were NOT reachable here)
- LaTeX source: https://docs.oasis-open.org/virtio/virtio/v1.3/csd01/tex/transport-pci.tex (read; no section numbers in source)
- LaTeX source: https://docs.oasis-open.org/virtio/virtio/v1.3/csd01/tex/content.tex (read; feature bits)
- Newer version: one search found no v1.4. Not confirmed either way. Check https://github.com/oasis-tcs/virtio-spec before relying on it (not read in this run).

Section numbers below come from the HTML TOC as read through the summarizer, not from a raw page. The `.tex` file has no numbers.

## Key findings
- Vendor ID 0x1AF4 for all virtio PCI devices. Modern device ID = 0x1040 + virtio device ID. Transitional IDs 0x1000-0x103F. (4.1.2; tex "PCI Device Discovery")
- Virtio structures are found through vendor-specific PCI capabilities (cap ID 0x09). Each `virtio_pci_cap` locates its structure by BAR: `bar` (0-5), `offset`, `length` (4.1.4). The struct:
  `cap_vndr, cap_next, cap_len, cfg_type (u8), bar (u8), id (u8), padding[2], offset (le32), length (le32)`.
  `virtio_pci_notify_cap` appends `le32 notify_off_multiplier` (4.1.4.4).
- cfg_type values: 1 common, 2 notify, 3 ISR, 4 device-specific, 5 PCI config access, 8 shared memory, 9 vendor data. Other values are reserved; drivers MUST ignore them (4.1.4.1, tex).
- Common config struct (4.1.4.3, tex struct listing) in order, all little-endian:
  | Field | Type | Offset (derived by natural alignment) |
  |---|---|---|
  | device_feature_select | le32 | 0 |
  | device_feature | le32 | 4 |
  | driver_feature_select | le32 | 8 |
  | driver_feature | le32 | 12 |
  | config_msix_vector | le16 | 16 |
  | num_queues | le16 | 18 |
  | device_status | u8 | 20 |
  | config_generation | u8 | 21 |
  | queue_select | le16 | 22 |
  | queue_size | le16 | 24 |
  | queue_msix_vector | le16 | 26 |
  | queue_enable | le16 | 28 |
  | queue_notify_off | le16 | 30 |
  | queue_desc | le64 | 32 |
  | queue_driver | le64 | 40 |
  | queue_device | le64 | 48 |
  | queue_notif_config_data | le16 | 56 (was `queue_notify_data`) |
  | queue_reset | le16 | 58 (only with VIRTIO_F_RING_RESET) |
  | admin_queue_index | le16 | 60 (only with VIRTIO_F_ADMIN_VQ, read-only) |
  | admin_queue_num | le16 | 62 (only with VIRTIO_F_ADMIN_VQ, read-only) |
  Total 64 bytes. The spec gives the struct, not the offsets; the offsets are derived here.
- 64-bit fields are two 32-bit halves, low first. Driver may access the halves independently; device must allow that (4.1.3, 4.1.3.1, 4.1.3.2).
- Access widths: 8-bit fields with 8-bit access; 16-bit fields with aligned 16-bit access; 32- and 64-bit fields with aligned 32-bit access (4.1.3.1).
- Alignment of `cap.offset`: common cfg 4-byte aligned; device-specific cfg 4-byte aligned; notify 2-byte aligned, or 4-byte with VIRTIO_F_NOTIFICATION_DATA; ISR has no alignment requirement (4.1.4.3.1, 4.1.4.4.1, 4.1.4.5, 4.1.4.6.1).
- Multiple capabilities of one type: device MAY offer them, SHOULD order best first. Driver SHOULD use the first instance it supports. `id` is used for shared memory (unique per device, not a preference) (4.1.4.1, 4.1.4.2, tex).
- Notify address = `cap.offset + queue_notify_off * notify_off_multiplier`. Multiplier 0 means all queues share one address. Require `cap.length >= queue_notify_off * notify_off_multiplier + 2` (+4 with VIRTIO_F_NOTIFICATION_DATA). Without that feature, a write is 16-bit; with it, 32-bit (4.1.4.4, 4.1.4.4.1, 4.1.5.2).
- ISR status (8-bit at the ISR cap): bit 0 = queue interrupt, bit 1 = config change, bits 2-31 reserved. A read resets it to 0 and de-asserts INTx (4.1.4.5, 4.1.5.5). Device MUST reset to 0 on read.
- MSI-X: vectors 0-0x7FF valid; `VIRTIO_MSI_NO_VECTOR` = 0xffff unmaps. Devices SHOULD support 2 to 0x800 vectors. Driver MUST read the vector field back to verify; on failure the device returns NO_VECTOR. An unmapped event MUST NOT deliver its interrupt (4.1.5.1.2, 4.1.5.3.1, 4.1.5.4.1).
- Reset: write 0 to device_status, then wait until a read returns 0 (tex, PCI-specific init).
- Init sequence (section 3.1.1, HTML): reset; ACKNOWLEDGE; DRIVER; read device features and write the subset understood; FEATURES_OK; re-read status to confirm FEATURES_OK; device-specific setup including virtqueues and per-bus setup; DRIVER_OK. Set FAILED on irrecoverable failure. No buffer notifications before DRIVER_OK.
- Status bits (2.1, HTML): ACKNOWLEDGE 1, DRIVER 2, DRIVER_OK 4, FEATURES_OK 8, DEVICE_NEEDS_RESET 64, FAILED 128.
- Queue setup (4.1.5.1.3, tex): write index to `queue_select`; read `queue_size` (0 = queue absent); optionally write smaller size; allocate and zero the descriptor, avail and used rings; optionally write `queue_msix_vector` and read it back. Set the other queue fields (`queue_desc`, `queue_driver`, `queue_device`) before `queue_enable`; never write 0 to `queue_enable`.
- VIRTIO_F_VERSION_1 (bit 32): "A device MUST offer" it. It marks compliance with this spec and separates legacy from modern (content.tex, Reserved Feature Bits).
- VIRTIO_F_ACCESS_PLATFORM (bit 33): device may have limited or translated memory access (e.g. IOMMU). Devices SHOULD offer it when they use translated addresses; drivers SHOULD accept it. Without it the driver passes only physical addresses (content.tex).
- Legacy (transitional) interface: BAR0 is I/O space. Transitional devices MUST expose it, and MUST use revision ID 0 and a subsystem device ID equal to the virtio device ID. Only feature bits 0-31 are reachable through it. Non-transitional drivers MUST look for virtio capabilities and "fail gracefully" if none are found. The tex does not say outright that modern-only drivers may ignore the legacy interface; it is implied only (tex, "Legacy Interfaces" notes).
- Device type numbers (section 5 table, HTML): net 1, block 2, console 3, entropy 4, balloon 5, SCSI 8, 9P 9, GPU 16, input 18.

## Current best practices
- Match on vendor 0x1AF4 plus device ID 0x1040+type (modern). Accept the transitional ID too if you want legacy hardware. Match any revision ID.
- Use the first virtio_pci_cap of each type you need (common, notify, ISR, device). Ignore unknown cfg_type values and cap_len larger than expected.
- Use aligned 32-bit access for 64-bit fields, or two 32-bit writes low-then-high. Do not write `queue_desc` etc. after `queue_enable`.
- Verify MSI-X mapping by reading back `config_msix_vector` / `queue_msix_vector`. Fall back to INTx or fewer vectors on NO_VECTOR.
- Offer VIRTIO_F_VERSION_1 and set FEATURES_OK before queue setup. Offer VIRTIO_F_ACCESS_PLATFORM if device memory access is translated.

## Breaking changes / gotchas
- Field name change: `queue_notify_data` is now `queue_notif_config_data` (offset 56). Admin and reset fields exist only with their feature bits.
- ISR: with MSI-X enabled the ISR is unused (tex), but 4.1.5.5 still says check the vector's queues. Treat ISR as INTx-only to be safe.
- Notify multiplier must be an even power of two (or 0) without VIRTIO_F_NOTIFICATION_DATA. With that feature it must be a power of two and a multiple of 4 (tex).
- GPU (16) and input (18) have no transitional ID. Their only PCI ID is 0x1050 / 0x1052 (derived; the transitional table lists only net, block, balloon, console, SCSI, entropy, 9P).
- Legacy devices have no `config_generation` field. Legacy access to feature bits is 0-31 only.

## Unverified
- PCI class code: no statement found in transport-pci.tex or the HTML sections read. Assumed none is mandated.
- Section numbers from HTML TOC were read through a summarizing fetch, not a raw page. Verify on the HTML before citing in code comments.
- Section 6 (Reserved Feature Bits) and Appendix A (legacy PCI BAR0 register layout) were NOT read in the HTML (truncated); feature-bit wording came from content.tex.
- Legacy BAR0 register offsets: not read.
- Device-type numbers for GPU, input, 9P as used in PCI: taken from the section 5 table only.
- Derived PCI device IDs (0x1041 net, 0x1042 block, 0x1045 entropy, 0x1049 9P, 0x1050 GPU, 0x1052 input) are arithmetic from the spec rule, not listed in the spec.
- Real-world implementations: not verified in this run. A WebFetch of the Rust virtio-drivers 0.13.0 `pci.rs` was denied by the auto-mode classifier, so I did not read it. Next step: retry that fetch or read another open implementation (not Linux/BSD/QEMU, per clean-room rules).
- Whether a v1.4 or later OASIS release exists: not confirmed.

## Sources
- https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html: OASIS virtio 1.3 HTML, CSD01, 06 Oct 2023. Sections 2.1, 3.1, 4.1.x, 5 (device IDs). Read through summarizing fetch.
- https://docs.oasis-open.org/virtio/virtio/v1.3/csd01/tex/transport-pci.tex: PCI transport LaTeX source of the same 1.3 CSD01. Struct listings, IDs, init, legacy notes.
- https://docs.oasis-open.org/virtio/virtio/v1.3/csd01/tex/content.tex: LaTeX source, reserved feature bits (VIRTIO_F_VERSION_1, VIRTIO_F_ACCESS_PLATFORM).
- https://docs.oasis-open.org/virtio/virtio/v1.3/csd01/tex/: directory listing of tex sources (file names only).
- https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.pdf: fetched; compressed PDF, no text extracted.
