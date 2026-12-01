# C2O desktop input path: external research

Read 2026-12-01 by a Haiku research agent.

**Clean-room flag (added by the `gui` session):** this pass read Linux UAPI headers (`virtio_input.h`, `input-event-codes.h`; a Fuchsia driver header was cited) for interface facts. docs/CLEANROOM.md prefers specs and QEMU *docs*; before G1-G3 these facts are re-derived from the OASIS virtio spec (PDF/TeX) and QEMU documentation, or the coordinator records an exception for hardware-interface constants. No code from them is to be used.

Scope: keyboard, mouse, tablet, later touchpad, on QEMU `virt` (M-series Mac host, HVF) and UTM, later bare-metal M-series hardware. Every number below is either read from a page (URL and page date or version given) or marked UNVERIFIED. Nothing is copied from Linux, QEMU or libinput code; the Linux header is used only as a code-number reference.

Coverage note: the OASIS virtio 1.2 page was 334k characters and the input chapter (5.8) was not reached in the fetched portions. The virtio device ID and virtqueue layout below come from search snippets and a Linux UAPI header, so they are marked accordingly. The xHCI revision, HID boot report sizes and the UTM input settings page were not confirmed.

---

## 1. virtio-input (virtio spec)

- Spec version: "Virtual I/O Device (VIRTIO) Version 1.2", Committee Specification 01, 01 July 2022 (https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html, page shows that date). Section 5.8 "Input Device" with subsections 5.8.1 Device ID, 5.8.2 Virtqueues, 5.8.3 Feature bits, 5.8.4 Device configuration layout, 5.8.5 Device Initialization, 5.8.6 Device Operation; conformance in 7.3.11 "Clause 34" (same page, table of contents).
- Device ID 18 for the input device: UNVERIFIED against the spec text. A 2014 OASIS virtio-dev list thread and a 2018 spec-source patch list it as 18 (https://lists.oasis-open.org/archives/virtio-dev/201810/msg00024.html, search snippet). A Fuchsia driver header also cites 5.8.2 for the virtqueues (https://fuchsia.googlesource.com/fuchsia/+/HEAD/src/ui/input/drivers/virtio/input.h).
- Virtqueues: queue 0 = eventq (device to driver: input events), queue 1 = statusq (driver to device: LED/feedback). Buffers on eventq are device-writable and at least `sizeof(struct virtio_input_event)`. Source: the 2018 patch snippet only. UNVERIFIED against 1.2 text.
- `struct virtio_input_event` (from the Linux UAPI header, a code reference): `__le16 type; __le16 code; __le32 value;` total 8 bytes (size derived from field types, not stated in the header). Source: https://raw.githubusercontent.com/torvalds/linux/master/include/uapi/linux/virtio_input.h (fetched; file date not shown).
- Config select values (enum `virtio_input_config_select`, from the same header): UNSET=0x00, ID_NAME=0x01, ID_SERIAL=0x02, ID_DEVIDS=0x03, PROP_BITS=0x10, EV_BITS=0x11, ABS_INFO=0x12. The config space has a `select` byte and a `subsel` byte; the driver writes the pair, then reads `size` and the payload. Spec wording on this scheme: UNVERIFIED (not reached).
- `struct virtio_input_absinfo` (header): `__le32 min, max, fuzz, flat, res`. `struct virtio_input_devids` (header): `__le16 bustype, vendor, product, version`.
- Event codes follow Linux evdev numbering (the spec says so; sentence not read, UNVERIFIED). Numbers read from the Linux `input-event-codes.h` (https://github.com/torvalds/linux/blob/master/include/uapi/linux/input-event-codes.h, fetched; date not shown): EV_SYN 0x00, EV_KEY 0x01, EV_REL 0x02, EV_ABS 0x03, SYN_REPORT 0, BTN_LEFT 0x110, BTN_RIGHT 0x111, BTN_MIDDLE 0x112, REL_X 0x00, REL_Y 0x01, REL_WHEEL 0x08, REL_WHEEL_HI_RES 0x0b, ABS_X 0x00, ABS_Y 0x01, KEY_ESC 1, KEY_A 30, KEY_LEFTSHIFT 42.
- Licensing: the event numbering is a set of published constants (the evdev ABI). Using the numbers as plain constants is not a copy of GPL code. Do not copy the header text or comments; write our own constant table from these numbers and cite the source.
- Absolute ranges (ABS_X/ABS_Y min/max) come from the device's ABS_INFO config query, not from a fixed number. Do not hard-code a range until read from the device.

## 2. QEMU virtio input devices (host-side)

- QEMU device names (`virtio-keyboard-device`/`-pci`, `virtio-mouse-*`, `virtio-tablet-*`, `virtio-multitouch-*`): the QEMU virtio-input doc URL (https://www.qemu.org/docs/master/system/devices/virtio-input.html) returned HTTP 404 when fetched. Device names: UNVERIFIED for this research pass.
- Host cursor feel: QEMU's USB tablet documentation says a pointer with absolute coordinates "is able to report the mouse position without having to grab the mouse" (https://www.qemu.org/docs/master/system/devices/usb.html, doc for QEMU 11.1.92). The same reasoning applies to an absolute virtio tablet: the tablet avoids the grab. Exact ABS range of the virtio tablet: UNVERIFIED.
- UTM's own guide says mouse capture is needed when "you have issues with the mouse", press the capture button, and "Press Control+Option together to exit mouse capture mode" (https://docs.getutm.app/guides/windows/, page date not shown). That confirms grab is the default fallback; it does not name virtio devices.
- QEMU's cocoa display (Mac host) and UTM pass-through of virtio-input: UNVERIFIED (no page read).

## 3. UTM ARM64 guests and USB HID

- UTM does not document its ARM64 input-device settings in the pages fetched. One search returned UTM v4.7.4 release notes: "When PS/2 device is enabled, no longer create USB mouse and keyboard devices" (https://sourceforge.net/projects/utm.mirror/files/v4.7.4, release notes). Confirmation that UTM ARM64 guests default to USB HID: UNVERIFIED; treat as likely, test it.
- QEMU xHCI: "QEMU has XHCI host adapter support" with `-device qemu-xhci`; "which should be the case for any operating system released around 2010 or later" (https://www.qemu.org/docs/master/system/devices/usb.html, QEMU 11.1.92). Input devices in that doc: `usb-kbd` ("Standard USB keyboard. Will override the PS/2 keyboard (if present).") and `usb-tablet` ("Pointer device that uses absolute coordinates (like a touchscreen)"). Same page.
- Pitfall: a Red Hat bug report on QEMU/KVM ARM64 describes a single `usb-tablet` as the only HID device, with the keyboard dead while the pointer worked (https://issues.redhat.com/browse/RHEL-142539, search result only). Not UTM-specific; test it before relying on a lone tablet.
- Pitfall: a Parallels forum thread reports ARM64 Linux guests losing keyboard and mouse after the kernel loads, with xHCI slot errors and a "Max number of devices this xHCI host supports is 32" message (https://forum.parallels.com/threads/keyboard-and-mouse-randomly-not-working-at-boot-linux-arm64.359758/post-913522, search result only). Not UTM-specific.
- xHCI spec revision: the search did not confirm "revision 1.2, June 2019". The only dated copy seen was an unofficial Scribd file labelled Rev 1.2b, April 2023, marked Intel Confidential; not used. Official xHCI revision and date: UNVERIFIED. Get it from Intel's USB specifications page (https://www.intel.com/content/www/us/en/products/docs/io/universal-serial-bus/universal-serial-bus-specifications.html), which was not fetched because the xHCI link redirected to an Intel corp redirector.
- HID class: "Device Class Definition for HID 1.11", version 1.11, no date shown on the page (https://www.usb.org/document-library/device-class-definition-hid-111, fetched). HID Usage Tables: version 1.7, no date shown (https://www.usb.org/hid, fetched). The Boot Interface appendix and the 8-byte keyboard and 3-byte mouse boot report sizes: UNVERIFIED (the PDF was not read).
- Minimum to read a USB HID keyboard and mouse (outline; every step UNVERIFIED against the specs until read): PCI-attach the xHCI controller, reset it, set up the command, event and transfer rings and the device-context base array; enumerate the port, address the device, read the descriptors; select the HID boot-protocol interface; poll the interrupt-IN endpoint. Keyboard boot report, mouse boot report and tablet report-descriptor parsing: UNVERIFIED sizes and layouts.
- Practical test plan: use a single xHCI controller with one `usb-kbd` and one `usb-mouse`, check input after the kernel loads (not only in firmware), and log the enumeration. Do not depend on a lone `usb-tablet`.

## 4. Keyboard path: scancodes, keycodes, keysyms, layouts

- Unicode CLDR keyboard data: UTS #35 Part 7 "Keyboards" (LDML Keyboards). Version: CLDR 49, tr35-79 dated 2026-10-21 (https://unicode.org/reports/tr35/tr35-keyboards.html, fetched). It defines an interchange format for keyboard mappings, with layers and modifiers, and uses transforms for dead keys (for example combining circumflex plus "e" gives "e with circumflex"). Licence: the page points to the Unicode Terms of Use for Technical Reports. Using the spec and the layout data is allowed under those terms; check the exact terms text before shipping layout data (licence terms: UNVERIFIED in full).
- Keycode to keysym: the Linux KEY_ numbers above (KEY_ESC 1, KEY_A 30, KEY_LEFTSHIFT 42) are a usable keycode table, but the mapping from scancode to keycode for USB HID usages is UNVERIFIED (not read).
- Key repeat default timing (delay and rate): UNVERIFIED (not read). Do not hard-code until a source is read.
- Modifier handling and dead-key composition: the CLDR transform model above is the reference for compose and dead keys. Input-method details come in section 6.

## 5. Pointer feel, scroll

- libinput pointer acceleration (documentation for libinput 1.32.0, https://wayland.freedesktop.org/libinput/doc/latest/pointer-acceleration.html, fetched):
  - Profiles: adaptive (default) takes device speed into account; flat is a constant factor with 1:1 movement.
  - Speed is measured from the average of recent deltas in one direction; a direction change or a time gap resets the measurement.
  - Maximum deceleration factor 0.3; maximum acceleration factor 3.5.
  - Devices above 1000 dpi use linear acceleration; lower dpi accelerates sooner.
  - The speed setting is -1 to 1 in the libinput config (the page did not state the range; the default is 0.0). The -1..1 range: UNVERIFIED on the page read.
  - Use this as a documented model for our own curve; do not copy its code.
- Scroll with momentum (inertia): UNVERIFIED (not read). Plan: model momentum as a decaying velocity after finger lift; no numbers yet.
- High-resolution wheel: the Linux REL_WHEEL (0x08) and REL_WHEEL_HI_RES (0x0b) constants are the evdev pair; the hi-res divisor (120 units per notch in evdev docs) is UNVERIFIED for this research pass.

## 6. Text input for non-Latin scripts

- Wayland text-input-v3 (wayland.app mirror, https://wayland.app/protocols/text-input-unstable-v3, protocol version 2; page warns the protocol is "experimental and backward incompatible changes may be made"). Client requests: enable, disable, set_surrounding_text (text capped at 4000 bytes, offsets in bytes), set_cursor_rectangle (surface-local, applied on next commit), set_content_type (hint bitfield and purpose enum), commit. Events: enter, leave, preedit_string (cursor -1/-1 hides cursor), commit_string, delete_surrounding_text, done (serial equals commit count; apply order is preedit, commit, delete).
- Input method v2 (https://wayland.app/protocols/input-method-unstable-v2, protocol version 1, experimental). Objects: input method (at most one per seat), popup surface (role input_popup, places the candidate window near the cursor), keyboard grab. Events: activate, deactivate, surrounding_text, text_change_cause, content_type, done. Requests: commit_string, set_preedit_string (cursor begin/end in bytes), delete_surrounding_text, commit (serial).
- What an IME needs in our OS: a preedit (composing) string with cursor, a commit path, surrounding text for context, cursor rectangle for the candidate popup, and content purpose (password, number, URL) so the IME can switch modes. The compositor owns focus and the popup position.
- Note for C2O: these are public protocol docs; design our own message set from the requirements above. Do not copy the XML.

## 7. Touchpad gestures (later, bare metal) and M-series internal input

- Multi-finger gesture recognition basics: UNVERIFIED (not read). Working model for planning only: track contacts by ID, classify swipe by average displacement of N contacts over time, pinch by change in mean distance; thresholds are to be measured on hardware.
- Asahi Linux docs (https://asahilinux.org/docs/, fetched): the home page says the docs cover the platform of Mac computers with M-series SoCs, with sidebar pages on M1-series feature support and on the platform's subsystems (titles only; bodies not read). The keyboard/trackpad transport (SPI or HID) is UNVERIFIED: read those two pages before planning drivers.
- Licence reminder: the Asahi docs are not a code source for us; use only facts from them.

---

## What C2O should do first

1. Read virtio 1.2 section 5.8 in full (chapter at the cs01 HTML; the fetch cut off before it). Check: device ID 18, eventq/statusq, event struct, the select/subsel rules, ABS_INFO size, and the Linux-numbering sentence. Until then, treat the ID and queue layout as UNVERIFIED.
2. Start with virtio-keyboard and virtio-tablet (absolute pointer, no grab) under QEMU HVF, with the virtio-mmio or virtio-pci transport the kernel will use. Confirm the QEMU device names from the QEMU docs at their current URL (the old one 404'd).
3. Plan a USB xHCI + HID boot-protocol path as the second route, because UTM guests very likely use USB. Get the official xHCI revision from Intel's page and read the HID 1.11 Boot Interface appendix for report sizes before coding.
4. Write our own keyboard table from the CLDR keyboard model (use LDML, check the Unicode Terms of Use text), and our own keycode table from HID usages; do not copy any layout file.
5. Build the pointer curve from the documented libinput model (adaptive and flat, factors 0.3 and 3.5 as reference), but measure feel on hardware.
6. Design the text-input interface on the text-input-v3 and input-method-v2 message set (preedit, commit, surrounding text, cursor rectangle, content purpose).
7. Defer touchpad gestures to bare metal; read Asahi's M1 and subsystem pages first.

## UNVERIFIED (not read, or only from a search snippet)

- virtio device ID 18 and the eventq/statusq order: snippet only; the 1.2 text was not read.
- virtio config select/subsel byte layout and rules: not read (only the constant values from the Linux header).
- Statement that event codes follow Linux evdev numbering in the spec: not read.
- QEMU virtio-input device names and ABS range: QEMU doc URL returned 404.
- Whether QEMU's cocoa display and UTM pass through virtio-input: not read.
- UTM ARM64 default input devices: not confirmed; only the v4.7.4 PS/2 note.
- xHCI revision and date: the "1.2 June 2019" claim was not confirmed.
- HID boot-protocol report sizes (8-byte keyboard, 3-byte mouse) and tablet descriptor parsing: not read.
- HID 1.11 document date: not shown.
- Key repeat default delay and rate: not read.
- Scroll momentum numbers and hi-res divisor: not read.
- Multi-finger gesture thresholds: not read.
- M-series keyboard/trackpad transport: not read (Asahi subpages not fetched).
- Full Unicode Terms of Use text as applied to CLDR layout data: not read.
- Date of the Linux input-event-codes and virtio_input.h files: not shown.
