# 022: The text console: our own font, a second console sink, the keyboard in the kernel, the panic QR on screen

**Date:** 2026-12-01 · **Status:** accepted (G4)

## Decision
- **Our own 8x16 bitmap font** for the kernel console, drawn for C2O
  (`kernel/drivers/display_font.txt`, a table generated from it). ASCII
  only, a box for anything else; cells twice the size on 2560x1440 and up.
  The desktop's type (G7, `c2o-text`) is separate; the console needs no
  font file, licence or rasteriser.
- **The console is a second sink of `console.c`**: it gets exactly the
  bytes the UART gets (after `\n` becomes `\r\n`), so kprintf, programs'
  output and the terminal's echo all reach the screen through one path, and
  the serial log stays the record of what the screen shows. The sink never
  runs while the kernel panics.
- **Drawing in the sink, flushing on a thread.** The sink runs under the
  console's output lock with interrupts off, so it only draws into the
  frame (its own spinlock ranks 252, above that lock) and marks a dirty
  rectangle; scrolls, resizes and the start only change cells and mark the
  console stale, and a `console-flush` thread repaints it one text row per
  lock hold and flushes every 20 ms. The console is
  the display's one **client**: told before a mode change (stop drawing)
  and after (redraw on the new frame).
- **The console takes the screen when init starts** (the end of
  `input_init`): the boot frame shows while the kernel starts. Display and
  input tests own the screen and keys; `c2o.console=off` keeps the boot
  frame.
- **Keyboards type into the console terminal in the kernel**, through the
  same `console_input` the UART uses, with one US layout from the codes
  virtio-input carries. Layouts, input methods and arrow-key editing belong
  to user space later (G11 and the terminal app); the kernel only needs a
  working console now.
- **The panic screen** (`panic.h`'s `struct panic_screen`): black, the
  caption, the QR code with a white quiet zone of four modules at the
  largest whole module size up to 8 pixels, drawn on the panicking CPU with
  no locks, then `display_panic_present`.
- **Testing the screen by replay:** a host tool runs the kernel's console
  core over the bytes the serial port printed after the console started;
  the boot cases require the screendump to equal that frame byte for byte.
  Panic screens are checked by decoding the QR code off the screendump with
  CoreImage and comparing it with the printed URL.

## Why
- A console font of our own is quick to make, has no licence question, and
  is tiny (1.5 KiB).
- One output path keeps the screen and the serial log identical, which is
  what makes the replay test possible: no stored golden can drift from what
  the kernel prints.
- The output lock can be taken from any context, so the sink must never
  sleep or wake; drawing under a higher-ranked spinlock and flushing from a
  thread keeps every lock rule.
- The panic screen re-uses the display's lock-free takeover from G2; a
  phone can read the code off a real screen as CoreImage reads it off the
  screendump.

## Consequences
- Under a flood of output the screen catches up on the next ticks rather
  than with every line.
- No colours, no scrollback, no arrow keys on the console yet.
- Lock rank 252 (the console) joins the registry (by Request).
