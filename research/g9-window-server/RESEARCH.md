# Research: G9, the window server v1 (build plan)
**Date:** 2026-12-24
**Status:** build plan inside the approved desktop plan (Lao, 2026-12-01). G9.1 started 2026-12-24; the questions in section 10 are open and block nothing before G9.6.
**Base:** dev b616936. Decision number 035 is free for G9.

## Question
In what order do we build the window server, on which existing pieces, and
what is missing? The desktop plan
([research/desktop](../desktop/RESEARCH.md), sections 2, 3 and 7) already
decided the shape: one user-space server, client buffers in shared memory,
our own protocol, frames drawn by the server, CPU rendering. This page does
not reopen that. It adds the steps, the inside of the server, the limits, and
what the code says today.

**How sure:** file and line references were read in the code at b616936.
Nothing was built, booted or measured for this plan. Limits and budgets that
cite no source are proposals. No web research was needed.

## 1. What G9 can build on
| Piece | State | Where |
|---|---|---|
| Packets, encoder, decoder, whole-packet check | done, host-tested; no program uses it yet | `user/lib/win/win_codec.h:159` (`win_buffer_fits`), `win_proto.h` |
| Screen: INFO, MAP, FLUSH (up to 64 rectangles), 60 Hz WAIT, generations | done | `kernel/drivers/devctl_core.cpp:146-173`, `kernel/include/c2o_abi.h:609-676` |
| Input: one ring per held device, can be waited on | done | `kernel/drivers/devdisplay.cpp:237-272` |
| Shared memory: fixed size, all pages present, read-only handles | done | `kernel/core/vmcall.c:175-191`, [shm.md](../../docs/modules/shm.md) |
| Channels: 64 KiB and 16 descriptors a message, kernel-written sender | done | `kernel/core/chan.c:246-314` |
| Wait on up to 64 things with a deadline | done | `kernel/core/waitmany.c:92`, `c2o_abi.h:347` |
| Urgent threads (half of each 16 ms per CPU) | done, needs `URGENT` | `kernel/core/services.c:86`, [smp.md](../../docs/modules/smp.md) |
| Start a program as someone else, with chosen descriptors | done | `c2o_abi.h:123-142` |
| Drawing, text layout, glyph cache | done | `user/lib/gfx/gfx.h`, `user/lib/text/layout.h` |
| Screendump harness with input scripts and goldens | done | `tests/boot/display/harness.py` |

## 2. What is missing or differs from the plan
Each row says what G9 does about it. K1-K5 are the kernel requests of
section 6.

