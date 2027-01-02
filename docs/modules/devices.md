# Devices for one program: /dev/display0 and /dev/input/N (G5)

The first time a normal program, not the kernel, draws on the screen. A
program opens `/dev/display0` and the input devices it wants, maps a buffer
the kernel gives it, draws into it and flushes what changed; it reads
input events from the devices it holds. While it holds the screen the text
console steps aside, and it comes back when the program ends, however it
ends. Milestone G5 of the desktop plan
([research/desktop/RESEARCH.md](../../research/desktop/RESEARCH.md),
sections 2.1, 3 and 7); design choices in
[decisions/025](../decisions/025-devices-for-one-program.md). Builds on the
display and input drivers ([display.md](display.md)) and shared-memory
objects ([shm.md](shm.md)).

## For programs
```
fd = open("/dev/display0", READ | WRITE)       C2O_EBUSY if anyone holds it (READ only: C2O_EINVAL)
devctl(fd, DISPLAY_INFO, &info, sizeof info)   mode, generation, driver
devctl(fd, DISPLAY_MAP, &map, sizeof map)      a new fd on the buffer
buf = mmap(0, map.bytes, R | W, C2O_MAP_SHARED, map.fd, 0)
... draw into buf (rows of map.stride bytes, words 0x00RRGGBB) ...
devctl(fd, DISPLAY_FLUSH, &{gen, n, rects...}, 8 + 16 n)
devctl(fd, DISPLAY_WAIT, &w, sizeof w)         pace to a 60 Hz clock
in = open("/dev/input/0", READ | WRITE)        C2O_EBUSY if anyone holds it
devctl(in, INPUT_INFO, &ii, sizeof ii)         name, kinds (keyboard/mouse/tablet), lock lights
devctl(in, INPUT_SET_FLAGS, &NONBLOCK, 4)
read(in, events, 24 * k)                       whole struct c2o_input_event only
```
- **Call 64, `devctl(fd, op, arg, len)`:** `arg` is exactly `len` bytes:
  each op's fixed structure, FLUSH an 8-byte header and `count` 16-byte
  rectangles right after it. Results: 0 (MAP: the new fd), `C2O_EINVAL`
  (a wrong length or field, a file that isn't a device, FLUSH before MAP),
  `C2O_ENOSYS` (an op this device doesn't have), `C2O_EFAULT`,
  `C2O_ESTALE` (the mode changed), `C2O_EINTR` (WAIT, by a signal or a
  kill), `C2O_EAGAIN` (FLUSH: the device didn't take the frame).
- **Privilege:** opening either needs `C2O_PRIV_DEVICES` (U1,
  [permissions.md](permissions.md)); without it, `C2O_EPRIV`.
- **Exclusive:** an open for reading and writing claims the device (a
  read-only open is `C2O_EINVAL`); every other open, from any process, is
  `C2O_EBUSY` while one open file on it exists (dups and fds passed to
  children share that one file). Closing the last fd, exit and kill give
  it back. A read blocked in another thread holds the file too: the
  device comes back when it returns.
- **MAP** closes the fd it made again if the answer can't be written
  (another thread unmapped it after the check).
- **The buffer** is a kernel-owned shared-memory object (`C2O_T_SHM`)
  sized for the mode at MAP time: rows of `width * 4` bytes, whole pages.
  MAP again in the same generation gives another fd on the same object.
  The program may close the fd once mapped; the mapping keeps the object.
- **Generations:** every mode change (a host resize) counts one. FLUSH
  names the buffer's generation; after a change it is `C2O_ESTALE`: ask
  INFO and MAP again. While a program owns the screen, a host resize clears
  it to black; the program redraws.
- **FLUSH** copies the rectangles (clipped to the buffer and the mode;
  `count` 0 = everything; up to 64) into the kernel's frame and shows them;
  it returns once the device has the pixels. Pixels outside the rectangles
  are never touched. Rows are copied in whole 8-byte words (since G9.3). The
  copy reads the shared pages through the kernel's own mapping, not through a
  program's address: it can't fault, and PAN has no part in it. 1920x1080 takes
  0.3 ms under the hypervisor on the M3 (2.4 ms byte by byte).
- **WAIT** sleeps until the next tick of a 60 Hz clock from the generic
  counter and returns its number and the time. There is no vblank on
  virtio-gpu 2D or ramfb, so this is the pacing a program gets; it wakes
  on the first scheduler tick past the deadline (10 ms ticks today).
- **Input:** events from a device someone holds go only to that holder
  (a 512-event ring with the kernel queue's drop rule: when full, the next
  SYNC that fits carries `C2O_INPUT_F_DROPPED`); keys don't type into the
  console meanwhile. Codes are the virtio-input (evdev) numbers, absolute
  axes 0..65535 whatever the device's range. A read below 24 bytes is
  `C2O_EINVAL`; reads block for the first event unless non-blocking (then
  0 when none is queued) and are interruptible. INFO's `leds` says which lock keys
  are on: one state for all keyboards, kept also while a program has them (G9.4).
- **`DISPLAY_TEST_PANIC`** exists only when the kernel was booted with
  `c2o.g5=panic`: the boot case that shows the panic screen taking over
  from a program.

## How it fits together
```
open ─ vfs_open ─ vnode.open ─ disp_open: display_acquire (console suspended)
devctl ─ sys_devctl ─ vfs_devctl ─ vnode.devctl ─ disp_devctl
          copy in (≤ 1,032 bytes), check the answer is writable
          └ devdisp_call (devctl_core.cpp, pure) with the kernel environment:
              mode/generation · shm_create · shm_file + fd_install
              frame_lock (display lock, generation check) · devctl_copy
              display_flush_locked · sleep to the frame clock
close (last ref) ─ vfs_close ─ vnode.close ─ disp_close: buffer reference
          dropped, display_release (console resumes and repaints)
input_report (IRQ) ─ owned[device]? its ring + its waitq : the kernel queue
```
- **VFS hooks** (`vfs.h`): optional `open(v, flags)` (may refuse the
  open), `close(v)` (the open file's last reference is gone) and
  `devctl(v, op, io, len)`, all called without the VFS lock.
- **devfs** (`devfs.c`): `devfs_add(dir, name, vnode)` at boot (up to 32
  nodes, 4 subdirectories, names up to 15 bytes), `devfs_ino` for the
  driver's stat. `/dev` lists `console`, `display0`, `input`.
- **The kernel side** (`devdisplay.cpp`): `devices_init` (from
  `input_init`, after every input device started and before the console
  starts) adds the nodes. One sleeping lock per kind of device; lock order:
  that lock, then the display lock, then a process's fd table.
- **The display** (`display.cpp`): `display_acquire`/`display_release`/
  `display_generation`. While owned, mode changes keep the console
  suspended and clear the new frame.
- **Input** (`input.cpp`): `input_acquire`/`input_release` (a ring per
  held device) and `input_owner_read`.
- **The panic screen** draws into the frame without locks whoever owns
  the screen, exactly as before (G4).

## /bin/paint
The demo (`user/paint.c`, drawing in `user/paint_core.c` with c2o-gfx): a
toolbar of six colour swatches and a page; the left button paints with a
round brush, a click on a swatch picks its colour, a ring follows the
pointer (a tablet's absolute position or a mouse's motion). It keeps the
picture in a private canvas, composes the canvas and the ring into the
display buffer inside one damage rectangle per SYNC, and flushes only that.
It polls its devices without blocking and paces with WAIT; Esc on the
keyboard ends it. `paint -t N` is the boot cases' script (below),
`paint -crash` faults after its first frame, `paint -panic` asks for the
deliberate panic.

## Files
| File | What |
|---|---|
| `kernel/include/devctl.h` | The pure core's interface (environment, owner state, helpers) and `devices_init`. |
| `kernel/drivers/devctl_core.cpp` | Pure: every op's checks, MAP, FLUSH (clip, copy across pages), input INFO/SET_FLAGS, read sizes. |
| `kernel/drivers/devdisplay.cpp` | `/dev/display0` and `/dev/input/N`: the vnode hooks and the kernel environment. |
| `kernel/include/c2o_abi.h` | Call 64, the ops and their structures, `struct c2o_input_event`. |
| `kernel/include/vfs.h`, `kernel/fs/vfs.c` | The `open`/`close`/`devctl` hooks, `vfs_devctl`. |
| `kernel/fs/devfs.c` | Nodes added at boot, one level of subdirectory. |
| `kernel/drivers/display.cpp`, `input.cpp` | Ownership of the screen and of input devices. |
| `user/paint.c`, `user/paint_core.{c,h}` | The demo. |
| `user/g5test.c` | The rules seen from user space (boot cases). |
| `tests/host/test_devctl.c` | Host tests and fuzz of the core. |
| `tests/host/test_vfs_dev.c`, `tests/host/g5/initfs_dev.S` | Host tests of the hooks and devfs nodes. |
| `tests/host/g5/paint_replay.c` | paint's frames on the host (the goldens). |
| `tests/boot/cases.d/g5.sh`, `tests/boot/g5/` | Boot cases, scripts, the session and the goldens. |
| `mk/g5.mk` | Rules for all of it. |

## Tests
- **Host** (ASan + UBSan, in `make test-host`):
  - `test_devctl`: the copy in words against one byte by byte, for every start,
    width and alignment; buffer layout and limits; clipping at the edges and
    past 2^32; every op's lengths (short, long, zero), no display, unknown
    ops; MAP reuse within a generation, a new buffer after a mode change,
    refused allocations and fds; FLUSH before MAP, count 65, a length that
    isn't 8 + 16n, a count whose length would wrap, the caller's and the
    display's generations; the copy changes exactly the flushed rectangles
    and never row padding; a buffer smaller than its rectangle; input INFO
    (a name with no NUL), SET_FLAGS, read sizes; then **300,000 random
    calls** (random ops, lengths and bytes, mode changes, failing
    allocations and fds, the program drawing and closing fds) checked
    against a model of the frame and of every buffer reference (all freed
    at the end). Each buffer page and each argument is its own allocation,
    so one byte out of bounds stops ASan.
  - `test_vfs_dev`: the real `vfs_init` with an initfs holding only
    `/dev`; devfs nodes (names, duplicates, a full table, readdir order,
    inode numbers); an exclusive fake device (a second open refused with
    no reference left behind, a dup doesn't close it, close once and
    outside the lock, the device's own refusal), `vfs_devctl` on devices,
    the console and plain files.
- **Goldens:** `make g5-goldens` replays `tests/boot/g5/paint.session`
  (the events paint printed in QEMU, and its frames) through
  `paint_core.c` on the host, checks that its damage covered every changed
  pixel, and compares the frames' SHA-256 with `tests/boot/g5/goldens`
  (`goldens.py record` after looking at them).
- **Boot cases** (`make test-g5-boot`, and in `make test-boot`):
  - `g5-paint` (virtio-gpu), `g5-paint-ramfb`, `g5-paint-el2` (modern
    transport, EL2, 4 CPUs): `paint -t 4` on the tablet's scripted path
    (`paint.script`): each frame's screendump equals the golden, the
    events paint read equal the session's, and after paint ends the screen
    equals the console replay of the serial output (the console is back).
  - `g5-rules`: `g5test calls` (devctl's checks from user space, MAP +
    mmap + FLUSH, ESTALE, WAIT, input reads), `second` (a second open in
    the process, in a child, with a dup left), `crash` (paint faults) and
    `kill` (paint killed while it draws): the device comes back each time;
    then the screen is the console again.
  - `g5-mouse`: interactive paint on a relative mouse, keys going to paint
    (`x` doesn't reach the shell), Esc ends it, console back.
  - `g5-panic`, `g5-panic-ramfb`: `paint -panic` with `c2o.g5=panic`: the
    panic screen takes over from the program; its QR code (read off the
    screendump) holds the printed URL.
  - `g5-no-display`: no display, no `/dev/display0`; paint says so.
- **HVF by hand on the M3:** `DISPLAY_ACCEL=hvf sh tests/boot/cases.d/g5.sh build/c2o.img`.
- **Mutation checks:** `nice -n 15 python3 tests/boot/g5/mutate.py <scratch copy>`
  (42 mutants over the core, the VFS hooks, devfs, the kernel side, the
  display and input ownership and the call; never the live checkout): 39
  caught; `k-inbusy` and `k-check` are equivalent (`input_acquire` refuses
  a second owner too; a MAP that can't answer closes its fd again), and
  `k-resume` survives: after a resize while owned the console would draw
  over the program until its next flush, and no case screendumps that
  moment. The first run's survivors added the page-end, surface-edge and
  subdirectory-lookup checks.

## Traps
- Opening a device read-only is refused on purpose (a stray reader would
  steal the keyboard): programs open them `READ | WRITE`.
- A `c2o.test=` boot argument means "no init" (`run_test_hooks`): the
  panic case arms its op with `c2o.g5=panic` instead.
- `UFLAGS` and `ULIB` are set after `mk/g5.mk` is included: its rules use
  `=` and spell the library objects out.
- paint and its host replay must build with c2o-gfx's flags (no fused
  multiply-add), or the goldens differ between the host and the guest.
- The harness's `--at` actions with the same trigger run in the order
  given: put `dump` before `type` on the same prompt.

## Not done yet
Direct scanout from the program's buffer (a virtio-gpu resource backed by
its pages), the hardware cursor through devctl, mode setting by the owner,
a pacing wait that `wait_many` can watch (input fds already work there), a
permission model beyond "first opener" and `C2O_PRIV_DEVICES` (G13), more
than one display.
