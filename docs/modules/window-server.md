# The window server (G9)

`/bin/winserver` puts programs' windows on the screen. It speaks c2o-win
([window-protocol.md](window-protocol.md)); why it is built like this:
[decision 035](../decisions/035-window-server.md); the steps:
[the build plan](../../research/g9-window-server/RESEARCH.md).
**Steps G9.1 and G9.2 are built:** programs show pictures in windows, and a
program that breaks the rules, floods the server or never reads is contained: the
others go on. What isn't contained yet is [listed](#what-keeps-it-safe). There is
no input and no frame around a window yet.

## Using it
```
desk winhello                  a rectangle with the C2O mark, until Ctrl-C
desk PROGRAM "PROGRAM ARGS"    up to 16 programs, each with its arguments in quotes
desk -i PROGRAM                the programs get desk's input as their descriptor 0 (tests only:
                               they can read what is typed; without -i they have no input at all)
```
`desk` needs the `DEVICES`, `SETCRED` and `URGENT` privileges; the system's
shell has them. It ends when its last program has ended, when the server is
gone, or on Ctrl-C, and then the console has the screen again. Its status is 0
if every program ended with 0.

## Who starts whom
```
sh ── desk ─┬─ winserver  uid 20, URGENT     0 lifeline  1, 2 log  3 way in (server's end)  4 screen
            └─ programs   uid 1000, nothing  1, 2 log  3 way in (programs' end), C2O_WIN=3
```
- **The log can't be read.** `desk`'s own output is passed on if it is only for
  writing (a file, a pipe). If it is the console, `desk` opens that again, only to
  write, as the one it has would also read what is typed. Anything else that
  can be read isn't passed on. The server doesn't start with a log it could read.
- **The way in** is one channel; `desk` keeps both ends. To connect, a program
  makes a channel, writes `HELLO` into it, and sends the other end through
  descriptor 3 in a message with that one descriptor and no bytes. Anything else
  is closed. Nothing ever comes back this way.
- **The sender counts:** the kernel says who wrote each message. The process
  that connected is the only one a connection takes packets from.
- **`HELLO` has to be in the channel already** when the server looks: it does so
  at once, and a connection without one is closed.
- **The lifeline** is a pipe only `desk` can write to. When `desk` is gone, for
  whatever reason, the server sees it closed and ends: programs disconnected,
  memory given back, its line of numbers printed. Ctrl-C ends programs and `desk`
  at once; the server ignores it and waits for the lifeline.
- **What is left:** once the server or the last program has ended, `desk` waits
  one second for the others, then kills them. Asked to end (Ctrl-C, `TERM`), it
  starts that second at once and prints nothing before all are gone: a server
  that is stuck or a program that ignores the signal can't hold it up.
- After a `kill -9` of `desk` itself its children end on their own and are
  reaped by init.

