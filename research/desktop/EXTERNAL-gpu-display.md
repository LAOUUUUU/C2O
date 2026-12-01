# EXTERNAL: GPU and graphics output paths for C2O (aarch64 virt, QEMU on M-series Mac hosts)

Read 2026-12-01 by a Haiku research agent.

**Clean-room flag (added by the `gui` session):** this pass read QEMU's `hw/display/ramfb.c` and Linux UAPI headers (`virtio_gpu.h`) for interface facts. docs/CLEANROOM.md prefers specs and QEMU *docs*; before G1-G3 these facts are re-derived from the OASIS virtio spec (PDF/TeX) and QEMU documentation, or the coordinator records an exception for hardware-interface constants. No code from them is to be used.

Scope: facts from docs, specs and project pages, for a serial-only OS that boots on QEMU `virt` (aarch64, HVF on M-series Mac hosts, UTM). No code copied. Items marked UNVERIFIED were not read in a primary source during this pass.

Source limits seen in this pass: the OASIS virtio v1.2 and v1.3 HTML pages are served truncated (the GPU device section 5.7 was not reachable through the fetch tool), so virtio GPU facts below come from the Linux UAPI header (a kernel header, used only for numeric values) and are marked as such. Several Asahi and QEMU doc pages returned 404/403.

---

## 1. QEMU `ramfb` (firmware-configured linear framebuffer)

