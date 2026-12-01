# Panic QR code: research brief

**Date:** 2026-12-01. **Asked for by:** Lao ("add a way for kernel panic to
create a QR code like how Linux has it"). Scope approved in the task; this
note records the facts and the choices. Raw notes:
[EXTERNAL.md](EXTERNAL.md) (how others do it, browsers, Base45) and
[QR-FACTS.md](QR-FACTS.md) (the QR standard, as publicly described).

**Clean room.** Prose only: LWN, the Linux kernel mailing list's cover
letters and commit messages (no diffs), the Fedora wiki, Microsoft docs,
RFC 1950, 1951 and 9285, the WHATWG Compression spec, MDN, and public
tutorials of ISO/IEC 18004 (thonky.com's QR tutorial, Nayuki's prose page,
Wikipedia). No Linux code, no QR library's code. Two encoders and one
decoder are used only as **test oracles**, run, never read: macOS
CoreImage (`CIDetector`, `CIQRCodeGenerator`) and the Python `qrcode`
package, both already on the Mac.

## What others do (idea level)

- **Linux drm_panic** (6.12, Rust, a build option): the panic screen
  can show a QR code. With a base URL configured, the kernel log is
  zlib-compressed, turned into decimal digits (13 bits to 4 digits, later
  56 bits to 17) and put in a QR numeric segment after the URL; a
  Fedora-hosted page reads it from the URL fragment in the browser, so the
  server never sees it. The panic handler can't allocate or lock.
- **Windows** bug-check screens show a QR code that is a static help link,
  no crash data.
- Nothing found for Android, ChromeOS or consoles that carries crash data.

## Facts that decide the design

- **QR capacity.** Version v is 4v+17 modules a side. Data capacity grows
  from 19 bytes (1-L) to 2,956 (40-L). Level L restores 7% of the
  codewords, M 15%. A screen or terminal is a clean source, so L.
- **Modes.** Numeric: 3 digits in 10 bits. Alphanumeric (0-9, A-Z, space,
  `$%*+-./:`): 2 characters in 11 bits. Byte: 8 bits. Segments of
  different modes can follow each other in one symbol.
- **Binary in a URL, per QR bit:**
  | Encoding | QR bits per data bit | URL-safe |
  |---|---|---|
  | base64url, byte mode | 1.33 | yes |
  | Base45 (RFC 9285), alphanumeric mode | 1.03 | **no**: needs space and `%`; RFC 9285 says percent-encode in URLs |
  | 13 bits as 4 digits, numeric mode | 1.026 | yes, digits only |
  Numeric wins and survives every scanner and browser untouched.
- **Compression in the browser.** `DecompressionStream("deflate")` is zlib
  (RFC 1950), built into Chrome/Edge 80+, Firefox 113+, Safari and iOS
  16.4+. So zlib means the decoder page needs no library.
- **Terminal size.** Unicode half blocks draw two module rows per
  character, so modules come out square. Version v with a 4-module quiet
  zone needs 4v+25 columns and about 2v+13 rows: v13 fits 80 columns, v15
  is 85 x 43, v20 is 105 x 53, v40 is 185 x 98.

## Choices

1. **Own QR encoder** (`kernel/lib/qr.c`): versions 1-40, L and M,
   numeric/alphanumeric/byte, all 8 masks with the four penalty rules,
   Reed-Solomon over GF(256)/0x11D. No heap, static buffers, small frames.
   Raw codeword counts come from drawing the function patterns, so the
   tables can't drift from the layout.
2. **Own zlib compressor** (`kernel/lib/deflate.c`): LZ77 with hash
   chains, one block, fixed or dynamic Huffman, whichever is shorter.
   Dynamic codes matter: kernel log text barely shrinks with fixed codes
   (literals stay 8-9 bits). About 400 lines; checked against Python's
   zlib. Log-like text goes to about a quarter of its size.
3. **Payload format 1**: a TLV record (message, flags, build id, CPU,
   uptime, thread, the trap frame on a fault, the log), zlib, 13-bit
   groups as digits, in `https://getc2o.com/panic#1.<digits>`. The URL
   prefix is a byte segment; the digits a numeric one. Format in
   [docs/modules/panic.md](../../docs/modules/panic.md).
4. **Fit:** the message and registers always go in; the log is cut from
   the oldest whole line until the record fits the version cap. Default cap
   **version 15** (85 x 43 characters), `c2o.panic_qr_max=N` to change.
5. **Log ring** (`kernel/core/klog.c`): the last 16 KiB of kprintf output,
   one atomic add per byte, read without a lock.
6. **Serial first**; a `struct panic_screen` hook for a display driver
   later (ramfb or virtio-gpu); not built now.

## Risks

- A scanner app may show the long URL before opening it: fine, it's ours.
- A QR code on a panic screen can be faked to point elsewhere (raised in
  the Linux discussion). Our decoder runs entirely in the page and the
  data never leaves the phone; the page should say so.
- Mask choice: encoders disagree on the penalty details (CoreImage and
  Python `qrcode` pick different masks for the same data). Any mask
  decodes; ours follows the four rules as written and is tested against a
  separate scorer and hand-scored patterns.
