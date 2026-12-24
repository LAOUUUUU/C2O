# 035: the window server: one process, one thread, pure parts

**Date:** 2026-12-24 · **Status:** accepted (G9; steps G9.1 and G9.2 built)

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
  sleeps. Whether its process still exists is looked up when the loop runs anyway.
- **What misbehaves is tested in an image of its own,** so that the test program
  costs the normal image nothing.

## Choices in G9.1 that a later step changes
| Now | Later |
|---|---|
| Every turn shows, then sends, so `DONE` after a commit means "shown" | G9.3: frames at 60 Hz, `FRAME_SHOWN` says it |
| A commit redraws the whole window, one damage box | G9.3: `DAMAGE`, up to 16 boxes |
| Pixels are copied one to one, without their alpha; scaled content is cut, not scaled | G9.7 |
| The first content puts a window in the middle; new ones are on top | G9.5 |
| `desk` doesn't open the input devices: nothing would read them, and Ctrl-C on the keyboard is the way out | G9.4 |
| The server ending ends everything | G9.9: `desk` starts it again |
| `seat.c` has the calls between input, window rules, popups and frames, and does nothing | G9.4 |
| Requests outside the first set are checked, then do nothing | their steps |

## Not chosen
- **Signals to end the server:** a killed `desk` can't send any.
- **The server making the channels:** one flooder would use up the server's
  share of the kernel's message memory for everybody.
- **A list of changes per packet:** up to 1,024 of them, and pointers in it
  could name a surface that a later record of the same packet destroyed.
