# 030: our own window protocol, version 1

**Date:** 2026-12-23 · **Status:** accepted (G8)

## Decision
- **Our own messages over one kernel channel per program,** as the approved
  desktop plan says (research/desktop, section 2.2). AppKit, user32 and later a
  Wayland bridge translate to them, so they are shaped by what all three need,
  not by one of them.
- **Packets of records.** One channel message holds everything about a frame
  and is handled whole. Each record says how long its fixed part is, so fields
  can be added; unknown fields must be 0, so nothing is silently ignored.
  The exception is `HELLO`, read before a version is agreed: its unknown bytes
  are ignored. Each side sends only what that version has, and a program skips
  an unknown event only as a safety net.
- **Asynchronous.** No request waits for an answer; `SYNC` exists for the rare
  case that needs one. What programs poll is on a shared page.
- **State changes apply at `COMMIT`, sizes by configure and answer,** so a
  half-drawn window is never shown.
- **Ids are never used twice** in a connection. That removes the races of late
  messages: a request about something that is gone does nothing. The server
  keeps only the highest id of each kind, so a skipped one counts as gone
  (settled in G9.1).
- **A buffer is released once,** when no surface shows it, has it attached or
  uses it as its mask or cursor any more (settled in G9.1; it was "one for each
  commit"). A count per commit would hand back a buffer that is still on the
  screen, as soon as it is shown twice.
- **Lengths in 1/256 of a unit,** pixels by rounding each edge, screen scales
  in quarters: 1.25, 1.5 and 1.75 come out without gaps.
- **Broken rules end the connection; refusals never do.** A program can't
  probe what it is not allowed by watching for errors.
- **The server never waits for a program.**
- **One table drives the codec.** Both sides use the same encoder and decoder,
  and a packet is read through before any of it is acted on.

## Reviewed against
AppKit, user32, Wayland's shell protocols, a terminal, a game and a screen
reader (a design review by a second model, 2026-12-23). It found 13 gaps, all
closed before the first version: races that ended the connection, no flow
control, showing without activating, changing owners, popup alignment, menus
of programs without windows, input method clauses, clipboard against drag
offers, pointer lock answers, the end of a server-side drag, system settings,
rules against click-catching windows, and rounding at fractional scales.
The Mac and Windows track milestones M9 and W8 review it again with their
fixture programs, as the plan asks, before G9 is finished.