| # | Finding | Evidence | What G9 does |
|---|---|---|---|
| 1 | **No way to find the server.** Channels have no names, and `init` with a service list (B1) doesn't exist. `/bin/sh` is the first program. | `kernel/core/main.c:246-251`; research/system-services/RESEARCH.md:954 | A small supervisor, `/bin/desk`, starts the server and the programs and hands out a *connect end* (section 3.1). B1 takes that job over later. |
| 2 | **The shell can't hand anything on.** `spawnv` uses the old `spawn`: the child gets descriptors 0-2 and an empty environment. The shell also has no background jobs. | `user/lib/lib.c:84-88`, `user/sh.c:114-126`, `c2o_abi.h:110-126` | `desk PROGRAM...` starts the programs itself. The shell is not changed in G9. |
| 3 | **"The server owns the devices" is a privilege, not a rule about one program.** Any holder of `DEVICES` can open them first. Today every program is the system user with every privilege. | `kernel/fs/vfs.c:180`, `devdisplay.cpp:282-287`, [permissions.md](../../docs/modules/permissions.md) | `desk` opens the devices, passes them on, and closes its own copies. The server runs as a service user with `URGENT` only. Programs run as an ordinary user with no privileges. |
| 4 | **Two screen-sized buffers, not one.** FLUSH copies from the program's buffer into the kernel's frame. The plan budgets "one guest frame" (7.9 MiB at 1080p); it is 15.8, and 31.2 instead of 15.6 at 2560x1600. | `devctl_core.cpp:75-101`, desktop plan lines 581 and 641, decision 025 | Measure first (E1). Then K4. |
| 5 | **The FLUSH copy goes byte by byte.** | `devctl_core.cpp:26-30` and `133` | K3: copy 8 bytes at a time. Tiny change. |
| 6 | **The screen can't be waited on.** `wait_many` on `/dev/display0` is an error, and a host resize sends nothing. | `waitmany.c:38-39`; no `ready` in `devdisplay.cpp:192-194` | Pace with `wait_many`'s own deadline, not WAIT. Look at INFO every 250 ms until K1. |
| 7 | **No cursor plane for programs.** The driver has one (64x64), the device file has no operation for it. ramfb has none at all. | `kernel/include/display.h:65-66`, `kernel/drivers/virtio_gpu.h:44`, `devctl_core.cpp:149-172` | Draw the cursor into the frame first. It is needed anyway for ramfb and large cursors. K2 adds the plane. |
| 8 | **After lost input events the held keys are unknown.** A SYNC carries "dropped", but nothing gives the current state. The Caps Lock state at start is unknown too. | `kernel/drivers/input.cpp:93-118`, `devctl_core.cpp:180-209` | Treat every key and button as up after a drop. K5 fixes it properly. |
| 9 | **Client count is bounded by the wait.** 64 items, minus the connect end and up to 16 input devices. The machine has 64 processes at most. | `c2o_abi.h:347`, `kernel/include/input.h` (`INPUT_MAX_DEVICES`), `kernel/include/process.h:21` | 40 connections in v1. More are refused politely. |
| 10 | **Protocol limits times 40 exceed the kernel's.** 128 pools each would be 5,120 mappings; one process may have 4,096. | `win_proto.h:97-99`, `kernel/include/uvm.h:47` | Machine-wide caps next to the per-program ones (section 5). |
| 11 | **"No memory" on a channel can't be waited out.** `wait_many` still says writable. A naive loop would spin. | `chan.c:155-164` and `290-298` | On `C2O_ENOMEM` stop asking for WRITE and retry after 10 ms. |
| 12 | **The maker of a channel pays for both directions.** If the server made them, one flooder could use up the server's share (1/32 of RAM) for everyone. | `chan.c:297-303` | The **program** makes the channel and sends one end over. |
| 13 | **A dead process does not always close its channel.** A child holding a copy keeps it open. | `chan.c:123-135` (the last reference) | When a ping goes unanswered, ask `kill(pid, 0)`: only `C2O_ESRCH` means gone. `C2O_EPRIV` means alive (`signal.c:85-100`). |
| 14 | **Shared memory can't shrink.** The size is fixed at creation, so the usual attack is impossible. The *contents* can still change while the server reads them. | [decision 023](../../docs/decisions/023-shared-memory-objects.md) | See 15. |
| 15 | **c2o-gfx reads client pixels in place, as plain memory.** It clamps bad colours, but a channel byte divides by alpha and indexes a 256-entry table. If the compiler ever read alpha twice, a racing client could push the index past the end. | `user/lib/gfx/gfx_color.c:126-146` | The server copies each row into private memory before it decodes it. Opaque rows are a plain copy, so they need no decode. |
| 16 | **No fast path for opaque pictures.** Only solid colours skip load and blend. A full 1080p composite took 7.4-11.5 ms on the host. | `gfx_canvas.c:206-213` and `276-291`, [decision 016](../../docs/decisions/016-gfx-cpu-drawing-library.md) | The server has its own opaque row copy. c2o-gfx draws frames, corners, shadows, translucent parts. |
| 17 | **Fonts are not in a normal build.** They come from `FONT_DIR`. Development builds have two small test fonts. | [text.md](../../docs/modules/text.md) line 290, `mk/textdemo.mk` | Titles are left blank without a font, and the server says so once. Question 1. |
| 18 | **No keyboard layout in user space.** The only keymap is the kernel console's. | `kernel/include/input.h` (`input_key_char`) | The server gets its own US table, as data. More layouts come later. |
| 19 | **The protocol has more than the G9 row lists:** menus, clipboard, drag and drop, input methods, pointer lock. | `win_proto.h` requests 0x0040-0x0087 | They are answered safely but not offered (section 3.6). |
| 20 | **The protocol review with the M9 and W8 owners.** The plan says before G9 starts; decision 030 says before G9 is finished. | desktop plan line 551, decision 030 line 39 | It must happen before G9.7 at the latest, since frames and owned windows depend on it. |
| 21 | **Four glass names against three materials.** `BAR, PANEL, SHEET, LENS` in the protocol; `THIN, STANDARD, LENS` in c2o-gfx. | `win_proto.h:132`, `user/lib/gfx/gfx_glass.h:30-32` | Nothing in G9 (glass is drawn solid). G10 needs a mapping. |
| 22 | **The main stack is 64 KiB,** exactly one packet. | `c2o_abi.h:566` | Packet buffers never go on the stack. |

