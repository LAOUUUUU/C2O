# 035: the window server: one process, one thread, pure parts

**Date:** 2026-12-24 · **Status:** accepted (G9; steps G9.1 to G9.4 built)

## Decision
- **One user-space server, one thread, one loop,** as the build plan says
  ([research/g9-window-server](../../research/g9-window-server/RESEARCH.md)).
  Only the wait and the screen's FLUSH may block. There are no locks, and tests
  can replay the order of events.
- **The parts are pure; the system is a table.** Session, scene, composing and
  the loop itself make no system call. They reach channels, memory, the screen
  and the clock through `struct ws_sys`. The host tests give them a small
  machine in memory and run the same code, also for the golden frames.
- **The session says what changed, `main.c` passes it on.** One change at a
  time, in the order of the requests. Later parts (input, window rules) add a
  line there and don't touch the session.
- **`/bin/desk` stands between the system and the desktop.** It alone needs the
  `DEVICES` privilege. The server is a service user (uid 20) with `URGENT` only;
  programs are an ordinary user (uid 1000) without privileges. They get the
  descriptors meant for them and no others.
- **A program makes its own channel** and sends the server one end, through a
  channel `desk` made. So each program pays for its own messages, and there is
  no round trip. The message has one descriptor and no bytes; `HELLO` is
  already waiting in the channel.
- **The lifeline.** The server's descriptor 0 is a pipe only `desk` can write
  to. However `desk` ends, the pipe closes, the server ends, programs lose
  their connection and the console has the screen again. Nothing has to be
  signalled for that, and a killed `desk` leaves nothing behind. The server
  ignores Ctrl-C, which reaches everything `desk` started: `desk` decides, and the
  server ends in order.
- **Nobody but `desk` can read the console.** The one `desk` gets is open for
  reading and writing, and a copy of it would read what the user types. The
  server and programs get one that is only for writing, and don't have the
  privilege to open another.
