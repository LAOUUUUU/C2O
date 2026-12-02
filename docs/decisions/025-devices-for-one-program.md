# 025: Display and input for one program (G5)

**Date:** 2026-12-01 · **Status:** accepted (G5; the window server, G9,
will be the program that holds these devices)

Plan: [research/desktop/RESEARCH.md](../../research/desktop/RESEARCH.md)
(sections 2.1, 3 and 7, milestone G5). Module page:
[docs/modules/devices.md](../modules/devices.md). Builds on
[015](015-display-input-virtio.md) (the display and input drivers),
[022](022-text-console.md) (the console as the display's client) and
[023](023-shared-memory-objects.md) (shared-memory objects).

## Decision
- **Devices are files, owned by being open.** `/dev/display0` and
  `/dev/input/N` (one per input device, numbered as the kernel found them)
  are devfs nodes. Opening one for reading and writing claims it (a
  read-only open is `C2O_EINVAL`, so a stray `cat /dev/input/0` can't take
  the keyboard from the console, where Ctrl-C couldn't reach it); while any open file on it exists
  (in any process, through any fd or dup), every other open is
  `C2O_EBUSY`. Closing the last fd gives it back, and exit and kill close
  fds, so a crash or a kill gives the device back too. No first-come race
  is closed here: until users exist (G13) the rule is "whoever opens first"
  (the plan's init will open them first and hand them to the server).
- **Two optional vnode hooks for that, `open` and `close`**, asked before
  an open file is handed out and told when its last reference goes, both
  outside the VFS lock (they may sleep). A third, `devctl`, carries device
  control. Files that aren't devices answer `devctl` with `C2O_EINVAL`.
  devfs gains nodes drivers add at boot, with one level of subdirectory
  (`/dev/input/`).
- **One new call, `devctl(fd, op, arg, len)` (64).** `arg` is exactly
  `len` bytes, fixed-size structures per op (FLUSH: an 8-byte header and
  16-byte rectangles); a wrong length is `C2O_EINVAL`, an unknown op
  `C2O_ENOSYS`. Ops that answer are checked writable before anything
  happens, and if another thread unmaps the answer meanwhile a MAP closes
  the fd it made, so a program never holds an fd it wasn't told about. The checks
  live in pure code (`devctl_core.cpp`) behind an environment of calls, so
  the host fuzzes all of them under ASan.
- **The program never sees physical memory or the scanout.** MAP hands
  it an fd on a kernel-owned shared-memory object sized for the mode
  (rows of `width * 4` bytes); FLUSH copies the named rectangles (clipped
  to the buffer and the mode) into the kernel's frame and shows them, under
  the display lock. A copy costs a few milliseconds a full frame, but the
  frame can move (host resizes), the console and the panic screen draw into
  it, and the program may keep its mapping after closing the device:
  copying keeps all of that safe and simple. Scanning out of the program's
  buffer directly (virtio-gpu resources backed by the object's pages) is
  left for G9, once the window server measures the copy.
- **Generations instead of resize events.** Every mode change counts
  one generation. A buffer belongs to the generation it was mapped in;
  FLUSH with an old one is `C2O_ESTALE`, and the program asks INFO and MAP
  again. While a program owns the screen a host resize clears the frame to
  black instead of drawing the boot frame or the console.
- **The console steps aside.** Acquiring the screen suspends the
  console (the display's G4 client): it keeps collecting text into its
  cells and draws nothing; on release it resumes on the current frame and
  repaints itself on its flush thread. Owning an input device sends its
  events to the owner's own ring (512 events, the kernel queue's drop
  rule) instead of the kernel queue, and keys stop typing into the
  console. Reads return whole 24-byte events; non-blocking reads by
  `INPUT_SET_FLAGS`.
- **Pacing without a vblank.** virtio-gpu's 2D command set has none (and
  ramfb nothing at all), so FLUSH returns once the device has the pixels
  and WAIT sleeps to the next tick of a 60 Hz clock from the generic
  counter, as fine as the scheduler's timer (K10's finer timers make it
  exact). It is interruptible.
- **The panic screen keeps working** unchanged: it draws into the frame
  without locks, whoever owns the screen. A deliberate panic op exists
  only when booted with `c2o.g5=panic`, for the boot case that proves it.
- **A claim ends with the last reference to the open file**, as every
  file's does: a thread blocked in a read (or a WAIT) holds one, so
  closing the fd in another thread gives the device back only when that
  read returns (an event, a signal, the process ending). Exit and kill end
  every thread first, so they always give it back.
- **Lock order:** the device's own sleeping lock, then the display lock,
  then a process's fd table (MAP installs an fd). Close runs outside the
  VFS lock, so nothing takes the device lock inside an fd table or the
  VFS lock.

## Considered
- **Claiming in devfs's lookup** (no VFS change): any `stat` of a claimed
  device would fail, and a VFS that looks a name up twice would refuse
  itself. Hooks at open and close say what is meant.
- **Mapping the frame itself into the program** (`shm_create_phys` over
  the carve-out): no copy, but the frame moves on resize, the console and
  panic screen share it, and a program that keeps its mapping after
  closing could scribble over the console. Kept for a later direct-scanout
  path that gives the program its own scanout resource instead.
- **ioctl-style variable payloads** with a size prefix: one exact length
  per op is simpler to check and to fuzz; ops get new numbers when they
  change.

## Consequences
- G9 builds on these devices unchanged: the window server opens
  `/dev/display0` and the input devices, maps the buffer and flushes damage.
- K11b (wait on many) will let one thread wait on input and pacing
  together; until then a program polls with non-blocking reads and WAIT
  (paint) or uses threads.
- Native call 64 and decision 025 were assigned by the coordinator;
  the vnode hooks touch `vfs.h`/`vfs.c` (K10's lane): two small hunks.