**One full-screen program today versus the server.** paint and textdemo open
the screen themselves. While the server holds it they get `C2O_EBUSY`, print
"the screen is in use" and end (`user/paint.c:210-214`). That is right, and
stays. Neither is ported in G9. The serial port keeps the shell's text; the
on-screen console steps aside and comes back when the server ends.

## 3. How the server is built

### 3.1 Starting, connecting, restarting
```
sh ── desk ─┬─ winserver   (service user, URGENT)  fds: log, screen, inputs, SERVER END
            ├─ program A   (ordinary user)         fd 3: CONNECT END, env C2O_WIN=3
            └─ program B
```
1. `desk` makes one channel and keeps **both** ends for its whole life. The
   server gets a copy of one end, every program a copy of the other.
2. A program makes its own private channel, writes `HELLO` into it, and sends
   the other end over the connect end. No answer is needed, so no round trip.
3. The server takes the new end. The kernel's sender of the connect message
   and of `HELLO` must be the same process, and so must every later packet's.
   Programs get no standard input, except the test program.
4. `WELCOME` carries a read-only state page.

What this gives:
- **A restart keeps the address.** Programs' connect ends stay valid because
  `desk` holds the server end too. Requests queued during the restart are
  served by the new server.
- **The connect end only carries requests.** The server never writes to it,
  so a program reading it finds nothing.
- **Weak spot:** the connect queue is shared (256 messages). A flooder can
  make others wait. The server empties up to 64 a turn, so it can't block it
  for good. `init` with one connect end per login session solves it later.

`desk` waits for its children. If the server ends unasked it opens the
devices again and starts a new one: after 0.1, 0.5 and 2 s. After the third
failure within 60 s it stops, and the text console stays on the screen.

### 3.2 When the server dies
- The kernel closes everything: the console returns (`devdisplay.cpp:151-157`)
  and every program's channel reports HUP.
- Programs' own buffers survive, as they made them. Windows, focus and
  serials are gone.
- The program library says "connection lost". A program may connect again and
  create its windows again, or end. Both are tested in G9.9.

### 3.3 Parts
The pure parts are plain C with no system calls, tested on the host under ASan
and UBSan. Files live in `user/winserver/`.

| Pure | Job |
|---|---|
| `session.c` | one program's protocol state: ids, objects, pending and current state, serials, limits. Takes a packet, gives a list of changes or an error |
| `outq.c` | one program's outgoing events: joins moves, `CONFIGURE`, `FRAME_DRAW`, `OUTPUT`, `SETTINGS`; its limit |
| `scene.c` | windows in order, sub-surfaces, popups, places, opacity; what is on a pixel |
| `damage.c` | up to 16 rectangles; when full, merge the pair that grows least |
| `compose.c` | scene + damage + row reader → pixels in the target buffer |
| `seat.c`, `keymap.c` | pointer, buttons, keys, focus, grabs, repeat, the state page's contents |
| `wm.c` | window rules: placing, sizes, configure serials, moving, resizing, states, activation |
| `frame.c` | the drawn frame: title, controls, corners, shadow, and what each part of it does when pressed |
| `pace.c` | when to compose; the time budget; statistics |

| Touches the system | Job |
|---|---|
| `sys.c` | channels, mappings, screen, inputs, clock, behind a small table of functions |
| `main.c` | the loop |

The host tests replace `sys.c` with a fake: a screen in memory, scripted
programs that send real packets through the real codec, and a clock that
moves only when told.

### 3.4 One thread, one loop
```
wait_many(connect end, inputs, programs; until the next deadline)
  1. input: read all, update the seat, queue events
  2. programs: in turn, at most 8 packets or 256 KiB each, 2 ms in all
  3. if something changed and it is time: compose, FLUSH, FRAME_SHOWN, FRAME_DRAW, RELEASE
  4. send what the outgoing queues hold
```
- **Why one thread:** no locks, and one order of events that tests can
  replay. FLUSH blocks the loop, so the cost of that is measured in E1. If it
  is too much, a flush thread comes in G9.3; the pure parts don't change.