- Purpose: a boot framebuffer set up by firmware, meant to be used until a real GPU driver takes over. Gerd Hoffmann's post describes it as the firmware-configured display, memory taken from guest RAM and configured through fw_cfg. (https://www.kraxel.org/blog/2019/02/ramfb-display-in-qemu/ , post dated 2019-02-28)
- Enable: `-device ramfb` (his example: `qemu -vga none -device ramfb`). Works with the fw_cfg DMA interface. (same post; OSDev wiki says QEMU needs DMA-capable fw_cfg, page returned 403 so this is UNVERIFIED from OSDev)
- fw_cfg file name: `etc/ramfb`. (https://gitlab.com/qemu-project/qemu/-/raw/master/hw/display/ramfb.c, QEMU master source, read 2026-12-01; QEMU master docs show version 11.1.92)
- Config struct the guest writes (packed, in this order, all fields big-endian):
  1. `addr` u64: guest-physical address of the framebuffer (be64)
  2. `fourcc` u32: DRM fourcc pixel format (be32); converted by QEMU, unknown values rejected
  3. `flags` u32: read and ignored by QEMU (not byte-swapped)
  4. `width` u32 (be32): must be 16 to the VBE max X
  5. `height` u32 (be32): must be 16 to the VBE max Y
  6. `stride` u32 (be32): 0 means width times bpp/8
  (QEMU source, same URL. The exact list of accepted fourcc values is defined in another QEMU file and was not read: UNVERIFIED which formats; XRGB8888 is the usual one, UNVERIFIED.)
- Mapped size is `stride * (height - 1) + linesize`; if the guest memory map gives a different size, the request fails. (same source)
- Limits, from the source: no refresh timer and no vsync; `ramfb_display_update()` runs only when called and does a full-screen update (no damage rectangles); a zero width or height skips the update. A config write is re-applied after migration. (same source)
- Hoffmann's post: usable as a primary display but "not recommended because it is inefficient". (same post)
- Zephyr's binding page says the QEMU build in Zephyr SDK 1.0.0 had no usable ramfb display and recommends an external QEMU with a GUI backend. (https://docs.zephyrproject.org/latest/build/dts/api/bindings/display/qemu%2Cramfb.html, page date not shown)
- On `-M virt` aarch64: UNVERIFIED that ramfb is available. The QEMU virt page (version 11.1.92) does not mention ramfb at all. The virt page says the recommended display is `virtio-gpu-pci`. (https://www.qemu.org/docs/master/system/arm/virt.html)
- fw_cfg on virt: the virt page says fw_cfg exists but gives no MMIO address and does not say whether DMA is present. The MMIO base must be read from the device tree (node compatible `qemu,fw-cfg-mmio`, UNVERIFIED name). (same page)

### fw_cfg interface (QEMU spec page, version 11.1.92)
- https://www.qemu.org/docs/master/specs/fw_cfg.html (read 2026-12-01)
- Selector register: 16-bit, write-only. Big-endian on MMIO, little-endian on x86 I/O ports. Writing it resets the data offset to 0.
- Data register: reads return the next N bytes of the selected item; reads past the item end return 0.
- Signature item (key 0x0000) reads as "QEMU".
- File directory: select key 0x0019; the first 4 bytes are a big-endian entry count; each entry is 64 bytes: size (be32), select key (be16), reserved (be16), name (56 bytes, NUL-terminated). Find `etc/ramfb`, select its key, read `size` bytes. File items use keys from 0x0020 up.
- DMA register: 64-bit, big-endian, at MMIO base + 16 (the page gives this offset for the MMIO layout). Reads 0 at start and after each op. Write the physical address of a DMA access struct, which is all big-endian with `control` first: control (u32), length (u32), address (u64).
- Control bits: 0 error; 1 read (item to RAM at address); 2 skip; 3 select (item index in upper 16 bits); 4 write (RAM to item). Read `control` after: error bit set = failed; all clear = done; other value = still in progress. Current QEMU implementation is synchronous (per the page).
- Data-port writes were ignored from QEMU v2.4 and restored only via DMA in v2.9 (per page).
- Firmware writing ramfb: the usual pattern is look up `etc/ramfb`, then DMA-write the config struct (SeaBIOS and edk2 do this; UNVERIFIED which firmware C2O would use, since virt boots with the firmware the user picks).

## 2. virtio-gpu (2D, and the 3D/blob pieces)

### Spec status
- OASIS virtio v1.2: Committee Specification 01, 01 July 2022. (https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html; the GPU section 5.7 is not reachable through the fetch tool; TOC lists 5.7.1 Device ID, 5.7.2 Virtqueues, 5.7.3 Feature bits, 5.7.4 Config layout, 5.7.5 Initialization, 5.7.6 Operation, 5.7.7 VGA Compatibility)
- OASIS virtio v1.3: Committee Specification Draft 01, dated 06 October 2023. A draft, not a final spec. (https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html; GPU section not reachable)
- Which is current: the v1.3 page is a CSD (draft) with a note to check the TC "Latest stage" link. The fetch did not show a newer final v1.3 publication. Treat v1.2 CS01 as the stable reference and v1.3 CSD as the forward reference. Current stage of v1.3 on 2026-12-01: UNVERIFIED.
- The OASIS text on blob and context-init comes through the virtio-comment list threads (not read in full); changes across drafts include removing SCANOUT_FLUSH and TRANSFER_BLOB at some revisions. (a QEMU mailing-list post on patchew.org (message id omitted) and the virtio-comment archive, read via search snippets only)

### Device ID, queues, config (from the Linux UAPI header, https://raw.githubusercontent.com/torvalds/linux/master/include/uapi/linux/virtio_gpu.h, read 2026-12-01)
- Device ID: GPU device is 16 (decimal) per spec section 5.7.1. Not read in the spec text: UNVERIFIED value 16. (The header itself does not define the device ID.)
- Virtqueues: controlq (index 0) and cursorq (index 1) per the spec; UNVERIFIED indexes from the spec text.
- Feature bits: VIRGL = 0, EDID = 1, RESOURCE_UUID = 2, RESOURCE_BLOB = 3, CONTEXT_INIT = 4.
- Config struct, all little-endian u32, in order: events_read, events_clear, num_scanouts, num_capsets.
- Event: VIRTIO_GPU_EVENT_DISPLAY = 1 (bit 0). Guest reads events_read, acknowledges by writing events_clear. Display-change event = a mode/size change; the guest must re-run GET_DISPLAY_INFO.
- Fence: VIRTIO_GPU_FLAG_FENCE = 1 (bit 0) in the ctrl header flags; the header carries fence_id (u64) and ctx_id, ring_idx.
- Control header struct: type (le32), flags (le32), fence_id (le64), ctx_id (le32), ring_idx (u8), padding (3 bytes).

### Command codes (same header)
- 2D: GET_DISPLAY_INFO 0x0100; RESOURCE_CREATE_2D 0x0101; RESOURCE_UNREF 0x0102; SET_SCANOUT 0x0103; RESOURCE_FLUSH 0x0104; TRANSFER_TO_HOST_2D 0x0105; RESOURCE_ATTACH_BACKING 0x0106; RESOURCE_DETACH_BACKING 0x0107; GET_CAPSET_INFO 0x0108; GET_CAPSET 0x0109; GET_EDID 0x010a; RESOURCE_ASSIGN_UUID 0x010b; RESOURCE_CREATE_BLOB 0x010c; SET_SCANOUT_BLOB 0x010d.
- 3D: CTX_CREATE 0x0200; CTX_DESTROY 0x0201; CTX_ATTACH_RESOURCE 0x0202; CTX_DETACH_RESOURCE 0x0203; RESOURCE_CREATE_3D 0x0204; TRANSFER_TO_HOST_3D 0x0205; TRANSFER_FROM_HOST_3D 0x0206; SUBMIT_3D 0x0207; RESOURCE_MAP_BLOB 0x0208; RESOURCE_UNMAP_BLOB 0x0209.
- Cursor (cursorq): UPDATE_CURSOR 0x0300; MOVE_CURSOR 0x0301.
- Responses: OK_NODATA 0x1100; OK_DISPLAY_INFO 0x1101; OK_EDID 0x1104 (the other OK_* capset response codes were not in the fetched excerpt: UNVERIFIED); ERR_UNSPEC 0x1200; ERR_OUT_OF_MEMORY 0x1201; ERR_INVALID_SCANOUT_ID 0x1202; ERR_INVALID_RESOURCE_ID 0x1203; ERR_INVALID_CONTEXT_ID 0x1204; ERR_INVALID_PARAMETER 0x1205.
- Typical 2D bring-up order (standard practice for this command set; the spec sequence is UNVERIFIED in exact wording): GET_DISPLAY_INFO -> RESOURCE_CREATE_2D (format, w, h) -> RESOURCE_ATTACH_BACKING (guest pages as mem entries) -> SET_SCANOUT (scanout id, resource, rect) -> then per frame: TRANSFER_TO_HOST_2D (copy the dirty rect into the host resource) -> RESOURCE_FLUSH (rect, present). Cursor: a resource plus UPDATE_CURSOR / MOVE_CURSOR on cursorq.
- GET_EDID needs feature bit EDID (bit 1).
- Blob resources (RESOURCE_CREATE_BLOB, RESOURCE_MAP_BLOB) need RESOURCE_BLOB (bit 3). CONTEXT_INIT (bit 4) lets CTX_CREATE pass context_init parameters (capset id, multiple timelines).
- Linux driver reports 3D features through its own parameters; the header shows VIRGL is bit 0 and needs host GL/Vulkan (see section 4).

### Vblank, vsync, pacing
- No vblank or vsync interrupt exists in the virtio-gpu 2D command set above. The only display-side async signal is the display-change config event (events_read bit 0). Fences (flag bit 0 + fence_id) signal completion of a command, not a scanout timing point. (From the header and the command set; the spec wording on pacing is UNVERIFIED.)
- Practical pacing for C2O: the guest sends RESOURCE_FLUSH when a frame is ready and waits for the control-queue response (or a fence) before reusing the buffer. Frame rate is then whatever the host compositor pulls, which has no documented guest-visible tick (see section 5).

## 3. Transports on QEMU virt

- virtio-mmio: the virt machine has 32 virtio-mmio transports by default (`virtio-mmio-transports` sets 0 to 32). Slot addresses and the device tree nodes are not listed on the virt page; read them from the DTB (UNVERIFIED specific addresses). (https://www.qemu.org/docs/master/system/arm/virt.html, page version 11.1.92)
- virtio-pci: virt has a PCIe host bridge with ECAM; the page confirms PCI/PCIe support and mentions `highmem-ecam` (default on for machine types later than virt-3.0). The page does not name `pci-host-ecam-generic` (that compatible string is UNVERIFIED for this QEMU version). The recommended display on virt is `virtio-gpu-pci`. Guests need CONFIG_DRM and CONFIG_DRM_VIRTIO_GPU (for Linux guests). (same page)
- Device names (QEMU virtio-gpu docs, version 11.1.92, https://www.qemu.org/docs/master/system/devices/virtio/virtio-gpu.html):
  - Naming scheme `virtio-gpu[-BACKEND][-INTERFACE]`: `-device` suffix selects MMIO, `-pci` selects PCI; no suffix = platform default.
  - `virtio-vga[-BACKEND]`, e.g. `virtio-vga-gl` (VGA-compatible; not what virt recommends).
  - Backends named on the page: plain `virtio-gpu` (2D), `virtio-gpu-gl` (virglrenderer, "gl"), `virtio-gpu-rutabaga`. Also `vhost-user-vga`, `vhost-user-pci`; vhost-user-gpu has no MMIO.
  - Full literal names such as `virtio-gpu-device` / `virtio-gpu-pci` are implied by the scheme, not listed as literals (the page does not list them). `virtio-gpu-gl-pci` is the GL PCI variant by the same scheme (UNVERIFIED as a literal).
  - Options named on the page: `hostmem` (host memory window, 256M to 8G), `blob=true` (needed for the features below), `venus=true` (Vulkan over virtio), `drm_native_context`, capsets `gfxstream-vulkan` and `cross-domain` (rutabaga), `wsi` (surfaceless default or headless), `wayland-socket-path`.
  - Not on the page: max_outputs, edid, xres/yres (UNVERIFIED; they exist in some versions).
- UTM on ARM64 guests: the UTM Display settings page names only a generic "Emulated Display Card" choice; it does not list device names in the fetched text. (https://docs.getutm.app/settings-qemu/devices/display/, read 2026-12-01; the UTM home page says UTM is based on QEMU.) Which UTM card maps to which QEMU device is UNVERIFIED. UTM's guest support pages (Linux) were not reachable.
- UTM home page (version list v4.0 to v5.0 shown; no version pinned for this doc): UTM describes itself as a QEMU-based system emulator for Mac hosts. (https://docs.getutm.app/)

## 4. virtio-gpu 3D on a Mac host

Status by technology:

- virgl (OpenGL over virtio, Mesa driver "virgl"): guest Mesa driver; host side is virglrenderer doing pure OpenGL rendering. The Mesa page gives no minimum GL version and does not mention Mac hosts, EGL or ANGLE. Its guest stack is a KMS kernel driver, an X.org DDX (2D), and the Mesa 3D driver. (https://docs.mesa3d.org/drivers/virgl.html, page version not shown). Mac host: UTM docs list "OpenGL: Linux guests with the VirGL driver" under GPU acceleration (see below), so UTM uses this path; upstream QEMU's GL display on Mac hosts is UNVERIFIED for late 2026.
- Venus (Vulkan over virtio): Mesa page says it serializes Vulkan commands to a host renderer (virglrenderer). Host requirements listed: Linux (Vulkan 1.1, VK_KHR_external_memory_fd); Android (Vulkan 1.1 plus dma-buf extensions). Tested host drivers: ANV, RADV, NVIDIA proprietary, Mali proprietary, Turnip, PanVK, Lavapipe. Mac hosts (Vulkan through a portability layer) are not mentioned on the Mesa page. Guest needs virtio-gpu kernel params for 3D features, resource blob, host-visible memory, and context init (VIRTGPU params). Hypervisors named: crosvm and QEMU. Caveats: it depends on host-visible memory assumptions, violates Vulkan in places (vkMapMemory), and is not validated broadly. (https://docs.mesa3d.org/drivers/venus.html, no version shown)
- Venus on Mac hosts (upstream QEMU, in progress): a UTM developer's RFC adding Venus support for Mac hosts (7 patches, posted 2025-12-03) adds scanout through the host's native GPU API and native blob scanout and depends on an unmerged GLES work. (a QEMU mailing-list post on patchew.org (message id omitted)). A March 2026 series decouples Venus from CONFIG_OPENGL so Venus can run with no OpenGL display (the Mac host has no GL display backend in QEMU), and adds VIRTIO_GPU_F_BLOB_ALIGNMENT so the host reports its page granule. (a QEMU mailing-list post on patchew.org (message id omitted) and a QEMU mailing-list post on patchew.org (message id omitted)). One patch version disables Venus when the host map granule exceeds the guest page size and asks for a newer host OS or F_BLOB_ALIGNMENT support (from patch diff text, UNVERIFIED as merged). Whether these are merged into a QEMU release by 2026-12-01: UNVERIFIED (search showed patches only).
- UTM's own GPU acceleration (UTM docs, read 2026-12-01): "Vulkan: Linux guests with the VirtIO Venus driver in Mesa (Vulkan 1.3)"; "OpenGL: Linux guests with the VirGL driver"; DirectX for Windows guests with an experimental driver in UTM guest tools. Renderer backend and host Vulkan/DirectX driver set globally: Vulkan and DirectX need the "Default" or ANGLE renderer backend (ANGLE over the host's native GPU API). GPU acceleration is marked experimental and may crash VMs. (https://docs.getutm.app/settings-qemu/devices/display/)
- Native context (DRM native contexts) and gfxstream: the QEMU page lists them as rutabaga capsets (`gfxstream-vulkan`, `cross-domain`) and `drm_native_context` as an option, so they exist in QEMU. Whether any run on Mac hosts: UNVERIFIED (not stated on the page; the QEMU page lists only Linux host notes).
- Blob resources / host-visible memory: needed for Venus and native contexts. QEMU page: `blob=true` plus `hostmem=`. Kernel feature bit RESOURCE_BLOB = 3, CONTEXT_INIT = 4 (see section 2). On Mac hosts the granule issue above applies.
- Guest-side work for any 3D path: a Mesa guest driver (virgl or venus) plus a kernel DRM virtio-gpu driver with the 3D parameters. A C2O guest driver would need a full Vulkan or GL stack (Mesa-scale) or a custom protocol. This is a large cost; for a first GUI, 2D only (no 3D) is the realistic target.

## 5. Frame pacing and presentation in VMs

- QEMU Cocoa display refresh: a 2022 patch "ui/cocoa: Take refresh rate into account" made the Cocoa display read the host monitor's refresh rate and pass it to the display listener via dpy_set_ui_info / update_displaychangelistener. (a QEMU mailing-list post on patchew.org (message id omitted) , and the July 2022 pull request a QEMU mailing-list post on patchew.org (message id omitted) ; merge state UNVERIFIED in the search text).
- A 2024 patch "cocoa: Remove deprecated CVDisplayLinkCreateWithCGDisplay() calls" proposes getting refresh rate from CoreGraphics or IOKit; merge UNVERIFIED. (a QEMU mailing-list post on patchew.org (message id omitted))
- Guest-visible vsync: none found. The virtio-gpu command set has no vblank event. The ramfb device has no timer. So a guest should assume it is not vsynced and pace by its own timer (e.g. a monotonic clock tick from the generic timer, CNTPCT_EL0 / CNTFRQ_EL0 on aarch64, which is architectural; UNVERIFIED against a primary Arm doc in this pass).
- Host refresh-rate query from the guest: no documented method found. UNVERIFIED: the display-change event and EDID (GET_EDID) carry mode and size, not refresh rate.
- Host display timing: a host-vendor forum thread reports the host's display-link callback clamped at 60 Hz in some configurations (host side only; not relevant to the guest's pacing).

## 6. Bare-metal M-series hardware (later; facts from Asahi docs)

- Asahi introduction page (https://asahilinux.org/docs/platform/introduction/, copyright 2022-2026): m1n1 is the usual third-party stage after the second-stage boot firmware; the second-stage boot firmware builds the firmware's own device tree (ADT) from template, system config and dynamic data; the kernel gets boot info by pointer chains including the ADT and framebuffer info. The schema is not strictly stable across OS versions but major changes are rare. The page does not mention a simple-framebuffer node. The page treats DCP firmware as stored in NOR/Preboot and loaded by the first-stage boot firmware/the second-stage boot firmware, and gives sizes (DCP about 9.5 MB, about 2.5 MB compressed; AGX about 2.5 MB, about 150 KB compressed).
- DCP: the SoC's display coprocessor runs its own firmware; the boot firmware initializes it before the OS (search snippets and the Asahi Feb 2026 progress report, https://asahilinux.org/2026/02/progress-report-6-19/). Asahi relies on the boot firmware to init DCP and allocate the framebuffer rather than driving DCP itself (per search snippet of that report; UNVERIFIED in full text). DCP support is in the Asahi kernel tree rather than mainline per the M1 feature table (https://asahilinux.org/docs/M1-Series-Feature-Support, 404 on fetch; from search snippet only).
- simple-framebuffer node from m1n1 / bootloader: not documented on the pages read. UNVERIFIED. Treat as "the boot firmware gives a framebuffer address, stride, size and format via boot info; m1n1 passes it on" per the intro page.
- AGX GPU documentation: the Asahi post "Tales of the M1 GPU" (2022-11-29, https://asahilinux.org/2022/11/tales-of-the-m1-gpu/) says the GPU was reverse-engineered (no official vendor docs), the GPU has an ASC coprocessor running RTKit firmware that handles power, scheduling, preemption, fault recovery and counters, all host communication goes through firmware via shared-memory structures, the firmware uses the GPU MMU page tables, and the vendor changes structure definitions between firmware versions. The team documented the interface in public blog series and code. For a clean-room driver: the interface knowledge is public from Asahi's writeups, but relying on it is a legal and licensing question for the project (not assessed here).
- Note on clean-room: Asahi's public docs and blog posts are facts-level sources. Using them as a spec reference is a policy decision for C2O; code from Asahi projects must not be copied.

## 7. QEMU version and recent display/virtio-gpu changes

- Latest stable on the QEMU download page (read 2026-12-01): QEMU 11.1.4, released Nov 28 2026; previous stable 11.0.5 (Sep 28 2026); 11.2.0-rc2 (Nov 26 2026) is an RC. (https://www.qemu.org/download/)
- QEMU 11.1.0 release announcement: 3200+ commits from 285 authors; a new standalone qemu-vnc server (for `-display dbus`). (https://www.qemu.org/2026/08/11/qemu-11-1-0/ ; release date 2026-08-11 from URL, the page text was not fetched)
- virtio-gpu changes in the 11.1 cycle (patch pull requests, hardening): blob iov size validation; a VGA scanout out-of-bounds fix; vhost-user-gpu integer overflow fix; checks on scanout stride against width; caps on submit_3d buffer allocation. (a QEMU mailing-list post on patchew.org (message id omitted) , a QEMU mailing-list post on patchew.org (message id omitted)). These are guest-triggerable bug fixes; a guest that submits bad blob/scanout values must now be rejected.
- Changelog: https://wiki.qemu.org/ChangeLog/11.1 (not fetched).
- The QEMU virt and fw_cfg doc pages read in this pass are version 11.1.92 (dev).

---

## What C2O should do first

1. Start with a simple linear framebuffer: `-device ramfb` if the firmware path works on virt (UNVERIFIED on aarch64; test with HVF). Write `etc/ramfb` through the fw_cfg DMA interface (big-endian struct: addr u64, fourcc, flags, width, height, stride, all be32 except addr). Use XRGB8888 (UNVERIFIED that it is accepted; check QEMU's fourcc table). Keep the framebuffer in guest RAM, so frame pacing is software only.
2. Find fw_cfg, virtio-mmio and PCIe ECAM addresses from the DTB, not from constants (virt addresses change between QEMU versions, per the virt page).
3. Plan virtio-gpu 2D next (`virtio-gpu-pci` is the virt recommendation; virtio-mmio variant is possible): implement GET_DISPLAY_INFO, RESOURCE_CREATE_2D, RESOURCE_ATTACH_BACKING, SET_SCANOUT, TRANSFER_TO_HOST_2D, RESOURCE_FLUSH, and the display-change event. Use the numeric codes in section 2 but confirm each against spec section 5.7 (not read in full).
4. Pace frames in software from the generic timer; treat RESOURCE_FLUSH completion as the present point. Do not assume vsync.
5. Defer 3D (virgl, Venus, native context). They need a full guest GL/Vulkan stack and blob memory; Mac-host support for Venus is still in review upstream.
6. Get the spec right before coding: download the full OASIS v1.2 CS01 section 5.7 (the HTML fetch is truncated; the PDF or tex source may work) and check the feature bits, queue indexes, and device ID.
7. Keep bare-metal M-series display (DCP, AGX) as a later track. Use Asahi's public writeups for facts only; decide the clean-room policy first.
8. Check the QEMU 11.1 wiki changelog for virtio-gpu items before pinning a QEMU version for the test setup (11.1.4 is current stable per the download page).

## UNVERIFIED (summary)

- virtio GPU device ID value (16) and virtqueue indexes: not read in the spec text.
- Exact feature and command semantics beyond the header names: spec section 5.7 not read.
- OK_CAPSET response code (0x1103 guessed); the header snippet gave OK_EDID = 0x1104 only.
- Whether ramfb works on `-M virt` aarch64 and which fourcc values are accepted.
- fw_cfg MMIO base address and DT compatible string on virt; pci-host-ecam-generic compatible name; virtio-mmio slot addresses.
- Whether v1.3 spec is final on 2026-12-01 (page read shows CSD01, 2023-10-06).
- Whether Venus-on-Mac-host patches are merged in any QEMU release.
- Whether native context or gfxstream run on Mac hosts.
- Whether QEMU Cocoa refresh-rate patches are merged (2022 one likely; 2024 one unknown).
- Guest refresh-rate query method: none found.
- Asahi simple-framebuffer node details; M1 feature table content (404 on direct fetch).
- UTM device mapping for ARM64 (which card = which QEMU device).
- Architectural timer facts (CNTFRQ_EL0, CNTPCT_EL0) are from general Arm knowledge, not from a primary doc read here.