- **Each program's state is one block of at most 1 MiB**, with tables as long
  as the protocol allows. Only touched pages cost memory. One call gives it all
  back, and one program can't use up another's. What has no fixed size (titles,
  rectangles, later parts' own data) comes from the rest of the block.
- **Objects sit in slots that never move.** A sorted index leads from ids to
  slots; free slots are used again. So parts may keep a pointer until they are
  told the object goes, and only living objects count against the limits.
- **Every request goes through the session once,** also the ones no part acts on
  yet: it checks, resolves the surfaces, keeps what is a setting, and passes the
  rest on. So later parts don't have to touch it.
- **A destroy gives one change per surface,** deepest first, and a slot is free
  only after the change has been passed on.
- **An end nobody reads is not waited for.** Once a program's channel is full, its
  events wait in a queue of 1,024 events or 128 KiB (G9.2). In it, events that only say
  how things are now replace older ones; nothing else is dropped, and a full
  queue ends the connection.
- **Limits for all programs together leave each its share** (G9.2). The build plan only
  had totals; with those alone, 8 connections that take 512 surfaces each would make
  the next request of an innocent program its last. So the first few objects and
  64 KiB of each program don't count, and what goes beyond comes from one store.
- **A second thread closes descriptors** (G9.2): all that the parts close, as each may be
  a program's. It is the one exception to the single thread, and shares nothing
  with it but a ring of numbers.
- **Whether a program answers is only asked after input** (G9.2), so an idle desktop
  sleeps. Whether its process still exists is looked up when there is something to tell it.
- **What misbehaves is tested in an image of its own,** so that the test program
  costs the normal image nothing.

## Choices in G9.1 that a later step changes
| Now | Later |
|---|---|
| Every turn shows, then sends, so `DONE` after a commit means "shown" | G9.3 (done): frames at 60 Hz, `FRAME_SHOWN` says it |
| A commit redraws the whole window, one damage box | G9.3 (done): `DAMAGE`, up to 16 boxes |
| The first content puts a window in the middle; new ones are on top | G9.5 |
| `desk` doesn't open the input devices: nothing would read them, and Ctrl-C on the keyboard is the way out | G9.4 (done): it takes all of them; the way out is Ctrl+Alt+Backspace held for a second, until G9.9 settles it |
| The server ending ends everything | G9.9: `desk` starts it again |
| `seat.c` has the calls between input, window rules, popups and frames, and does nothing | G9.4 (done) |
| Requests outside the first set are checked, then do nothing | their steps |

## Choices in G9.3
- **Bands from the top down** instead of cutting damage by each window's shape: a
  pixel is drawn by one opaque window at most, whatever programs open, and a box
  has no list that can grow without end.
- **What a frame costs has a limit, and each program its share.** Counting 8 screens'
  worth and 1,024 layers from the top down, as the plan has it, would let one
  program's windows push all others off the screen. So every program's (a process's)
  topmost window comes first, and what is left is shared evenly.
- **Whole windows are left out, not layers at single pixels.** The first version let 8
  see-through layers count at each pixel, chosen by program. It had to work that out
  wherever windows cross, and 512 thin windows took 45 to 60 ms. Now the area is
  counted once before a frame, and drawing needs no choice: a bit for each open pixel of a
  row and one look at each layer. Every step of that has a fixed limit. 256 boxes instead of the
  plan's 1,024: the time for narrow windows grows with their number.
- **Raising a window draws all of it again.** Drawing only what others hid of it means
  looking at every window it passes, and a program can ask for that a thousand times in
  one packet.
- **ARGB is blended and other sizes are shown now,** though the plan has see-through
  windows and scaling in G9.7. Without them, hidden parts and damage would have been
  built on a picture that is wrong. Both are simple: 8 bits as encoded, the nearest
  pixel. Linear light, smoothing and a window's opacity come with G9.7, when the
  drawing library is in the server.
- **A frame waits for its time,** also after a long rest: a change is on the screen
  up to 1/60 s later. The first frame after a rest could be made at once; to be
  looked at when there is a pointer to follow (G9.4).
- **What a program's `DAMAGE` says is believed.** Checking it would mean keeping a
  copy of every window.

## Choices in G9.4
- **All keyboards and pointers or none.** `desk` doesn't start if it can't have one: a keyboard
  left to the console would type into the shell behind the desktop.
- **The console gets its keyboard back by the server's end,** whatever that is, and by nothing
  else: no message, no order of steps that a crash could skip. For the one case where the
  server doesn't end, a hang, its second thread ends it when somebody types and nobody
  reads for 4 s. `desk` can't see a hang without asking all the time.
- **The way out is the server's own,** looked at with the keys and before programs. `desk`
  knows it by the server's status, so nothing else has to be told.
- **What is down is kept for each device** and cleared when it is gone or lost events. The kernel can't
  say yet which keys are really held (K5), so one that was held all along counts as up until it is pressed again.
- **The lock keys' lights come from the kernel** (`INPUT_INFO` now has them), as they may be
  on before the desktop starts. The smallest part of K5; `ws_sys.device` says it, and whether a device is a keyboard or a pointer.
- **A press elsewhere ends a capture.** Otherwise one program could keep the user from all others.
- **After the review** (2026-12-25): nobody has the keyboard when its window goes, until a press (the first version gave
  it to the topmost, which could be a window nobody saw). Modifiers only for who has the keyboard: whoever has the
  pointer would else see when a password has capitals. The events of all devices are merged by time. What other
  programs' windows cost never takes the keyboard or a capture away.
- **After the second review** (2026-12-31): not only what a program is told must not depend on what is typed elsewhere, but
  also when. So `FRAME` is answered by the program's own requests alone (a commit after a frame's beginning waits for the next,
  even if that one is still free), and what changes is told in the same turn. Tested by running each scene with
  and without keys. A fixed rule for each message would have missed what that found: a frame's answer, windows left out, and a
  dead child's connection.
- **After the third review** (2027-01-02): a frame's time is the time it was for, and what there is to say goes out before the frame is
  drawn. When a frame was done said whether others drew. `LEAVE` has the last place that was told. The test now also varies the pointer,
  lets frames take time, and has a slow reader: with that it would have found all three. Devices are read until nothing comes: the
  kernel gives 32 events at a time, and the test's devices gave all at once, so a click could come after the key that followed it.
- **Moves are looked at once a turn.** Programs get the last place; the cost of a turn doesn't grow
  with a mouse that reports 8,000 times a second.
- **Shapes are drawn from distances,** not kept as pictures: 19 shapes for any scale in 1 KB of
  data, without the drawing library.
- **The pointer's first move after a rest is shown at once** (left open in G9.3): measured, half of
  such moves were on the screen within 0.2 ms, 95 of 100 within 0.5. Waiting for the frame's time it was
  2 to 3.5 and 12 ms, on top of what the hand, the host and the display take: enough to feel heavy.
  Programs' frames wait for their time as before, so that those that draw together are shown together.
- **The program library answers `PING`** when the program asks for events. Nobody else would
  think of it, and a program that hangs still doesn't answer.

## Not chosen
- **Signals to end the server:** a killed `desk` can't send any.
- **The server making the channels:** one flooder would use up the server's
  share of the kernel's message memory for everybody.
- **A list of changes per packet:** up to 1,024 of them, and pointers in it
  could name a surface that a later record of the same packet destroyed.