- **Compose on more cores later:** `compose.c` works on one rectangle at a
  time and shares nothing, so 64x64 tiles over worker threads can be added
  without a redesign. Not in G9 unless the numbers demand it.
- **Frame time:** deadlines on a 60 Hz grid from the monotonic clock. Start at
  *deadline − repaint window* (7 ms at first, then p95 + 1 ms).
- **Idle means asleep.** No change, no wake-up, apart from the 250 ms look at
  the screen's generation until K1 lands.
- **Pings** go out only after input was sent to a program, at most once a
  second. An idle desktop sends none.
- **The urgent class** covers this thread. Its share is 8 ms of each 16; the
  budget is 5.

### 3.5 Buffers
- `POOL_CREATE`: map the object read-only for the claimed size. The kernel
  refuses anything that isn't shared memory or is too small
  (`vmcall.c:181-187`), with no other I/O on a foreign descriptor.
  Then close the descriptor.
- A strange descriptor (a file on a slow disk) could block in `close`. Such
  descriptors go to a small helper thread that only closes. This is the
  one exception to the single thread.
- The server composes from the program's current buffer and holds no copy of
  its own. A buffer is released once a newer commit has replaced it.
- **One pool per buffer in our library.** The server maps whole pools, so a
  program can only give an idle second buffer back if it has its own pool.
  The desktop plan's idle-window rule at scale 2 depends on this.

### 3.6 In the protocol, not offered in G9
| Request | Answer in G9 |
|---|---|
| `GLASS` | a solid `surface-1` fill, the mask drawn in the token's colour |
| `MENU` | checked and dropped; there is no top bar yet |
| `TEXT_STATE` | ignored; keys come as `KEY` with their text, as the protocol allows |
| `POINTER_LOCK` | `LOCK_STATE` off |
| `POINTER_WARP`, `WINDOW_ATTENTION`, `WINDOW_ICON` | ignored |
| `CLIPBOARD_SET`, `DRAG_BEGIN` | `OFFER_CANCELLED` |
| `OFFER_READ` | the pipe is closed, `OFFER_READY` says failed |

Clipboard and drag and drop need a step of their own after G9 and before G12a
(the Terminal needs copy).

## 4. The steps
Sizes: S = a short sitting, M = a full one, L = a long one (split it if it
grows). Every step ends with host tests, boot cases, a review, mutation checks
on a scratch copy and an updated `docs/modules/window-server.md`.

Rules for building side by side: G9.1 fixes the shared header `ws.h` and one
call per part in `main.c`. After that a step edits its own files plus its own
lines in `main.c`. Boot cases go in `tests/boot/cases.d/g9.sh`.

**The test program** `/bin/wintest` drives the boot cases. It may open several
connections at once. It waits for `FRAME_SHOWN`, then prints the harness's
own marker ("c2o: display: frame done TAG"), so the harness needs no
change. Goldens come from a host replay of the same scripts through the same
server code, as in G5 and G7.

### G9.1 First window (M): needs nothing
- **Adds:** `desk`, the server's skeleton, `win_client.c` (connect, send,
  receive), `/bin/winhello`: one plain rectangle with a drawn mark, in its own
  process, on a black screen. Subset: `HELLO, SYNC, POOL_CREATE,
  BUFFER_CREATE, SURFACE_CREATE` (window), `ATTACH, DAMAGE, COMMIT`; back:
  `WELCOME, SETTINGS, OUTPUT, DONE, CONFIGURE, BUFFER_RELEASE, FATAL`.
- **Files:** `user/desk.c`, `user/winserver/{ws.h,main.c,sys.c,session.c,
  scene.c,compose.c}`, `user/lib/heap.{c,h}` (paint's and textdemo's
  allocator, once), `user/lib/win/win_client.{c,h}`, `user/winhello.c`,
  `user/wintest.c`, `mk/winserver.mk`.