## Files
| File | What |
|---|---|
| `user/desk.c` | The supervisor. |
| `user/winserver/ws.h` | The parts' shared header: the contract. |
| `user/winserver/main.c` | The loop; connections. |
| `user/winserver/session.c` | A program's protocol state: objects, states, settings. |
| `user/winserver/outq.c` | Its outgoing events. |
| `user/winserver/scene.c` | Windows in order, places, damage. |
| `user/winserver/compose.c` | Scene to pixels. |
| `user/winserver/seat.c` | Who gets the pointer and the keyboard. Nobody until G9.4: calls that do nothing. |
| `user/winserver/sys.c`, `sys.h` | `struct ws_sys` over the system calls; the descriptors. |
| `user/winserver/server.c` | `main()`, and the line printed at the end. |
| `user/lib/win/win_client.{c,h}` | The program's side: connect, send, receive, pictures in shared memory. |
| `user/lib/heap.{c,h}` | The small heap paint and textdemo share (the server doesn't need it yet). |
| `user/winhello.c`, `user/winhello_core.{c,h}` | The smallest program with a window; what it draws. |
| `user/wintest.c` | What the boot cases run. |
| `user/winbad.c` | Programs that misbehave, and a good one beside them. Only in the test image (`build/g9test/c2o.img`). |
| `mk/winserver.mk` | Rules; `make test-ws`, `g9-goldens`, `test-g9-boot`. |

## One turn
```
ws_turn: wait            lifeline, way in, programs; until the next deadline
         take_connections   up to 64, for at most 1 ms; the first packet of each is read here
         take_packets       each program up to 8 packets or 256 KiB, 2 ms in all since the wait;
                            route() passes every change to the scene
         end_programs       those that left or broke a rule: their windows go
         show               compose the damaged boxes, FLUSH
         send               what each program has to be told
```
- **Nothing to do means asleep.** Deadlines exist only while something has to
  be tried again: 10 ms after a busy screen, or after the kernel had no memory
  to send or read a message (`wait_many` can't tell when it has; a channel that
  couldn't be read isn't waited on meanwhile). A program found to be over late in
  a turn is ended at once in the next.
- **When the time is up,** the programs that had no turn come first in the next one.
  However slow the machine is, a turn handles one packet of a program if there is
  any: only from then on does time count. A packet is
  never interrupted: the longest found takes 1.8 ms on the M3 (below), so
  reading ends at most about 4 ms after the wait.
- **Showing comes before sending,** so for now `DONE` after a commit means it
  has been handed to the screen (unless the screen was busy).
- **A resized screen** (`C2O_ESTALE` from FLUSH) gives a new buffer, and
  everything is drawn again. While idle a resize isn't noticed yet (G9.8).

## Building on it (the contract)
`ws.h` is frozen for G9.2 to G9.7 (2026-12-24): every request, field and call
between two steps is there, stored and passed on, even where nothing acts on it
yet.
- **Changes.** `session_step` gives one at a time and `route()` in `main.c`
  passes it to every part: `WS_NEW`, `WS_COMMIT`, `WS_GONE_SURFACE`, `WS_SET` (a
  setting kept in the surface), `WS_ASK` (a request with its record: window
  states, places, order, drags, capture, offers and so on). `op` names the request.
  One request can give several changes. A new part adds its line before the
  scene's, so it can still say where a window goes.
- **Pointers.** Objects have slots that never move. A surface's pointer holds
  until its `WS_GONE_SURFACE` has been passed on; everything on it went before. A
  buffer's holds while a surface has it, and `WS_COMMIT` or `WS_SET` tells when
  one was destroyed.
- **States.** Requests collect in `next`; `COMMIT` moves them to `cur`, and
  `cur.what` says which. Lists are in units, as sent. `cur.damage` is that of the
  last commit alone (more than 64 rectangles: `all`). `cur.configure` is the
  `CONFIGURE` this commit answers, if it is one this surface was sent: each
  surface counts its own from 1 (`session_configure`), apart from the serials of
  input (`session_serial`), which are the program's.
- **Subs** are drawn by `z`, which the parent's `COMMIT` sets. The list of a
  surface's children is the order asked for since then.
- **A part's own data:** server-wide a struct in its own header, with the
  pointer in `struct ws`; per surface or program from the program's room
  (`heap_alloc(n, &c->room)`), with the pointers `*_own`. No room left:
  `session_fail(WIN_E_MEMORY)`. Per surface it is given back at
  `WS_GONE_SURFACE`.
- **Drawing on top:** `scene.frame` is called around each window's content
  (before and after it), `scene.cursor` last of all. `margin` tells the scene how
  far a frame reaches.
- **What is at a point:** `scene_at` gives the surface and its part (`WS_ON_*`:
  content, bar, close, minimise, fill, an edge or corner). Whoever draws the
  frame says so for all of a window through `scene.frame.hit`, also on top of the
  content (`MERGED`, `WINDOW_AREAS`). `WS_ON_NOTHING` (a shadow) goes on to what
  is below. `scene.pointed` says which part the pointer is on and whether it is
  pressed, for drawing it so.
- **A button goes down:** `seat.c` asks `scene_at`, then `ws_pressed` in
  `main.c`, where popups (G9.7) have their line before the window rules (G9.5).
  The first that says 1 keeps the press. Otherwise the program under it gets it,
  if it is on content.
- **Taking the pointer** (`seat_grab`): the window rules get every move and the
  end, for moving, resizing and pressing a control; a popup's `to` leaves it to
  the popup and those on it. One grab at a time: a new one ends the old
  (`taken`).
- **The keyboard** goes where `seat_focus` says. The window rules and popups
  decide who may have it.
- **"Did the user do that?"** `seat_held` for a button press still held (drags),
  `seat_recent` for a press or key a short while ago (activation, capture; serial
  0: any, for a new window). A popup's `GRAB` takes either.
- **Events:** `out_put` queues one and never fails for the caller: a program
  that can't be told is marked `over` and ends in the next `end_programs`.
  `session_serial` gives the numbers, `session_configure` sends what `want` says.
- **Files:** every `.c` in `user/winserver` but `sys.c` and `server.c` is linked,
  checked to be pure and built into the host tests; every `test_w*.c` in
  `tests/host/g9` is a test (its helpers are in `ws_prog.h`).

### Who builds what
What is in `ws.h` stays as it is. The owner of a file may add functions to that
file's section there; the only struct that may grow is `ws_out`, G9.2's, by 128 KiB
and a few hundred bytes (tried: `WS_ROOM_MIN`, 376 KiB, still holds with 7 KiB to
spare).

| Step | Its files | Fields it writes | Its lines in `main.c` |
|---|---|---|---|
| G9.2 | `session.c`, `outq.c`, `sys.c` (closing on a second thread), `winbad.c` | `ws_out`, `silent`, all marked session.c's | connections of one process, a new one without a `HELLO` waiting, time per turn, caps over all programs |
| G9.3 | `scene.c`, `damage.c`, `compose.c`, `pace.{c,h}`, `server.c` (urgent class, numbers). Also hidden parts skipped, and **the cap on see-through layers** in `scene.c`: it counts nothing before G9.7 draws any | `above`, `below`, `at`, `whole`, `pace_own`, `ws.pace` | `show()`, the frame's deadline |
| G9.4 | `seat.{c,h}`, `keymap.c`, `cursor.c`, `desk.c`, `sys.c` (`inputs`, `input`) | `seat_own`, `ws.seat`, `scene.cursor`, `scene.pointed`, `*state` | input before packets, its deadline, devices in `wait()`, in `route()` before the scene; in `ws_pressed` the focus follows the press, until G9.5. **It also brings a temporary way out by keyboard** |
| G9.5 | `wm.{c,h}` | `want`, `px`, `py`, `placed`, `hidden`, `wm_own`, `ws.wm` | the first `CONFIGURE` moves to it; `ws_pressed` |
| G9.6 | `frame.{c,h}`, `shadow.c`, `user/lib/ui_tokens.h`, `font.c` (the file; not pure) | `margin`, `frame_own`, `ws.frame`, `scene.frame` (`draw`, `hit`) | frame sizes in `settings`; in `route()` after `wm.c` and before the scene; after `send()` a look at each program's `silent` |
| G9.7 | `popup.{c,h}`, then `scene.c`, `compose.c`, `wm.c` | `popup_own`, `ws.popup` | `route()`, `ws_pressed` before `wm.c`; the answers to requests not offered |

### Can each step be built like that? (checked 2026-12-24)
- **G9.2: built** (2026-12-24). Nothing in `ws.h` changed but `ws_out`, which is 78 KiB
  larger, and one more limit (`WS_PROCESS_CLIENTS`). `silent` is there for G9.6.
- **G9.3: yes.** Damage, opaque areas and tokens with their commit's number are
  kept; `session_answered` takes a token out. It shares no file with G9.2: that
  is why `outq.c` and `server.c` are files of their own. Both add lines to
  `main.c`, in different functions. `scene.c` gets the order functions here, and
  `scene_at` learns input areas, since G9.4 and G9.5 need them. Until G9.5,
  `scene.c` itself does `WINDOW_ORDER` and the position of `WINDOW_PLACE`, which
  come to it as `WS_ASK`: `g9-three` raises and moves windows.
- **G9.4: yes.** Input areas, cursors with their buffers, serials, the state page,
  capture, lock and warp requests are there; `seat.c` has the calls others make,
  as stubs. `struct ws_input`, `ws_sys.input` and `ws_sys.inputs` are declared;
  `sys.c` fills them in once G9.2 is done with that file. `inputs` looks which
  descriptors from 5 up are open and gives them to the seat, so `server.c`, which
  is G9.3's, isn't touched. Once the server has the keyboard, Ctrl-C typed there
  no longer reaches the console: so this step has to end the server
  (`ws.stop`) on a key combination until G9.9 brings the real one (question 2 of
  the plan). Over the serial line Ctrl-C goes on working.
- **G9.5: yes.** `route()` runs it before the scene, so a commit that answers a
  `CONFIGURE` and the new place show together. States, places, order, drags and
  activation come as `WS_ASK`; limits and flags are in `set`. A drag is
  `seat_held`, then `seat_grab`. It draws nothing: the bars, their size and what
  is hit on them are `frame.c`'s (G9.6). Its host tests set `scene.frame.hit`
  themselves; until there are bars, boot cases move windows by `WINDOW_DRAG` from
  the content. After a change of `want.states` it calls `scene_damage` for
  `whole`, as the frame looks different.
- **G9.6: yes.** It owns all frames from the start: first plain bars with their
  sizes and `hit` (so G9.5 has them, as this step runs beside G9.4), then the
  full look in the same file. It reads `title`, `set`, `areas`, `want.states`, `silent` and
  `settings`, draws through `scene.frame`, and calls `scene_update` when `margin`
  changes. Rounded corners: the call before the content sees what is behind it,
  the one after puts it back. A change of `silent` isn't told, and `send()`
  finds it: so its line comes after that, and what it damages starts the next
  turn at once. `font.c` has to be left out of the pure parts in `mk/winserver.mk`, and
  the text and drawing libraries added there.
- **G9.7: yes,** after G9.5, as it goes on in `scene.c`, `compose.c` and `wm.c`.
  `scene_at` gives popups and subs too then. A popup with `GRAB` uses `seat_grab`
  with `to`, `seat_focus` and its line in `ws_pressed`: a press outside ends it
  and is kept.
  The places of subs, popup requests, glass with its mask, owners without
  circles, opacity, `src` and `dst` are kept. `WS_ASK` brings what isn't offered,
  with its descriptors, which close by themselves.

## What it does with a program's requests
| Request | G9.1 |
|---|---|
| `HELLO` | `WELCOME` (version 1, the limits, the state page: all zeros so far), `SETTINGS`, `OUTPUT` |
| `SYNC` | `DONE` |
| `POOL_CREATE` | mapped read-only for the size claimed, which the kernel checks; at most 256 MiB per program |
| `POOL_DESTROY` | unmapped once its last buffer is destroyed; until then it counts against the limits |
| `BUFFER_CREATE` | has to be inside its pool |
| `BUFFER_DESTROY` | every surface that shows it shows nothing; its memory isn't read again |
| `SURFACE_CREATE` | a window gets a `CONFIGURE` without a size; other kinds are kept but not shown |
| `SURFACE_DESTROY` | it goes after every popup and sub on it; windows it owns stay |
| `ATTACH`, `COMMIT` | the content. A buffer is released once no surface shows it or has it pending any more; nothing reads it then |
| `DAMAGE`, `OPAQUE`, `INPUT_AREA`, `GLASS`, `SUB_PLACE`, `FRAME` | kept, and current at `COMMIT`; not used yet: the whole window is drawn, and no `FRAME` is answered (a fifth one ends the connection) |
| `WINDOW_SET`, `_TITLE`, `_AREAS`, `_OWNER`, `POPUP_PLACE`, `CURSOR`, `CURSOR_IMAGE` | kept; nobody uses them yet |
| all others | checked, their objects too, then passed on; nobody acts on them yet, and their descriptors close |

Errors that end a connection: anything before `HELLO` or a second one
(`WIN_E_ORDER`), a packet from another process (`WIN_E_ORDER`), an id used again
or never made (`WIN_E_ID`), a surface of the wrong kind (`WIN_E_ROLE`), over a
limit (`WIN_E_LIMIT`), a pool or buffer that doesn't fit, a mask that isn't A8 or
a circle of owners (`WIN_E_FORMAT`), no memory, also none left in the program's
own block (`WIN_E_MEMORY`), no version in common (`WIN_E_VERSION`).

## Limits
| Thing | One program | All | Over it |
|---|---|---|---|
| Connections | 4 a process | 40 | `FATAL` (`WIN_E_LIMIT`) and closed. First those that are over make room: their end is closed (packets still waiting there are dropped, as everything of theirs is gone), or their process is gone |
| Surfaces, buffers, pools, offers | 512, 1,024, 128, 16 | 4,096, 8,192, 2,048, 64 | `WIN_E_LIMIT`; `WIN_E_MEMORY` when it is everybody's limit |
| Memory for objects, lists, titles | what is left of its 1 MiB | 16 MiB | `WIN_E_MEMORY` |
| Events it hasn't read | 1,024, 128 KiB or 16 descriptors, besides what is in its channel | | disconnected |
| Packets a turn | 8, or 256 KiB | 2 ms | the next turn |

**What each program has for sure:** 16 surfaces, 32 buffers, 16 pools, 1 offer and
64 KiB of memory never count against the limits for all, so programs that take
everything can't stop another from having a few windows. The rest is first come,
first served (`shares` in `session.c`). The queues (at most 144 KiB each) aren't in
the 16 MiB.

## Events and answers (`outq.c`)
- **While a program doesn't read,** its events wait here. These take the place of an
  older one that hasn't been sent: `CONFIGURE` and `FRAME_DRAW` of the same surface,
  `SETTINGS`, `OUTPUT` of the same screen; pointer moves, scroll moves and relative
  moves (the last two added up) if no other input came in between. Everything
  else is kept, in order.
- `SETTINGS` and `OUTPUT` are changed where they stand in the queue, as a later
  `CONFIGURE` may name the screen. The others go to the end.
- **`PING`** goes out with input (every event from `CLOSE` up in `enum win_event`), at
  most once a second. Without a `PONG` for 5 s the program is `silent` until one
  comes; the frame shows it from G9.6 on. A program that gets no input is never
  asked, so an idle desktop stays asleep.
- **A process that is gone** while another one holds its channel open: looked up
  once a second, but only when the loop runs anyway, and when all places are
  taken. So such a window goes with the first click on it.

## What keeps it safe
- A packet is read through before any of it is acted on; one descriptor too many
  ends the connection, and every descriptor is closed.
- A descriptor that isn't a channel is found out by the first read, before it
  could make the wait fail for everyone.
- A program's pixels are read once each, into the screen's buffer, and nothing
  read there decides an address or a length.
- One program's flood waits in its own channel, and turns are limited in time;
  what a program doesn't read is limited and then its end.
- **Descriptors are closed on a second thread** (`sys.c`), as closing the last one of
  a large file, or a channel full of them, can take long. While more than 64
  wait for that, packets with descriptors stay in their channels; others are read.
  So at least 32 of the server's 256 stay free. **That doesn't count descriptors in the
  outgoing queues:** today a program's holds at most the one of its `WELCOME`, 40 in all, and
  they are in the sum. The step that adds offers (after G9) sends pipes with
  `OFFER_SEND`, up to 16 in each queue: it needs a limit for all programs, or to count
  them in `s_recv`.
- Nothing is waited on before it was read once: the wait would fail for everybody
  on something that can't be waited on.

**Not contained:**
- **The cost of drawing.** Every window in the damaged part is drawn, also those nobody
  sees: 512 full-screen windows take 45 ms a frame on the host, 2,048 take 186 ms, and everybody
  waits for that. G9.3 skips what is hidden behind opaque windows. See-through layers
  (from G9.7 on) can't be skipped: those have the cap of the build plan's section 5, 8 screens'
  worth for a program and 1,024 layers in all.
- Four processes together can take all of the kernel's room for channel messages
  (K11b's limit). Then nothing gets through until they give it back; the server
  tries again every 10 ms and goes on (boot case: `hoard`).
- A machine without memory: pages are filled in when they are touched, and a
  process that touches one when there is none is ended by the kernel, the server
  too. The kernel would have to reserve them.
- One user can take all 40 places with 10 processes.

## Memory and time
The server prints one line when it ends: frames, the mean and the longest time
of composing and of FLUSH, and its own pages. Measured 2026-12-24 with one
640x400 window on 1280x800:
| | Hypervisor on the M3 | Emulated |
|---|---|---|
| Longest compose (the whole black screen) | 0.35 ms | 3.8 ms |
| Longest FLUSH (the whole screen) | 3.1 ms | 65 ms |
| The server's own memory, one program | 140 KiB | 140 KiB |

- One run each, no limit checked. FLUSH copies byte by byte in the kernel (K3
  in the build plan) and is far slower than composing.
- On the host at -O2 a full screen window takes 0.23 ms to compose at 1280x800
  and 0.47 ms at 1920x1080.
- The screen's buffer (4 MiB at 1280x800) and the programs' pictures are shared
  memory, not counted above.
- **In `/bin`:** the four programs of G9.1 are 145 KB.

**Beside programs that misbehave** (2026-12-24, hypervisor on the M3, one run each; from
the commit of a 640x400 window to the `DONE` after it was shown):
| Next to it | Mean | Longest |
|---|---|---|
| nothing | 0.45 ms | 0.7 ms |
| garbage, wrong sizes, never reading, changing pixels, wrong descriptors, killed programs, held channels | 0.46-0.50 ms | 0.6 ms |
| a flood of 14 million requests a second on 4 connections | 3.0 ms | 5.1 ms |
| all of the kernel's messages taken for 0.3 s | | 308 ms: until they are back |
| the flood, all on one CPU | 34 ms | 90 ms |

- On one CPU the flooding program and the server are equals, until the server's
  thread is urgent (G9.3).
- The longest packets on the host at -O2 (M3): 1,024 `COMMIT`s of a surface with 511
  subs 1.8 ms, 999 `BUFFER_DESTROY`s 0.3 ms, 512 new windows 0.2 ms, all others tried
  about 0.1 ms or less; the end of a program with 512 windows 0.02 ms.
- Refusing a connection because all places are taken costs a look at every channel,
  8 us for 40 of them on the M3: 0.5 ms a turn at most, inside the 1 ms new connections have.
- **In `/bin`** G9.2 made the server's file 4 KB larger. The smallest machine that boots
  has 10,000 KiB, before G9.2 and after it (steps of 8 KiB), so 240 KiB are left on
  10 MiB. `winbad` (50 KB) is not in the normal image.

## Tests
- **Host** (`make test-ws`, [tests/host/g9](../../tests/host/g9/README.md)): the
  server, the library and the heap under ASan and UBSan, and a check that the
  pure parts call nothing from outside and hold no system call (`pure.sh`: the
  symbols and the disassembly, tried on a probe that has each).
- **Goldens:** `ws_replay` runs the server's own code with winhello's picture;
  `tests/boot/g9/goldens` holds the frame's SHA-256.
- **Boot** (`tests/boot/cases.d/g9.sh`, `make test-g9-boot`): `g9-first` and
  `g9-first-ramfb` (one window equals the golden, then the console is back),
  `g9-after` (winhello and Ctrl-C; the program, the server and desk killed and
  desk asked to end, three times each: the screen free, nobody left, all pages
  back; after Ctrl-C the server's own line; desk asked to end once more with a
  program that ignores everything and a server stuck on a full log), `g9-nopriv` (what the program may
  not do, reading what is typed or saying whom Ctrl-C ends among it, who the
  server is, starting things without desk).
- **Misbehaving programs** (G9.2). Host: `test_ws_out` (what is joined, against a
  model with 300,000 events; limits, partly sent queues, pings), `test_ws_bad` (places,
  turns, everybody's limits, tricks with channels, then 300,000 packets in about 10,000
  sessions of anything, while one program shows picture after picture and each is
  there within a bounded number of turns). Boot, in an image of their own: `g9-bad-garbage`
  (garbage, sizes that would wrap), `-flood` (flood, never reading, pixels that change
  while they are read), `-fds` (pipes, files, channels as pools and as connections, on
  one CPU), `-kill` (killed at any moment, a dead program's channel held by another,
  all of the kernel's messages taken). Beside each `winbad good` goes on showing its
  window, fails if one takes 10 s, and its frame has to be the golden one.
- **Mutants** (`tests/host/g9/mutate.py`): 426 over the session, events, scene,
  composing, loop, library and heap; 423 caught, 11 of them by the session's
  random test alone (`r-...` and two more). The three others change nothing
  one could see: `u-over` and `m-turn` (a program that is over isn't told
  anything more either way), `p-empty` (the loops skip an empty box too).
  By hand with the boot cases: seven of `sys.c`'s closing thread and `alive`, six
  caught. The seventh, no limit on what waits to be closed, only takes the 32 spare
  descriptors away: a full table holds messages back as well.

## Traps
- A client that hasn't been read yet must have `read_after` set, or the wait sees a
  descriptor nobody has looked at.
- `w->msg` is another message after `take_packet`: the way in's own has to be done with.
- `w->client` changes its order when a turn runs out of time.
- `ws_open` and `ws_close` bracket everything: the host tests fail on one
  mapping or descriptor left.
- The shell's quotes are double quotes: `desk "wintest hold"`.
- `tests/host/g9` must come first among the include folders, or
  `win_client.c` finds the real `c2o.h` with its system calls.
- `WS_GONE` is a result of `ws_sys`; the change is `WS_GONE_SURFACE`.
