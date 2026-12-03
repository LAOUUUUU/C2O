# 015: One kernel display, a contiguous frame, one virtio core for both transports, one input event

**Date:** 2026-12-01 · **Status:** accepted (G1-G3)

## Decision
- **One primary display behind a small kernel API** (`display.h`): mode,
  a CPU-drawn frame in kernel memory, flush of damaged rectangles, mode
  changes, cursor, and a lock-free panic takeover. virtio-gpu is preferred;
  **ramfb stays as the fallback**. Drivers register with a priority; the
  rest of the kernel never sees which one is in use.
- **The frame is physically contiguous kernel memory from a boot carve-out**
  (runs of adjacent 4 MiB buddy blocks found while RAM is unfragmented),
  used by both drivers: ramfb needs it, and virtio-gpu then needs only one
  backing entry and the kernel one linear pointer, with no mapping window
  of its own (vm.c stays untouched). A mode bigger than the frame carves a
  new one at that time and may fail when memory is fragmented; the display
  then keeps its old mode.
- **One pixel format, XRGB8888** (`0x00RRGGBB`), on both devices.
- **A surface is valid only under the display lock.** Frames can move on a
  host resize; drawers outside the boot tests hold `display_lock` while they
  draw and flush, and a resize (mode, redraw, flush) is one locked step. The
  old frame is freed only after the new one is published and the device
  has detached it.
- **The boot frame draws the brand's own C2O mark** from its polygon
  geometry (generated header, even-odd fill, small mark under 96 px), not a
  hand-drawn approximation, so the screen and the brand files agree.
- **Every wait on a device has a deadline** (3 s, a watchdog in the
  driver's worker thread), and a failed start abandons the device so the
  fallback can take over.
- **The virtio core handles legacy (Version 1) and modern (2 and 3) MMIO
  transports** with one queue layout: QEMU's `virt` defaults to legacy and
  UTM uses PCI anyway, so legacy can't be skipped. Transports beyond MMIO
  (virtio-pci, G-utm) plug in under the same queue code.
- **Everything a device writes is checked**, and a device that breaks the
  ring rules gets its queue marked broken and is no longer used, rather than
  trusted. Exception, found by observation: a chain with nothing writable
  has its used length ignored (QEMU's virtio-input status queue reports the
  bytes it read).
- **Batched virtio-gpu flushes, completion by interrupt, no vsync.** The 2D
  command set has no vblank event (spec 5.7); a finished flush means "handed
  over". Frame pacing will come from the kernel's own timers (K10).
- **Host size changes are followed by the kernel** (display event → a worker
  thread → new mode → redraw through a replaceable function) so the boot
  frame, and later the console, always fill the window.
- **The panic path re-initialises the device** (reset, queue 0 in memory set
  aside at start, a new resource on the same frame, polled with a time
  limit) instead of trying to reuse queues another CPU may have left half
  written.
- **One kernel input event** (`struct input_event`, 24 bytes: time in ns,
  device, type SYNC/KEY/REL/ABS, code, flags, value) and **one kernel queue**
  for now (G5 adds per-device files). **Key and axis codes keep the
  numbering virtio-input carries** (the evdev numbering the spec refers to):
  a code names a key position; USB HID (G-utm) will map its usages onto the
  same codes. Absolute axes are scaled to 0..65535. A full queue drops until
  a SYNC fits and marks that SYNC, so readers resynchronise.
- **Lock keys live in the kernel** (Caps, Num, Scroll), sent to every
  keyboard's LEDs through its status queue.
- **Not the `Driver` registry:** display and input start from two calls
  after `vfs_init` (they need the page allocator, threads and interrupts,
  which don't exist when the registry runs).

## Why
- The plan's first goal is pixels and keys on the machines we test on
  (QEMU `virt`, TCG and HVF), with exact, scriptable tests: screendumps by
  hash and QMP input scripts by event log. A single primary display and a
  single queue are enough until the window server (G9) and per-process
  devices (G5) exist.
- A contiguous frame costs a few spare MiB and removes a whole mapping
  layer; the carve-out runs before anything fragments memory.
- Keeping the codes the transport carries avoids a translation table that
  would have to be invented now and changed later; the numbers are facts of
  the virtio interface, not borrowed code.
- Re-initialising on panic is the only path that can't deadlock on, or
  trust, state another CPU was changing when it stopped.

## Consequences
- G4 draws its console through `display_set_redraw` and the panic QR
  through `display_panic_surface` + `display_panic_present` (the
  `struct panic_screen` hook of the panic QR branch).
- G5 turns the API into `/dev/display0` and `/dev/input/N` with kernel-owned
  buffers; the kernel queue becomes per device.
- Lock ranks 44 (fw_cfg), 45 (a virtio device's queues) and 47 (the input
  queue) are new; they are asked for in STATUS.md (Requests) to be added to
  `spinlock.h` and the registry.
- The virtio-gpu interrupt handler loops until InterruptStatus reads 0:
  required on an edge-triggered line that stays high while any bit is set.