- **First failing tests:** host: `HELLO` gives `WELCOME`; a commit puts the
  buffer's pixels at the window's place and nowhere else; a commit before
  `HELLO` ends the connection. Boot: `g9-first` (one window, golden),
  `g9-first-ramfb`, `g9-after` (console back, all pages back),
  `g9-nopriv` (the program really has no privileges and can't open the screen).
- **Not yet:** input, frames, partial redraw, good behaviour under attack.

### G9.2 Programs that misbehave (L): after G9.1
- **Adds:** the complete object rules (every id rule, destroy, "gone" against
  "never made", pools outliving their descriptor), limits and accounting
  (section 5), the outgoing queue, turns, `PING`, death at any point.
- **Files:** `session.c`, `outq.c`, `user/winbad.c`.
- **First failing tests:** host: a model of ids and references against
  300,000 random packets; a queue that joins moves and drops nothing else;
  every limit at its value and one over. Boot, each beside a healthy window
  whose frame must still equal its golden and whose frame count must keep
  growing: `g9-bad-garbage`, `-flood`, `-hang` (never reads), `-kill` (killed
  between packets), `-huge` (sizes that would wrap), `-fds` (pipes and files as
  pools), `-forkhold` (a child keeps the channel of a dead parent).
- **Not yet:** a visible "not responding" mark (G9.6).

### G9.3 Many windows, damage, pace (L): after G9.1, beside G9.2
- **Adds:** order, overlap, hidden parts skipped, the damage list, private row
  copies, `FRAME`, `FRAME_DRAW`, `FRAME_SHOWN`, the 60 Hz loop, the urgent
  class, the statistics line.
- **Files:** `scene.c`, `damage.c`, `compose.c`, `pace.c`.
- **First failing tests:** host: **a damaged redraw equals a full redraw**
  over 100,000 random scenes; pixels outside the damage are never written; the
  merge rule against brute force. Boot: `g9-three` (three programs
  overlapping; raise, move, close, a golden after each), `g9-pace` (120
  frames, every token answered once and in order), `g9-hog` (the same with a
  busy loop on every CPU).
- **Not yet:** translucent windows, scaling, worker threads.

### G9.4 Input (L): after G9.3
- **Adds:** pointer and keyboard, click to focus, enter and leave, buttons with
  click counts, wheel, keys with text and repeat, the hold while a button is
  down, `POINTER_CAPTURE`, serials, named cursors and image cursors drawn into
  the frame, the state page. A temporary way out by keyboard, as Ctrl-C typed on
  it no longer reaches the console (the real one: G9.9).
- **Files:** `seat.c`, `keymap.c`, `cursor.c`, `desk.c`, `sys.c`; `wintest` prints events in the
  harness's format.
- **First failing tests:** host: a model that says which surface each event
  belongs to over 200,000 random scenes and events; a stale serial does
  nothing; focus out means all keys up; the state page never shows another
  program's business; dropped events leave no key stuck. Boot: `g9-input`
  (tablet script, exact event log, cursor in the goldens), `g9-mouse`,
  `g9-type` (a key reaches the focused window only, and never the shell).
- **Not yet:** pointer speed curves, other layouts, dead keys, touch.

### G9.5 Window rules (L): after G9.4
- **Adds:** `CONFIGURE` and its answer for every size change, min and max
  size, `WINDOW_PLACE` with `PLACE_WAIT`, filled, full screen, minimised,
  `WINDOW_DRAG` for moving and resizing (the edge opposite the pointer stays
  put), activation rules, `CLOSE`. It draws no frames: the plain bars are the
  first part of G9.6 (settled 2026-12-24, so that `frame.c`, `margin` and
  `scene.frame` have one owner).
- **Files:** `wm.c`.
- **First failing tests:** host: every order of configure, commit and new
  configure; a program that answers late or with another size; no size
  below min or above max in 200,000 random drags; a new window doesn't take
  the keyboard without recent input. Boot: `g9-move`, `g9-resize` (goldens
  halfway and at the end), `g9-states`.
- **Not yet:** tiling at the edges, animations (G11 and later).

### G9.6 The drawn frame (M): after G9.3, beside G9.4 and G9.5
- **First, before G9.5 starts:** plain bars, with their sizes, controls and
  edges, and what a point on them is (`scene.frame.hit`).
- **Adds:** Twinlight's opaque frame: title text, three controls at the left
  end, continuous corners (18), one soft shadow (y +8, blur 24, 30 %), active
  and inactive, both themes, `MERGED`, `NONE`, `WINDOW_AREAS`, the "edited"
  and "not responding" marks. It is a pure function from a description to
  pixels and hit areas, so it can be built without input; pressing its parts
  is joined up once G9.5 is in.
- **Files:** `frame.c`, `shadow.c` (one blurred mask per scale, stretched
  in nine parts), `user/lib/ui_tokens.h` (the colours of section 1.5).
- **First failing tests:** host: goldens in both themes at scale 1 and 2; what
  is drawn and what is hit come from one layout function; text contrast at
  least 4.5:1; a 1,024-byte title, right-to-left text and no font at all.
  Boot: `g9-frame`, `g9-nofont`.
- **Not yet:** glass, springs, final icons.

### G9.7 Popups, owners, layers (M): after G9.5 and the protocol review
- **Adds:** popups (flip, slide, shrink, outside press), sub-surfaces applied
  with their parent, owned and modal windows, sheets, floating level, opacity,
  click-through with its visibility floor, `src` and `dst` scaling, solid
  stand-ins for glass, the answers of section 3.6.
- **Files:** `popup.c`, parts of `scene.c` and `wm.c`.
- **First failing tests:** host: a popup is always on the output over 200,000
  random places; no circle of owners; a sub-surface never shows half a
  commit; scaled drawing against a simple reference. Boot: `g9-popup`,
  `g9-owned`, `g9-layers`.
- **Not yet:** clipboard, drag and drop, menus, input methods.

### G9.8 Scale, resize, memory (M): after G9.5, beside G9.7
- **Adds:** scale 2 (chosen at 2560x1440 and up, as the console does,
  `display_console_core.cpp:80`; `desk -scale` overrides), a host resize while
  running, windows kept on the output, the library's idle rule (drop the
  second buffer after 5 s without a frame), the memory report.
