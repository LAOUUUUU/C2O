# 009: Panics end with a QR code holding the whole report

**Date:** 2026-12-01 · **Status:** accepted (panic QR, asked for by Lao)

## Decision
- **Every panic and fatal exception draws a QR code** after the usual
  report: the URL `https://getc2o.com/panic#1.<digits>` with the message,
  build, CPU, thread, uptime, the trap frame on a fault, and the newest log
  lines that fit. A phone scan gets the report off a machine with no serial
  cable or screen capture. On by default; `c2o.panic_qr=0` turns it off,
  `plain` drops the colour escapes, `c2o.panic_qr_max=N` sets the size.
- **The data rides in the URL fragment**, which browsers never send to a
  server: the getc2o.com/panic page decodes it on the phone.
- **Own code for all of it**, written from public descriptions: a QR
  encoder (versions 1-40, L and M, three modes, all masks), a zlib
  compressor, a log ring. Nothing from Linux's drm_panic beyond the idea.
- **Format 1** (exact text in [modules/panic.md](../modules/panic.md)):
  a TLV record (unknown tags skipped, so later formats can add fields),
  zlib (RFC 1950), then 13 bits as 4 decimal digits in a QR numeric
  segment; the URL prefix in a byte segment. ECC level L.
- **Fitting:** message (up to 1,024 bytes; longer ones are cut and
  flagged) and registers are never dropped; the log loses its oldest whole
  lines first. Default cap version 15 (85 x 43 characters); a report that
  needs more without any log gets a larger version.
- **The log** is a 16 KiB ring of kprintf output (`klog.c`), written with
  one atomic add per byte and read without a lock. It ends where
  `panic_begin` first ran, so the report's own lines aren't repeated.
- **Panic path:** after `panic_begin`; no locks (prints through the
  console driver's putc, never `out_lock`), no heap, static buffers, small
  frames; a panic inside the QR code prints one line and halts.
- **Decoders treat the link as hostile** (anyone can send one): limits on
  digits, inflated size and number lengths, no trailing data, text shown
  as text. Written into the format's spec.
- **Screens later:** `struct panic_screen` is the hook a display driver
  (ramfb, virtio-gpu) registers; nothing registers yet.

## Why
- **Numeric digits over Base45 or base64url.** Per QR bit, 13-bit groups
  in numeric mode cost 1.026 bits per data bit, Base45 in alphanumeric mode
  1.03 but needs space and `%` in a URL (RFC 9285 says percent-encode),
  base64url in byte mode 1.33. Digits are URL-safe and no scanner or
  browser changes them.
- **zlib over our own format**, because every current browser inflates it
  natively (`DecompressionStream("deflate")`): the decoder page needs no
  library and no server. Dynamic Huffman is worth its ~150 lines: log text
  barely shrinks with fixed codes; with dynamic ones log-like text goes to
  about a quarter.
- **Level L:** a terminal or screen is a clean source; L holds about 25%
  more than M.
- **Version 15 by default:** 85 columns by 43 rows fits a usual terminal
  window and holds the message, registers and about 15 boot-log lines;
  bigger terminals can raise the cap.
- **A TLV record with the trap frame verbatim** keeps the kernel side tiny
  and lets the decoder name every register; ULEB128 lengths keep small
  fields at one byte.

## Rejected
- **The log as plain text in byte mode:** about 4x less log per code.
- **Base45** (RFC 9285): not URL-safe as is.
- **Data in the query string:** it would reach the web server's logs.
- **Building the display driver now:** the serial console is what every
  C2O machine has today; ramfb comes with the first framebuffer work.
- **Copying drm_panic's encoder or its 56-bit/17-digit grouping:** clean
  room; the 13/4 grouping is within 1% and simpler to specify.

## Consequences
- The website gets a `/panic` page built from modules/panic.md
  (`tools/panic-decode.py` is the reference).
- `kprintf` writes every byte to the ring too: one atomic add per byte.
- About 230 KiB more .bss (the compressor's token and hash-chain arrays
  are 130 KiB of it; then the record and log copies, the log ring, QR
  bitmaps) and 27 KiB of code. Static on purpose: nothing to allocate in a
  panic.
- Format changes bump the number in the URL; the page keeps decoding old
  ones.
