# The window server (G9)

`/bin/winserver` puts programs' windows on the screen. It speaks c2o-win
([window-protocol.md](window-protocol.md)); why it is built like this:
[decision 035](../decisions/035-window-server.md); the steps:
[the build plan](../../research/g9-window-server/RESEARCH.md).
**Steps G9.1 to G9.4 are built:** programs show pictures in windows that lie over
each other. Only what changed and can be seen is drawn, at most 60 times a second,
and programs are told when. The pointer and the keyboard work in them. A program that breaks the rules, floods the server or
never reads is contained: the others go on. What isn't contained yet is
[listed](#what-keeps-it-safe). There is no frame around a window yet, and none can be
moved by hand.

## Using it
```
desk winhello                  a rectangle with the C2O mark, until Ctrl+Alt+Backspace
desk PROGRAM "PROGRAM ARGS"    up to 16 programs, each with its arguments in quotes
desk "wintest pace"            120 frames in one of three windows ("wintest full": as large as the
                               screen); the server's line at the end has their times
desk "wintest try"             two windows over each other that print each thing they are told of the
                               pointer and the keyboard (read it on the serial line)
desk -i PROGRAM                the programs get desk's input as their descriptor 0 (tests only:
                               they can read what is typed; without -i they have no input at all)
```
`desk` needs the `DEVICES`, `SETCRED` and `URGENT` privileges; the system's
shell has them. It ends when its last program has ended, when the server is
gone, or on a signal, and then the console has the screen and the keyboard again. Its
status is 0 if every program ended with 0, or if the user ended it by the keyboard.

**The way out: hold Ctrl+Alt+Backspace for one second.** The desktop has the keyboard,
so Ctrl-C typed there is a key for the window in front. (Over the serial line it goes
on ending all of it.) The server looks for the three keys itself, before programs get
anything, and no program hears of that Backspace. **This is temporary:** which keys it
will be is still to be decided (question 2 of the plan, G9.9).

## Who starts whom
```
sh ── desk ─┬─ winserver  uid 20, URGENT     0 lifeline  1, 2 log  3 way in (server's end)  4 screen
            │                                5 and up: every keyboard and pointer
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
  memory given back, its line of numbers printed. Ctrl-C (over the serial line) ends
  programs and `desk` at once; the server ignores it and waits for the lifeline.
- **The keyboards and pointers** are taken by `desk`, all of `/dev/input` or none, and
  it lets go of them once the server has them. If one is in use by another program,
  the desktop doesn't start. While the server has them the console gets nothing of what
  is typed, and nothing is kept for it.
- **The console has them back** as soon as the server is gone, as the kernel gives a device
  back when its last descriptor closes. So it doesn't matter how that came: the server
  or `desk` killed, a crash, the way out. Before it prints its last line the server
  closes them itself, so a full log can't hold them. A server that hangs is ended
  by a second thread of its own (`sys.c`): when there was something to read, 4 s later
  still is, and the loop hasn't looked meanwhile. So then: type something, and wait.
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
| `user/winserver/scene.c` | Windows in order, places, what a commit changes, what is at a point. |
| `user/winserver/damage.c` | What has to be drawn again: at most 16 boxes. |
| `user/winserver/compose.c` | Scene to pixels, without what is hidden. |
| `user/winserver/pace.c`, `pace.h` | When a frame is made, who is told, how long it took. |
| `user/winserver/seat.c`, `seat.h` | What the devices say, and which program gets it; the state pages. |
| `user/winserver/keymap.c` | What a key types: the US layout. |
| `user/winserver/cursor.c` | The pointer's picture: our shapes, or a program's. |
| `user/winserver/sys.c`, `sys.h` | `struct ws_sys` over the system calls; the descriptors. |
| `user/winserver/server.c` | `main()`, and the line printed at the end. |
| `user/lib/win/win_client.{c,h}` | The program's side: connect, send, receive, pictures in shared memory. |
| `user/lib/heap.{c,h}` | The small heap paint and textdemo share (the server doesn't need it yet). |
| `user/winhello.c`, `user/winhello_core.{c,h}` | The smallest program with a window; what it draws. |
| `user/wintest.c`, `user/wintest_core.{c,h}` | What the boot cases run; the scene of `g9-three`, also run on the host. |
| `user/winbad.c` | Programs that misbehave, and a good one beside them. Only in the test image (`build/g9test/c2o.img`). |
| `mk/winserver.mk` | Rules; `make test-ws`, `g9-goldens`, `test-g9-boot`. |

## One turn
```
ws_turn: wait            lifeline, way in, programs, keyboards and pointers; until the next deadline
         seat_input         all they have; who has them now is told
         take_connections   up to 64, for at most 1 ms; the first packet of each is read here
         take_packets       each program up to 8 packets or 256 KiB, 2 ms in all since the wait;
                            route() passes every change to the scene
         end_programs       those that left or broke a rule: their windows go
         who_types, seat_settle   the keyboard and the pointer after what changed; the state pages
         send               what each program has to be told
         show               when it is time: compose the damaged boxes, FLUSH, answer FRAME; that is sent at once
```
- **Nothing to do means asleep.** Deadlines exist only for the next frame, if
  there is something for it, for a key that repeats or the three of the way out, and while something has to be tried again: 10 ms after a busy screen, or after the kernel had no memory
  to send or read a message (`wait_many` can't tell when it has; a channel that
  couldn't be read isn't waited on meanwhile). A program found to be over late in
  a turn is ended at once in the next.
- **When the time is up,** the programs that had no turn come first in the next one.
  However slow the machine is, a turn handles one packet of a program if there is
  any: only from then on does time count. A packet is
  never interrupted: the longest found takes 1.8 ms on the M3 (below), so
  reading ends at most about 4 ms after the wait.
- **`DONE` only means handled.** That a commit is on the screen is what
  `FRAME_SHOWN` says.
- **A resized screen** (`C2O_ESTALE` from FLUSH) gives a new buffer, and
  everything is drawn again. While idle a resize isn't noticed yet (G9.8).

## Many windows (G9.3)
- **What a commit changes.** If the buffer is laid out as before (its size, format,
  scale, `src`, `dst`), only the program's `DAMAGE` is drawn again, each rectangle
  rounded outwards and a pixel larger. A new buffer without `DAMAGE` counts as all
  new. Anything else that moves, grows, shows or hides a window draws the old and
  the new place; a change of `OPAQUE` the whole window. `DAMAGE` is believed: a
  wrong one is seen in the program's own window only.
- **16 boxes** (`damage.c`). Two become one if that is no more to draw. When there
  are too many, the two that grow least do.
- **Hidden parts aren't drawn.** `compose.c` puts the windows into a list of layers: the
  boxes in which a window hides what is below, and the rest of it. It draws in
  bands: rows in which the same things lie side by side. For each it reads the list from
  the top down, with one bit for each pixel of a row that nothing hides yet, then
  draws the pieces from the bottom up. So a pixel is drawn by one opaque layer at
  most, however many there are. A see-through piece may be drawn where something
  above hides it; that one is drawn over it. A commit draws nothing if one opaque
  box of the 16 windows above covers the whole window, or if the window is left out.
- **What hides:** an XRGB picture, and the first 4 rectangles of an ARGB one's
  `OPAQUE`, where its alpha isn't looked at. A window with a margin hides nothing
  within 24 units of its edges (`WS_CORNER`), as the drawn frame may round its
  corners there.
- **See-through:** ARGB is premultiplied and put over what is below in 8 bits a
  channel, as encoded.
- **Another size than its picture** (scale, `src`, `dst`): each pixel shows the
  buffer's pixel in which its middle falls. Smoothing is G9.7's.
- **A program's pixels** are read once each: opaque rows straight into the screen's
  buffer, others into a piece of 256 pixels of our own first.
- **Not on the screen:** a window of which nothing could be seen even if nothing were over
  it (beside the screen, no picture there, a mask, left out) is never `HANDED`, and
  isn't there for the pointer.
- **Order and place:** until G9.5 `scene.c` does `WINDOW_ORDER` for any window (no
  levels yet) and the position of `WINDOW_PLACE` at once, with `PLACE_WAIT` too. No
  `CONFIGURE` answers either.

### What a frame may cost
A program can have hundreds of windows, all over each other. Limits on what is drawn
keep a frame short for everybody. A "program" here is a process, however many
connections it has. `scene_choose` decides which windows are drawn, in every turn in which one has changed.
| Limit (`ws.h`) | In all | One program |
|---|---|---|
| Boxes to look at: each in which a window hides something, at most 4, and one for the rest of it, if there is any | 256 (`WS_LOOK`) | its topmost window and 128 more (`WS_LOOK_ONE`) |
| See-through area: what isn't in a window's largest opaque box, hidden or not; twice for a picture shown in another size | 8 screens (`WS_THROUGH`) | the same |

- **Who gets it:** first every program's topmost window, from the top down. What is left is
  shared: each program gets the same, or all it wants if that is less. A window
  for which its program's share isn't enough is left out as a whole.
- **Topmost windows:** one always has its boxes. Its see-through area it has unless the
  topmost windows above it have left less than it needs. So one process can't push
  another's topmost window off, but a few together can, if that one is see-through:
  4 processes with a full-screen picture of alpha 0 in another size use all 8 screens, and
  nothing else is seen of them. One that is opaque (XRGB, or all of it `OPAQUE`) stays.
  **To solve before G9.6:** with a drawn frame every window has a see-through part, so
  then it would hit every window below. (Frames' own parts must not count, or have their own room.)
- **Who may miss other windows:** all programs share the 256 boxes. One alone can have
  128 besides its topmost. With 16 programs of 20 small windows each, every one misses 4; with 40
  programs of 8, every one misses 2. The lowest go first. Windows that say what is opaque
  cost one box and no area.
- Windows left out (`scene_left_out`) aren't there for the pointer, and `FRAME_SHOWN`
  says `DISCARDED`. They come back when there is room.
- Damage of more than a screen's worth becomes the whole screen.

**What is certain,** whatever the windows are: for each row of a box that is drawn, one look
at every layer (at most 256) and at most two pieces for each, and one more; each pixel of a box once
from an opaque layer or the desktop, at most 8 screens' worth from see-through
ones (a picture in another size counts twice). At most 16 boxes, together no larger than the
screen; where two overlap (they do when joining them would be more to draw), that part
is drawn for each. In memory: 23 KiB of the stack.

**What is only measured:** the time (`ws_bound.c`, on the host at -O2, 1280x800, all of the
screen; choosing takes 0.2 ms with 2,048 windows and 1 ms with 4,096). The worst of 6,000 random
scenes made to be slow takes 7.8 ms, the worst found by hand about 12 ms (an enlarged picture, 8 see-through
layers over it, and over those 246 enlarged opaque strips a pixel wide). A frame has 16.7.
| Windows, ms | Before the limits were real | Now: 1, 4, 40 programs |
|---|---|---|
| 2,048 opaque ones, as large as the screen | 0.1 | 0.1, 0.1, 0.1 |
| 2,048 see-through ones, the same | 5.6 | 5.2, 4.8, 4.8 |
| the same, enlarged | | 6.3, 6.3, 6.3 |
| 512 see-through ones, 25x400, 3 pixels apart | 45 | 1.3, 3.0, 2.8 |
| 651 narrow see-through ones anywhere | 23 to 60 | 2.5, 5.4, 4.6 |

### The pace of frames
- Frames have times: the multiples of 1/60 s on the monotonic clock. The screen has
  none of its own to wait for. At most one frame for each time.
- A frame is begun a little before its time: 7 ms at first, later what 95 of 100
  frames took and 1 ms. So it has all that came until then. Woken too late, the
  server shows it late instead of a time later.
- **Answers,** right after the frame, in the order asked: `FRAME_SHOWN` with
  `HANDED` and the time the frame is for (a multiple of 1/60 s, mostly still a few ms ahead; not when it was done); or `DISCARDED`, when a newer commit was shown instead or
  nothing of the surface is on the screen. Then `FRAME_DRAW`; of several for one
  surface that wait in the queue only the last goes out. If nothing looks different,
  no frame is drawn, but who asked is answered at the same time. A window behind
  another one counts as shown. A request is answered with the first time whose frame hasn't begun when it is
  committed ([why](#what-another-program-can-see-of-typing)): a program that needs longer than 1/60 s less that
  beginning is told every second time.
- The server's thread is urgent, so a busy program on every CPU doesn't hold it up.

## The pointer and the keyboard (G9.4)
### Who hears what
- **The pointer** belongs to the window it is on, as `scene_at` says: `ENTER`, `MOVE`,
  `LEAVE`, `BUTTON`, `SCROLL`. While a button is held it stays with the window it was
  pressed on, wherever it goes; places are counted from that window's corner. A press on the
  desktop, or one that the server keeps for itself, is nobody's until every button is up.
- **The keyboard** belongs to one window. Until the window rules come (G9.5), `main.c`
  gives it to the window that was pressed last, as long as that is on the screen. Then
  nobody has it until the next press: what is typed on doesn't go to a window the user
  never chose. Only on a machine without a pointer the topmost gets it, or it couldn't be used.
  `NO_FOCUS` windows never do. A press doesn't raise a window yet.
- **What others put on the screen takes nothing away.** A window that is left out of a frame
  ([its cost](#what-a-frame-may-cost)) keeps the keyboard and a capture: `scene_there` asks
  only for what is its own, a picture, its place, not hidden.
- **Modifiers say when somebody types,** so they are only for the program with the
  keyboard: in the state page, with the wheel and with the end of a press. A press itself has them for whoever
  gets it, as the user means that program. So the wheel over a window without the keyboard can't zoom with Ctrl.
- **In the order in which it happened:** the events of all devices are put in order by
  the kernel's time, each device's own order kept. A click and the key after it are never the wrong way round.
  What came after the turn began waits for the next one, which follows at once.
- **Nobody else** hears anything: not that there was a key, [nor when](#what-another-program-can-see-of-typing),
  nor where the pointer is.
- **At most once a turn:** moves are put together, and the windows are looked at once,
  or before something that happens at a place (a button, the wheel). So a window the
  pointer crossed within one turn isn't told.
- **Things change under a pointer that rests:** a window moves, comes, goes, or gets
  another input area. The pointer is then looked up anew.
- `FOCUS` out means every key is up; no `KEY` says so. A key still held then belongs to
  nobody: the next window gets neither its repeats nor its end.

### What another program can see of typing
When keys come says a lot about what is typed. So all a program without the keyboard is told has to be
the same whether somebody types elsewhere or not, **also when it is told:** if something is left for later, it
goes out with the server's next wake-up, and that may be a key. So whatever a turn changes is told in that turn, or has
a deadline of its own. Each thing it can see (gone through on 2026-12-31):
| What | Why a key elsewhere doesn't change it |
|---|---|
| The time in `POINTER`, `BUTTON`, `SCROLL` | the pointer's own event, or "now" when something else moved (a window). Never the last event of any device |
| The place in `LEAVE` | the last one it was told: not where the pointer went |
| The time in `FRAME_SHOWN` and `FRAME_DRAW` | the time the frame was for, by its own request. When the frame was done would say whether others drew |
| `mods` | [only with the keyboard](#who-hears-what), and with a press on its own window |
| Serials, the number of clicks | count its own events, and presses |
| The state page and its `seq` | written only if its own part changed |
| `ENTER`, `LEAVE`, `CAPTURE_LOST`, `FOCUS` | sent in the turn that made it so; `seat.stale` is 0 at the end of every turn |
| Whether a capture is given | its own recent press or key, and no press elsewhere since. A key elsewhere would refuse `seat_recent`, which is for coming to the front (G9.5: never let a program see at once that it was refused) |
| Windows left out of a frame | decided in the turn in which a window changed, not when a frame is drawn |
| When `FRAME` is answered | with the first time that hasn't begun, counted from its own requests: neither a frame drawn for others nor one for the pointer makes it earlier or later. Who commits after a frame's beginning waits for the next one |
| `PING`, a connection that closes | they have deadlines, or come with something to tell that program. A dead process's connection isn't looked for just because the server is awake, nor while old events wait for a full channel |
| When a full channel gets its next events | as soon as it has room, also while there was no memory to read from it |
| `BUFFER_RELEASE`, `DONE`, `CONFIGURE` | answer its own requests |

`test_ws_quiet` runs each random scene twice: without, and with keys typed into another program, or the pointer moved, clicked and
turned on other windows, or both. It compares every byte that a program gets, its packets, its state page, and the time at
which each came. In half of the scenes a frame takes 150 us to show: then what it is told has to be the same, and only
when it comes may differ by the time such work takes. In some the program reads slowly and the kernel has no memory now and then.

**What is left:**
- A press on its own window says which modifiers and lock keys are on just then. A press elsewhere, not a key, ends its double click and
  refuses it a capture.
- **Work takes time, and arrival shows it.** What a program is told is written into its channel before a frame is drawn, but a
  turn that also handles a key does so some microseconds later, and the answer to a `FRAME` comes after FLUSH: about 0.1 to 0.3 ms later if
  others drew something for the same time, than if nothing was drawn. So a program that asks for every frame and looks at the clock
  itself can guess in which 60ths of a second something else on the screen changed, a typed letter for instance. Sending all
  answers at the frame's own time would hide that, for up to 7 ms less to draw the next one; not done so far. How early frames are begun
  follows how long the last 64 took. A program that keeps a processor busy can notice when the server or another program runs.
- **The kernel's limit on what waits in all channels** (`kernel/core/chan.c`: an eighth of memory, and a quarter of that for one process) is one
  number for everybody. Four processes that fill it up to the last message see by `C2O_ENOMEM` when a message for somebody else
  is waiting, and when it was read: a `KEY`, for instance. Nothing the server does can hide that. It takes a
  share for each user or process that others can't see (asked of the kernel).

### Details
| Thing | How it is |
|---|---|
| Clicks | the same button on the same window, at most `double_ms` (400) after the last press and 4 units from it: one more. The end of a press has its number |
| Wheel | a notch is 120 steps and 48 units; down and right are positive. A device that counts in both ways (`REL_WHEEL_HI_RES`) counts once |
| Keys | the position, whether down, up or repeated, `mods` after it, and with a text what it types. `MODIFIERS` follows if they changed |
| Text | one printable ASCII character, or none: with Ctrl, Alt or Super held, and for Enter, Tab, Backspace, Esc and the like. Programs know those by their code. `sym` and `sym_shift` are the characters printed on the key |
| Repeat | after 400 ms, then each 33 ms: the last key pressed, no modifier or lock. The devices' own repeats are dropped. A program that hasn't read what it got gets none |
| Layout | US only. Caps Lock is for letters, Num Lock for the keypad |
| Mouse | one count is one pixel; there is no speed curve yet. A tablet's 0..65535 is the whole screen |
| At first | no pointer is drawn before one is used. A mouse starts in the middle |

- **Serials:** every event has the next one of its program. `seat_recent` knows a
  program's last 16 presses and keys, for 2 s, and only until the user presses or types anything
  elsewhere; `seat_held` those still held.
- **`POINTER_CAPTURE`** keeps the pointer for a window without a button. It needs the
  serial of a recent press or key, and the pointer has to be the program's at that moment. It ends
  when the program says so (nothing comes back), when its window isn't on the screen any more, or
  when the user presses or turns the wheel on anything that isn't the program's: `CAPTURE_LOST`, and
  that goes to what it is on. So a program can't keep the user from the others.
- **The state page** has the pointer's place and buttons only while the pointer is the
  program's, the keys and modifiers only while it has the keyboard, else zeros. It is written once a turn, and only if
  something in it changed.
- `POINTER_LOCK`, `POINTER_WARP` and `TEXT_STATE` do nothing yet (G9.7 answers them).

### The pointer's picture
- **Our shapes** (19, `cursor.c`) are filled outlines and lines on a grid of 26 units, light with a dark
  rim. One description serves every scale up to 2.5; the last one drawn is kept.
- **Whose:** while a window has the pointer, its own (`CURSOR`, `CURSOR_IMAGE`), an arrow if
  it never said. On a frame's edge the shape for resizing (from G9.6 on). A grab
  can have its own.
- **A program's picture** may be 128 units wide and high, as it lies over everything.
  A larger one, or a mask (A8), counts as none. The hot spot is always on the picture.
- It is part of the frame, drawn last. A move draws where it was and where it is again.
- **After a rest at once:** a frame normally waits for its time. If the pointer moves and the
  time that is running had no frame yet, it is made at once (`pace_hurry`). Who waits for
  the answer to a `FRAME` isn't told of that one, or it would know when the pointer moves, wherever it is. [Measured](#latency).

### Devices that go wrong
- What is down is kept for each device. If one is gone or its events were lost (the
  kernel says so with the next `SYNC`), everything it held counts as let go, programs
  are told, and what it had begun to move is forgotten.
- One that can't be read any more is left out, the others go on. After the last keyboard the desktop ends, as
  there would be no way out.
- **Lock keys:** each press on a keyboard counts, as it does for the kernel. After one, after lost events and
  at the start the kernel's lights are looked up, once everything is read: they count presses that are still
  in a queue. So after lost events a few letters may have the wrong case, until all is read.
- The same key on two keyboards is one key: up when both are.
- Numbers that make no sense (keys no keyboard has, places outside 0..65535) are dropped, moves
  and wheels are limited. One turn reads at most 544 events of a device (the kernel keeps 512, and gives 32 at a time: it is
  read until nothing comes, as what was left would come after later events of another device).
- Without the thread that watches the loop the server doesn't start: nobody would notice a hang.
- **Not noticed:** a keyboard that is plugged in while the desktop runs. The kernel finds
  devices only at boot today.

### Latency
Measured 2026-12-24 under the hypervisor on the M3, 1280x800, 4 CPUs; from the kernel's time of the
event, ms, half of them and 95 of 100 (two runs). The server's last line says the pointer's.
| | Half | 95 of 100 |
|---|---|---|
| a key, until the program has it (60 keys; budget 1 ms, p95) | 0.10 | 0.15 to 0.23 |
| the pointer moves after a rest, until FLUSH has taken the frame (80 moves, 0.1 s apart) | 0.19 to 0.22 | 0.34 to 0.51 |
| the same if that frame waited for its time | 2.4 to 3.5 | 12 to 13 |
| the pointer moves all the time, about 100 events a second (400): the oldest move in a frame | 11 to 12 | 16.4 |

- An event is with its program in the turn that read it: the devices are read first, the queues sent last.
  If a frame is made in that turn, it comes before the sending (budget 5 ms).
- A frame for the pointer alone: 0.02 ms to draw and 0.12 for FLUSH (half), 0.29 to 0.51 for both (95 of 100;
  budget 1).
- What the Mac adds before (its own event, QEMU) and after (showing the picture) isn't in this.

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
  `session_fail(WIN_E_MEMORY)`; `session_room` does all that, and counts it for the limit
  on all programs together. Per surface it is given back at
  `WS_GONE_SURFACE`.
- **Drawing on top:** `scene.frame` is called around each window's content
  (before and after it), `scene.cursor` last of all. `margin` tells the scene how
  far a frame reaches. One window is drawn in pieces, each with both calls for the
  same box; parts that are hidden are never asked for. A frame may put back what is
  below only within `WS_CORNER` units of the content's edges.
- **Raising a window:** `scene_order(s, f, under)` puts f right under another one, or on
  top (NULL), and has it drawn again. The scene knows no levels, owners or groups: that
  is for the window rules (G9.5), which then also handle `WINDOW_ORDER`.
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
| G9.3 | `scene.c`, `damage.c`, `compose.c`, `pace.{c,h}`, `server.c` (urgent class, numbers). Also hidden parts skipped, and what a frame may cost (`scene_choose`) | `above`, `below`, `at`, `whole`, `pace_own`, `ws.pace` | `show()`, the frame's deadline |
| G9.4 | `seat.{c,h}`, `keymap.c`, `cursor.c`, `desk.c`, `sys.c` (`inputs`, `input`) | `seat_own`, `ws.seat`, `scene.cursor`, `scene.pointed`, `*state` | input before packets, its deadline, devices in `wait()`, in `route()` before the scene; in `ws_pressed` the focus follows the press, until G9.5. **It also brings a temporary way out by keyboard** |
| G9.5 | `wm.{c,h}` | `want`, `px`, `py`, `placed`, `hidden`, `wm_own`, `ws.wm` | the first `CONFIGURE` moves to it; `ws_pressed` |
| G9.6 | `frame.{c,h}`, `shadow.c`, `user/lib/ui_tokens.h`, `font.c` (the file; not pure) | `margin`, `frame_own`, `ws.frame`, `scene.frame` (`draw`, `hit`) | frame sizes in `settings`; in `route()` after `wm.c` and before the scene; after `send()` a look at each program's `silent` |
| G9.7 | `popup.{c,h}`, then `scene.c`, `compose.c`, `wm.c` | `popup_own`, `ws.popup` | `route()`, `ws_pressed` before `wm.c`; the answers to requests not offered |

### Can each step be built like that? (checked 2026-12-24)
- **G9.2: built** (2026-12-24). Nothing in `ws.h` changed but `ws_out`, which is 78 KiB
  larger, and one more limit (`WS_PROCESS_CLIENTS`). `silent` is there for G9.6.
- **G9.3: built** (2026-12-24). Damage, opaque areas and tokens with their commit's number are
  kept; `session_answered` takes a token out. It shares no file with G9.2: that
  is why `outq.c` and `server.c` are files of their own. Both add lines to
  `main.c`, in different functions. `scene.c` gets the order functions here, and
  `scene_at` learns input areas, since G9.4 and G9.5 need them. Until G9.5,
  `scene.c` itself does `WINDOW_ORDER` and the position of `WINDOW_PLACE`, which
  come to it as `WS_ASK`: `g9-three` raises and moves windows.
- **G9.4: built** (2026-12-24). `ws.h` got two more calls: `ws_sys.device`
  (keyboard or pointer, and which lock keys are on) and `scene_there`. Before that it said: Input areas, cursors with their buffers, serials, the state page,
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
  `whole`, as the frame looks different. It raises windows with `scene_order`: a press,
  an activation, `WINDOW_ORDER` inside its level; owned windows move with their owner,
  one call for each.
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
  `scene_at` gives popups and subs too then. **`ws_pressed` in `main.c`** goes from what was
  pressed to the window it is on and gives that the keyboard: so popup.c's line has to come first and say 1 for presses
  on a popup, or the window takes the keyboard from it. A popup with `GRAB` uses `seat_grab`
  with `to`, `seat_focus` and its line in `ws_pressed`: a press outside ends it
  and is kept.
  The places of subs, popup requests, glass with its mask, owners without
  circles, opacity, `src` and `dst` are kept. `WS_ASK` brings what isn't offered,
  with its descriptors, which close by themselves.

## What it does with a program's requests
| Request | So far |
|---|---|
| `HELLO` | `WELCOME` (version 1, the limits, the state page), `SETTINGS`, `OUTPUT` |
| `SYNC` | `DONE` |
| `POOL_CREATE` | mapped read-only for the size claimed, which the kernel checks; at most 256 MiB per program |
| `POOL_DESTROY` | unmapped once its last buffer is destroyed; until then it counts against the limits |
| `BUFFER_CREATE` | has to be inside its pool |
| `BUFFER_DESTROY` | every surface that shows it shows nothing; its memory isn't read again |
| `SURFACE_CREATE` | a window gets a `CONFIGURE` without a size; other kinds are kept but not shown |
| `SURFACE_DESTROY` | it goes after every popup and sub on it; windows it owns stay |
| `ATTACH`, `COMMIT` | the content. A buffer is released once no surface shows it or has it pending any more; nothing reads it then |
| `DAMAGE`, `OPAQUE`, `INPUT_AREA` | current at `COMMIT`: what is drawn again, what hides, where `scene_at` finds the window |
| `FRAME` | answered with the next frame after its `COMMIT`; a fifth one waiting ends the connection |
| `WINDOW_ORDER`, `WINDOW_PLACE` | done at once: any order among the windows, the position only |
| `GLASS`, `SUB_PLACE` | kept, and current at `COMMIT`; not used yet |
| `CURSOR`, `CURSOR_IMAGE` | the pointer's picture while the surface has it; the image goes before the shape |
| `POINTER_CAPTURE` | [as above](#details), or ignored |
| `WINDOW_SET`, `_TITLE`, `_AREAS`, `_OWNER`, `POPUP_PLACE` | kept; so far only the flag `NO_FOCUS` counts |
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
- **`PONG`:** the program library answers a `PING` by itself when the program asks for
  events, so one that hangs doesn't answer.
- **`PING`** goes out with input (every event from `CLOSE` up in `enum win_event`), at
  most once a second. Without a `PONG` for 5 s the program is `silent` until one
  comes; the frame shows it from G9.6 on. A program that gets no input is never
  asked, so an idle desktop stays asleep.
- **A process that is gone** while another one holds its channel open: looked up when there
  is something new to tell it, at most once a second, and when all places are
  taken. So such a window goes with the first click on it. Not whenever the loop runs, nor because events
  still wait for a full channel: who holds the channel would see when the loop ran.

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
- **What is typed** reaches the program with the keyboard and nobody else: programs have no
  descriptor for a device or the console, and the console has nothing while the server has them.
- **The way out by keyboard** is looked at before any program's packets are, once
  each turn, and a turn has an end. It asks nobody.
- Nothing is waited on before it was read once: the wait would fail for everybody
  on something that can't be waited on.

**Not contained:**
- **The cost of drawing** is limited ([what a frame may cost](#what-a-frame-may-cost)), but a
  program at its limits can still make every frame take 5 to 10 ms.
- Four processes together can take all of the kernel's room for channel messages
  (K11b's limit). Then nothing gets through until they give it back; the server
  tries again every 10 ms and goes on (boot case: `hoard`).
- A machine without memory: pages are filled in when they are touched, and a
  process that touches one when there is none is ended by the kernel, the server
  too. The kernel would have to reserve them.
- One user can take all 40 places with 10 processes.
- **A window that looks like another** can still ask for a password, and until G9.5 a program can put
  a window over others at any time. It gets the keyboard only by a press on it, or without a pointer when nobody has it.
- **A window can have the keyboard while nobody can see it:** when others lie over it, or it is left out of the
  frames for what they cost. It keeps it, as they could else take it away. The user sees nothing of that until
  frames show which window is active (G9.6).
- **A window nobody can see catches clicks.** [win_proto.h](../../user/lib/win/win_proto.h) promises that one that does is at least faintly
  visible. Nothing makes sure of it yet: a transparent window over others gets their presses, and with them the
  keyboard. G9.7 brings that (opacity and click-through with their floor).

## Memory and time
The server prints one line when it ends: frames; for composing, FLUSH and both, what
half of the frames and 95 of 100 took at most (rounded up by at most 1/16), and the
longest; and its own pages. Measured 2026-12-24 with `wintest pace` (300x200 of new
pixels in the lowest of three windows, partly hidden) and `wintest full` (a window
as large as the screen, all of it new), 120 frames each, 4 CPUs, under the
hypervisor on the M3; us, p50 and p95:

| Screen | Scene | Compose | FLUSH | Both |
|---|---|---|---|---|
| 1280x800 | three windows | 13, 39 | 39, 99 | 53, 151 |
| | whole screen | 79, 87 | 191, 271 | 271, 351 |
| 1920x1080 | three windows (budget, p95: 500, 1000, 2000) | 12, 16 | 39, 59 | 51, 91 |
| | whole screen (budget: 2000, none, 5000) | 159, 167 | 431, 463 | 607, 639 |
| 2560x1600 | three windows | 12, 33 | 37, 83 | 51, 115 |
| | whole screen | 1215, 1343 | 799, 991 | 1983, 2303 |

- Checked by hand, not by a test. In each of these a frame came each 16.7 ms on
  average, and no two were more than 26 ms apart.
- **On a Mac with nothing else to do** the same work takes up to 8 times as long, as its
  clock goes down: 3.8 ms (p95) for the whole screen at 1920x1080, 4.6 at 2560x1600. The
  table is with one other busy program on the Mac.
- **See-through content** costs more: a layer as large as the screen 1.4 ms at
  1920x1080 on the host at -O2 (an opaque one 0.17 ms; experiment E3).
- **With a busy thread on every CPU** (`wintest pace 4`) frames keep their pace
  (16.7 to 16.9 ms on average, once 33 between two). FLUSH took 0.3 ms (p95) in most runs and
  2 to 5 ms in one, as the Mac's own threads that do the device's part have to wait too.
- **FLUSH alone,** a changed whole screen (experiment E1), before and after the kernel copied
  whole words (K3): 1.21 and 0.15 ms at 1280x800, 2.43 and 0.31 at 1920x1080, 4.87
  and 0.74 at 2560x1600. So one thread is enough, and time gives no reason for K4
  (FLUSH without a copy). Memory still may: the second screen buffer stays.
- **Why frames may come late:** the Mac wakes an idle virtual machine 2 ms late on
  average, up to 5.
- The server's own memory is 176 to 212 KiB with one or two programs (144 before G9.4; budget
  for this step: 2 MiB).
- The screen's buffer (4 MiB at 1280x800) and the programs' pictures are shared
  memory, not counted above.
- **In `/bin`:** the four programs are 182 KB, 29 more than before G9.4, and the image as much larger. All but `compose.c` is built for size
  (`-Os`), so G9.2 and G9.3 made the image only 4 KB larger. The smallest machine that
  boots still has 10,048 KiB (9,984 are too little): 192 KiB are left of
  the `small-ram` case's 10 MiB.

**Beside programs that misbehave** (2026-12-24, hypervisor on the M3, 4 CPUs, one run each;
from the commit of a 640x400 window to its `FRAME_SHOWN`, picture after picture). As
frames come 60 times a second, about 16.6 ms is the best there is:
| Next to it | Mean | Longest |
|---|---|---|
| nothing | 16.6 ms | 21 ms |
| garbage, wrong sizes, never reading, changing pixels, wrong descriptors, held channels | 16.6-16.7 ms | 20-22 ms |
| 20 programs killed | 16.8 ms | 81 ms: one FLUSH took 61 |
| a flood of 14 million requests a second on 4 connections | 16.7 ms | 21 ms |
| all of the kernel's messages taken for 0.3 s | 17.6 ms | 308 ms: until they are back |
| the flood, all on one CPU | 17.1 ms | 48 ms |

- On one CPU the flood once delayed a picture by 34 ms on average and 90 at most, when the
  server's thread wasn't urgent yet (measured to `DONE`, without the wait for a frame).
- The longest packets on the host at -O2 (M3): 1,024 `COMMIT`s of a surface with 511
  subs 1.8 ms, 999 `BUFFER_DESTROY`s 0.3 ms, 1,024 `WINDOW_ORDER`s 0.1 ms however many windows there are, 512 new windows 0.2 ms, all others tried
  about 0.1 ms or less; the end of a program with 512 windows 0.02 ms.
- Refusing a connection because all places are taken costs a look at every channel,
  8 us for 40 of them on the M3: 0.5 ms a turn at most, inside the 1 ms new connections have.
- `winbad` (50 KB) is not in the normal image.

## Tests
- **Host** (`make test-ws`, [tests/host/g9](../../tests/host/g9/README.md)): the
  server, the library and the heap under ASan and UBSan, and a check that the
  pure parts call nothing from outside and hold no system call (`pure.sh`: the
  symbols and the disassembly, tried on a probe that has each).
- **Goldens:** `ws_replay` runs the server's own code with winhello's picture;
  `tests/boot/g9/goldens` holds the frame's SHA-256.
  The scene of `g9-three` is one file for both sides (`wintest_core.c`).
- **The pointer and the keyboard** (`test_ws_seat`): each rule by itself, each shape, the
  keymap against the console's (which was compared with QEMU's keys); then 200,000 random events of four devices
  and changes of three programs' windows, grabs, captures, lost events and unplugged devices among them.
  A model with its own list of windows, written from this page, says for each turn what every
  program hears, word for word, and what its state page has.
- **What is done elsewhere** (`test_ws_quiet`): 960 scenes twice, [as above](#what-another-program-can-see-of-typing);
  60,000 were run once.
- **Random scenes** (`test_ws_scene`): after each of 100,000 steps, drawing what is
  damaged gives what drawing everything gives, and touches nothing else. Every eighth is
  compared with a slow look at each pixel, which works out places, order and the windows
  left out by itself.
- **Boot** (`tests/boot/cases.d/g9.sh`, `make test-g9-boot`): `g9-first` and
  `g9-first-ramfb` (one window equals the golden, then the console is back),
  `g9-three` (three programs' windows, one see-through, one enlarged; raised, moved,
  changed in part, closed: a golden after each), `g9-pace` and `g9-hog` (120 frames,
  each request answered once and in order; the second with a busy thread on every CPU),
  `g9-after` (winhello and Ctrl-C; the program, the server and desk killed and
  desk asked to end, three times each: the screen free, nobody left, all pages
  back; after Ctrl-C the server's own line; desk asked to end once more with a
  program that ignores everything and a server stuck on a full log), `g9-nopriv` (what the program may
  not do, reading what is typed or saying whom Ctrl-C ends among it, who the
  server is, starting things without desk).
- **The pointer and the keyboard** (G9.4): `g9-input` (tablet), `g9-mouse` and `g9-type`: the harness
  plays `tests/boot/g9/input.script` on QEMU's devices, two windows print what they are told,
  and every line has to be the one that the host replay wrote for the same script (`*.expect`); the frames
  with the pointer in them too. In each, the console has to have nothing of what was typed.
  `g9-leave`: the way out, then `exit` typed on that keyboard is the shell's. `g9-after` types on it before and
  after each way the desktop can end. In the test image: `g9-bad-grab` (a program that asks for the
  pointer and for huge pictures for 6 s, while the harness clicks on another one's window and types into it: it
  hears nothing, its state page doesn't move, the other has every key), `g9-bad-leave` (two programs that capture
  the pointer, hide it, flood and never answer; the way out on one CPU), `g9-bad-hang` (that image's
  server hangs on F12: it is ended, and the console has its keyboard).
- **Misbehaving programs** (G9.2). Host: `test_ws_out` (what is joined, against a
  model with 300,000 events; limits, partly sent queues, pings), `test_ws_bad` (places,
  turns, everybody's limits, tricks with channels, then 300,000 packets in about 10,000
  sessions of anything, while one program shows picture after picture and each is
  there within a bounded number of turns). Boot, in an image of their own: `g9-bad-garbage`
  (garbage, sizes that would wrap), `-flood` (flood, never reading, pixels that change
  while they are read), `-fds` (pipes, files, channels as pools and as connections, on
  one CPU), `-kill` (killed at any moment, a dead program's channel held by another,
  all of the kernel's messages taken). Beside each `winbad good` goes on showing two
  pictures in turn, fails if one isn't on the screen within 10 s, and its last frame has to be
  the golden one. For that it waits for two more frames when the attacks are over: a window of
  theirs may still be on the screen when they say so.
- **Mutants** (`tests/host/g9/mutate.py`): G9.2 426, 423 caught (11 by the session's
  random test alone, `r-...` and two more). The parts of G9.3 and all of `main.c` again
  after the review: 274, 270 caught. Those left change nothing one could see: `u-over` and
  `m-turn` (a program that is over isn't told anything more either way),
  `p-stretch-start` and `p-list-hide` (an empty stretch or box has no pixel),
  `f-made-next` (the wait before the next frame forgets it too).
  G9.4 (`i-...`, names of the list's part for it): 216, 214 caught. Of the 38 that
  survived a first run 31 showed something no test looked at and have a test now, five were code that did nothing and
  are gone. `gone-pointed` and `gone-cursor` stay: what they forget is looked up anew before anything reads it.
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
- `ws_pressed` is called in the middle of a press: `seat.c` looks at everything again
  afterwards, as it may have grabbed, focused or raised something.
- `test_ws_bad` has devices too: a check of the screen there needs the pointer on a window that hides it.
- `WS_GONE` is a result of `ws_sys`; the change is `WS_GONE_SURFACE`.