- **Files:** `sys.c`, `pace.c`, `win_client.c`, `desk.c` (report).
- **First failing tests:** host: every edge from `win_px` at scale 1, 1.25 and
  2, neighbours never gap; a stale generation in the middle of a frame. Boot:
  `g9-scale2`, `g9-resize-host`, `g9-ram` (fails over the budget of section
  7).
- **Not yet:** 1.25-1.75 on a real screen, several outputs (G14).

### G9.9 Restart, cursor plane, soak (M): after G9.4; needs K1, K2
- **Adds:** restart with back-off, reconnecting in the library, force quit
  through `desk`, the way out by keyboard (question 2), the cursor plane when
  the picture fits 64x64 pixels, sleeping until the screen changes.
- **Files:** `desk.c`, `win_client.c`, `cursor.c`, `sys.c`.
- **First failing tests:** host: a cursor changing between plane and drawn
  never shows twice; the back-off table. Boot: `g9-crash` (the server faults
  between compose and FLUSH, comes back, a program reconnects, golden),
  `g9-crash3` (console stays), `g9-soak` (200 programs in turn, then every
  page, object and channel back), `g9-panic` (a panic still takes the screen).

### Order
```
G9.1 ─┬─ G9.2 ───────────────────────────────┐
      └─ G9.3 ─┬─ G9.4 ─┬─ G9.5 ─┬─ G9.7 ─────┤
               │        │        └─ G9.8 ─────┼─ done
               │        └─ G9.9 (K1, K2) ─────┤
               └─ G9.6 ───────────────────────┘
K1-K5 (kernel lane): any time, beside everything
```
Side by side: G9.2 with G9.3, G9.6 with G9.4 then G9.5, G9.7 with G9.8.
Shared files to watch: `scene.c` (G9.2 must not touch it), `win_client.c`,
`desk.c` and `sys.c` (G9.8 and G9.9, one after the other).

## 5. Limits and accounting
Each program's state lives in **its own anonymous mapping** of at most 1 MiB,
filled page by page. When the program goes, one `munmap` frees all of it.
Titles, rectangles and areas are allocated as they come, so a program that uses
every protocol limit at once meets the 1 MiB first.

| Thing | Per program | Whole server | Over it |
|---|---|---|---|
| Connections | n/a | 40 | the new channel is closed |
| Connections of one process | 4 | n/a | closed |
| Surfaces, buffers, pools, offers | 512, 1024, 128, 16 (protocol) | 4096, 8192, 2048, 64 | `WIN_E_LIMIT`; `WIN_E_MEMORY` when the whole is full |
| Shared memory in pools | 256 MiB (`max_pool_bytes`) | 40 x that, address space only | `WIN_E_LIMIT` |
| Server memory for its state | 1 MiB | 16 MiB | `WIN_E_MEMORY` |
| Outgoing queue | 1,024 events or 128 KiB | in the 1 MiB | disconnected |
| Packets a turn | 8, or 256 KiB | 2 ms | waits for the next turn |
| Translucent area shown | 8 screens' worth | 1,024 layers | the rest of its layers aren't drawn |

- The kernel charges shared memory to the program that made it, so a program
  can't spend the server's quota.
- The server keeps at least 32 descriptors free, so a message with 16 always
  fits. Otherwise a read would fail with `C2O_EMFILE` forever.

| Attack | What contains it |
|---|---|
| Flood of packets | turns and the time cap; the rest waits in the sender's own queue, at its own cost |
| Never reads | its queue joins moves, then it is disconnected; the server never waits |
| Garbage | `win_check_packet` reads the packet through first; nothing happens |
| Wrong sizes, wrapping offsets | `win_buffer_fits` in 64 bits; the kernel refuses a map past the object |
| Changing pixels while they are read | private row copies; only its own window looks wrong |
| Dies in the middle | packets are whole or absent; state and mappings go at HUP |
| Many see-through layers | the translucent cap above. The protocol doesn't state it yet: add a line |
| Hangs | ping, then the frame's mark; `desk` can end it |
| Uses up all channel memory in the machine | not contained: 4 processes can fill K11b's global share (`chan.c:290-298`). Retry with a pause; noted for the kernel lane |

## 6. Kernel requests
None blocks G9.1-G9.8. Names only; the coordinator assigns numbers. No new
system call is needed.

| # | Request | Size | For |
|---|---|---|---|
| K1 | `ready` hook on `/dev/display0`: READ when the generation differs from the last MAP; woken by a mode change | S | sleeping when idle (G9.9) |
| K2 | `DISPLAY_CURSOR_IMAGE` (a descriptor on a 16 KiB shared object, hot spot; or hide) and `DISPLAY_CURSOR_MOVE` (x, y), over the existing `display_cursor_*`. Closing the device must hide the cursor. The image is larger than `DEVCTL_ARG_MAX` (1,032 bytes), hence the descriptor. ramfb answers `C2O_ENOSYS` | M | G9.9 |
| K3 | Copy whole words in `devctl_copy` | S | frame time; good to have before G9.3 |
| K4 | Scan out from the owner's buffer (virtio-gpu resource backed by the object's pages), so FLUSH copies nothing and one buffer goes away. A panic and the console must still find a frame of their own | L | RAM and time. **Decide after E1** |
| K5 | `INPUT_STATE`: held keys and buttons as bits, and the lock lights | S | recovery after lost events |

## 7. Performance and memory
**Time.** Targets are the desktop plan's section 2.5: work at most 5 ms p95 at
60 Hz on one core. The server takes the clock around each phase and prints on
request: frames, p50, p95 and max of input, compose, flush and total. Under
emulation the boot cases check counts and order only. Limits are checked by
hand under Apple's hypervisor on the M3 with `c2o.timing=strict`, as K11b does.

| Step | Scene measured | Compose | Flush | Total p95 |
|---|---|---|---|---|
| G9.1 | full screen 1280x800, no limit, recorded only | n/a | n/a | n/a |
| G9.3 | 300x200 changing among 3 windows, 1080p | ≤ 0.5 ms | ≤ 1 ms | ≤ 2 ms |
| G9.3 | full-screen opaque window, 1080p | ≤ 2 ms | record (needs K3, maybe K4) | ≤ 5 ms |
| G9.4 | cursor only, drawn | ≤ 0.2 ms | ≤ 0.5 ms | ≤ 1 ms |
| G9.5, G9.6 | dragging an 800x600 window with its shadow | ≤ 2 ms | ≤ 1 ms | ≤ 5 ms |
| G9.8 | the same at 2560x1600, scale 2 | record | record | ≤ 8 ms, or tiles over threads |
| G9.9 | cursor on its plane | 0 | 0 | ≤ 0.2 ms |

Also: input to `KEY` in the program at most 1 ms p95 with an idle desktop, and
no wake-ups in 10 idle seconds after K1 (before: 4 a second).

**Memory.** `desk -mem` reads `vm_stats` of every process it started. The
server's private pages and the shared objects are reported apart.

| Part (MiB) | 1080p, scale 1 | 2560x1600, scale 2 | From |
|---|---|---|---|
| Kernel's frame | 7.9 | 15.6 | computed |
| Server's screen buffer (gone with K4) | 7.9 | 15.6 | computed |
| Server's private memory, 3 programs | ≤ 4 | ≤ 6 | budget (the plan's "scene, protocol, glyph cache"; shadow masks are the extra at scale 2) |
| 3 programs, two buffers of 1280x800 units | 23.4 | 93.8, or 46.9 when idle | computed |

After each step the budget is: G9.1 ≤ 1 MiB private, G9.3 ≤ 1.5, G9.4 ≤ 2,
G9.6 ≤ 4 (fonts mapped read-only, counted apart), G9.8 the table above as a
failing boot case. The extra screen buffer uses 7.9 and 15.6 MiB that the
desktop plan didn't count. Its two totals become about 150 and 206 MiB. The
second is over the 200 MB target, so **K4 or a smaller part elsewhere is
needed for scale 2**. The plan's own ≈ 190 is an estimate, so G9.8 measures
before anyone decides.

**Program size:** textdemo is 164 KB with text and drawing; the server will be
of that order. A program in `/bin` costs about twice its size in RAM, and the
`small-ram` boot case (10 MiB, `tests/boot/run.sh:612-617`) has little left.

## 8. Try early, throw away
| # | Experiment | Answers | When |
|---|---|---|---|
| E1 | Time FLUSH from a changed copy of paint: whole screen, 16 small rectangles, 1080p and 2560x1600, under the hypervisor; with and without K3 | Is one thread enough? Is K4 needed? | before G9.3 |
| E2 | `desk`'s descriptors by `spawnx`, a private channel over the connect end, `kill -9` on each side, 200 rounds | Is HUP always seen? Do all pages come back? | first hour of G9.1 |
| E3 | Opaque row copy and three translucent layers on the host at 1080p | the compose numbers above | before G9.3 |
| E4 | A cursor on the plane, then a screendump; the same in UTM | Do screendumps show the plane? If not, goldens always use the drawn cursor | with K2 |

## 9. Risks
- **FLUSH blocks the only thread.** This is the riskiest assumption. If the
  copy and the device take more than about 3 ms at scale 2, input waits for
  it. E1 decides; a flush thread and K4 are the ways out.
- **Virtual machines show frames on their own timer.** `FRAME_SHOWN` says
  "handed over", never "seen". Smoothness must be judged by eye in UTM.
- **Goldens break in bulk.** One pixel in the frame changes most of them. So
  most cases use windows without a frame (`NONE`), and only a few have the full
  look.
- **The review of the protocol may change it** after G9.2 has built on it.
  Do it soon; the codec's table keeps changes small.
- **`desk` could grow into `init`.** It must stay small: start, hand out,
  restart, report. B1 replaces it.
- **UTM needs its virtio keyboard and tablet setting** until USB is un-parked
  ([pci.md](../../docs/modules/pci.md), "In UTM").

## 10. Questions for Lao
1. **May the two fonts (Inter, JetBrains Mono, with their licences) go into
   the repository and every build?** Today a normal build has none, so window
   titles would be empty. *Recommendation: yes, unmodified, as decided in the
   desktop plan. It must be done before G9.6 is shown to anyone.*
2. **Which keys always lead out of the desktop, back to the text console?**
   The server keeps them for itself, so no program can block them.
   *Recommendation: Ctrl + Alt + Backspace, held for one second.*
3. **Should C2O start the desktop by itself once G9 works?**
   *Recommendation: no. Type `desk` until the shell and Terminal exist
   (G12a); a boot option can start it for demos.*

## 11. For the coordinator
- Assign: decision 035 (G9), numbers for K2 and K5, an owner for K1-K5.
- Schedule the M9 and W8 review of the protocol before G9.7.
- Place clipboard and drag and drop (after G9, before G12a).
- Add this page to `research/README.md`.
