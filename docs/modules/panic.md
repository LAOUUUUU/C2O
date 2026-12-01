# Panic QR code

When the kernel panics or takes a fatal exception, it prints the report on
the serial console as before and then draws a **QR code** holding the whole
report: the message, the registers of a fault, the build, the CPU, thread
and uptime, and as many of the log lines before the panic as fit. A phone
scan opens `https://getc2o.com/panic#1.<digits>`; the page decodes the
report in the browser. The data is in the URL **fragment**, which browsers
never send to a server. The same idea as Linux's drm_panic QR code, our own
design and code (decision [011](../decisions/011-panic-qr-code.md),
research [panic-qr](../../research/panic-qr/RESEARCH.md)).

```
C2O PANIC: deliberate panic for the panic QR test (c2o.test=panic, 42)
c2o: panic qr: version 15, 15 log lines (older ones cut); scan it to read the report
█████████████████████████████████████████████████████████████████████████
████ ▄▄▄▄▄ █▀▄▀ ▄█ ...                                              ▄▄▄▄
...
c2o: panic qr end
c2o: panic url: https://getc2o.com/panic#1.0789301264...
```

## Files

| File | What |
|---|---|
| `kernel/lib/qr.c`, `kernel/include/qr.h` | QR encoder: model 2, versions 1-40, ECC L and M, numeric/alphanumeric/byte segments, Reed-Solomon, all 8 masks with the four penalty rules. No heap, static buffers, deterministic. |
| `kernel/lib/deflate.c`, `kernel/include/deflate.h` | zlib compressor (RFC 1950/1951): LZ77 with hash chains, one block, fixed or dynamic Huffman, whichever is shorter. No heap. Input up to 20 KiB. |
| `kernel/lib/panic_payload.c`, `kernel/include/panic_payload.h` | Builds the record, compresses it, turns it into digits, fits the log, encodes the symbol; draws it as text. Pure: host-tested. |
| `kernel/core/klog.c`, `kernel/include/klog.h` | The log ring: the last 16 KiB of kprintf output. |
| `kernel/core/panic_qr.c`, `kernel/include/panic.h` | Kernel side: boot options, collecting the report, printing, the screen hook, the nested-panic guard. `panic_fault()` for trap reports. |
| `kernel/core/console.c` | kprintf feeds the ring; `panic_begin` marks the log's end; `panic()` and `panic_fault()` call the QR code through `raw_out` (no lock). |
| `tools/panic-decode.py` | The reference decoder (standard library only): `panic-decode.py URL`, `--json`, `--batch`. |
| `tools/qr-oracle.swift` | Test oracle: decodes QR codes with macOS CoreImage (matrix files or a serial log), and draws CoreImage's own. |
| `tests/host/test_{qr,deflate,klog,panic}.c`, `tests/host/qr_ref.py` | Host tests (below). |
| `tests/boot/panic_qr_check.py` | Boot test check: the decoded report against the printed one. |

## Boot options

| Option | Effect |
|---|---|
| `c2o.panic_qr=0` (or `off`) | No QR code. The panic report is printed as before. |
| `c2o.panic_qr=1` (or `on`, the default) | Black modules on white with ANSI colours: right on dark and light terminals. |
| `c2o.panic_qr=plain` | No escape codes; the light modules are drawn as blocks, which is right on a light-on-dark terminal without colour support. |
| `c2o.panic_qr_max=N` | Largest version, 1-40 (default 15: 85 x 43 characters). Larger holds more log lines. |

## The URL format (version 1)

This section is the specification the getc2o.com/panic decoder is built
from. `tools/panic-decode.py` implements it.

### 1. URL

```
https://getc2o.com/panic#<format>.<digits>
```

`<format>` is `1`. `<digits>` is one or more ASCII digits `0-9`, nothing
else. A decoder must refuse any other format number. In the QR code the
part up to and including the `.` is a byte-mode segment and the digits a
numeric-mode segment.

### 2. Digits to bytes

The zlib stream's bytes are read as one big-endian bit string (the first
byte's most significant bit first), cut into groups of 13 bits. Each full
group is written as **4 decimal digits** (0000-8191, zero-padded). A last
group of r bits (1 <= r <= 12) is written with 1 digit for r = 1-3, 2 for
r = 4-6, 3 for r = 7-9 and 4 for r = 10-12, holding the value of those r
bits.

To decode D digits:
1. G = ceil(D / 4) groups; the last has L = D - 4(G - 1) digits (1-4).
2. The byte count is n = floor((13(G - 1) + B) / 8) with B = 3, 6, 9, 13
   for L = 1, 2, 3, 4.
3. The last group holds r = 8n - 13(G - 1) bits; it must be 1-13 and must
   need exactly L digits by the rule above, else the URL is invalid.
4. Each full group's value must be below 8192, the last group's below
   2^r. Concatenate the groups' bits (13 each, then r) into n bytes.

Example: bytes `FF FF` -> bits `1111111111111 111` -> groups 8191 and 7 ->
digits `81917`. Back: D = 5, G = 2, L = 1, n = floor((13 + 3) / 8) = 2,
r = 3.

### 3. zlib

The bytes are a zlib stream (RFC 1950: header, deflate data, Adler-32 of
the record). In a browser: `new Response(new Blob([bytes]).stream()
.pipeThrough(new DecompressionStream("deflate"))).arrayBuffer()`. The
kernel writes header `78 01` and a single block.

### 4. The record

A sequence of fields, each:

| Bytes | What |
|---|---|
| 1 | tag |
| ULEB128 | length of the value in bytes (7 bits per byte, low first, high bit = more) |
| length | value |

The kernel writes the fields below in increasing tag order, each at most
once; `message` is always present. A decoder must skip tags it doesn't
know (later formats may add them) and refuse a field that runs past the
end.

| Tag | Name | Value |
|---|---|---|
| 1 | message | UTF-8 text (any bytes; show them with replacement characters): the panic message, without "C2O PANIC: ", at most 1,024 bytes (longer ones are cut and flag 2 set) |
| 2 | flags | ULEB128 bit set: 1 = older log lines exist that aren't in `log`; 2 = the message was cut to fit (it is a prefix); 4 = reserved |
| 3 | build | ASCII: the first 12 hex digits of the kernel's git commit, plus `-dirty` when tracked files differed from it; `unknown` when built outside git |
| 4 | cpu | ULEB128: the CPU that panicked (0 = the boot CPU) |
| 5 | uptime | ULEB128: milliseconds of the system counter since it started (about the time since power-on) |
| 6 | thread | text: the running kernel thread's name (absent before threads exist) |
| 7 | fault | 289 bytes, only for a fatal exception: the exception vector byte (bits 1-0 kind: 0 sync, 1 irq, 2 fiq, 3 serror; bits 3-2 source: 0 EL1t, 1 EL1h, 2 EL0 AArch64, 3 EL0 AArch32), then 36 little-endian u64: x0-x30, sp_el0, elr, spsr, esr, far (the kernel's trap frame, in order) |
| 8 | log | text: the newest lines the kernel logged before the panic, oldest first, starting at a line start; each ends in `\n` except possibly the last (a kprintf cut short by the panic). It may hold any byte, NUL included (a byte another CPU had reserved but not yet written). The panic's own report isn't repeated here |

### 5. Decoding untrusted input

Anyone can send a link with any fragment, so a decoder must treat it as
hostile. `tools/panic-decode.py` does all of this:

- Refuse more than **8,000 digits** (version 40-L holds 7,089).
- Inflate at most **64 KiB** and refuse a larger record (a few kilobytes of
  digits can inflate a thousand times over). The kernel's records are
  under 20 KiB.
- Refuse a zlib stream that **ends early, fails its Adler-32, or has bytes
  after it** (a browser's `DecompressionStream` rejects those too).
- A ULEB128 number has at most **10 bytes** and must fit 64 bits. In
  JavaScript read registers and uptime as **BigInt**: they pass 2^53.
- Refuse a field that runs past the record; skip unknown tags.
- Show message, build, thread and log as **text** (`textContent`, never
  `innerHTML`): they are arbitrary bytes.
- Never send the fragment anywhere; the page works offline.

### 6. What a decoder shows

Message first, then build, CPU, thread and uptime, the fault (kind and
source, ESR/ELR/FAR/SPSR, the registers), then the log, saying when older
lines were cut. `tools/panic-decode.py URL` prints it the same way as the
kernel's serial report.

## How it fits

The record always holds the message (up to 1,024 bytes; `panic()` cuts longer
ones and sets flag 2) and every other field; the log is cut from its
oldest whole line until the QR code fits the version cap
(`c2o.panic_qr_max`, default 15) at ECC level L. If the fields without any
log need more than the cap, the smallest larger version is used. Version 40
always holds them (1,024 bytes of message plus the frame compress to well
under its 2,956 bytes); a last-resort loop would halve the message (flag 2)
if it ever didn't. The cut point is
found by a binary search (about 15 compressions of at most 18 KiB).

Measured on the host test's typical fault (36 registers, thread, build, a
10 KiB log of ~180-character lines): cap 12 carries 2 lines, cap 20
carries 21 lines (3.8 KiB of log in 807 bytes of zlib), cap 40 the whole
log in version 29.

## Safety in the panic path

- Runs after `panic_begin`: interrupts off, other CPUs sent SGI_STOP. It
  takes **no lock** and prints through `raw_out` (the console driver's
  putc), never through `out_lock`, which a stopped CPU may hold.
- **No heap**; every buffer is static (about 230 KiB of .bss: 138 KiB in
  the compressor, 38 KiB for the record, 21 KiB for the log copy and
  symbol, 16 KiB of log ring, 15 KiB in the encoder), every stack frame
  well under the 4 KiB limit (the build checks it). Only the CPU that won `panic_begin` gets here,
  so static buffers are never shared.
- **Nested panics:** a panic or fault inside the QR code re-enters
  `panic()`; `panic_qr_emit` sees its busy flag, prints
  `c2o: panic qr: a second panic while making the QR code; no code` and the
  CPU halts. Boot case `panic-qr-nested` checks it.
- The log ring is read without a lock. A CPU that hadn't stopped yet may
  still be finishing a kprintf: bytes it overwrites during the copy are
  dropped from the front, and the newest byte may be stale.
- The log ends where `panic_begin` was first called, so the report's own
  lines aren't carried twice.

## The screen hook

`panic_screen_set(&screen)` lets a display driver show the code too:
`draw(q, caption)` runs after the serial copy, on the panicking CPU, with
no locks, allocation or interrupts. Nothing registers yet. QEMU's `ramfb`
(a framebuffer set up through fw_cfg) is the smallest first user; virtio-gpu
later.

## Tests

- **`test_qr`**: every version 1-40 at L and M filled to its exact
  capacity (rotating numeric, alphanumeric, byte, and the panic URL's byte +
  numeric shape), one more character must need the next version; every
  mask forced at small and large versions; 40 part-full symbols (pad bytes,
  whole and cut-short terminators, empty data). 136 symbols in all. Each symbol is decoded by
  **CoreImage** (text, version, level and mask must come back) and compared
  module for module with the **Python `qrcode`** package's symbol for the
  same segments, version and mask. Mask choice: a separate naive penalty
  scorer must agree on every symbol and 400 random matrices, three
  hand-scored patterns pin the rule values, and three inputs where two
  masks tie must pick the lower number. Three **known-answer symbols**
  (`qr_golden.h`, drawn by the Python package: 1-M numeric, 7-L
  alphanumeric with version information, 10-M byte in five blocks) run on
  every machine, so the encoder keeps an outside check where CoreImage and
  Python's `qrcode` aren't installed. Argument checks, bit counts from the
  standard's examples, capacities.
- **`test_deflate`**: 115 streams (empty, runs, all byte values, random,
  log-like text, distances near the window's end), each inflated by
  **Python's zlib** back to its input with nothing left over; deterministic;
  exact output buffers suffice and one byte less is refused (ASan). It
  includes the compressor's source to check the RFC 1951 length and
  distance tables for every value (258 must be code 285, which a lenient
  inflater wouldn't insist on) and the Huffman lengths: Fibonacci weights
  stay within 7 and 15 bits, codes complete and prefix-free.
- **`test_klog`**: wrap-around, marks, overwritten marks, and a writer
  thread racing 3,000 reads (no torn bytes but the newest).
- **`test_panic`**: digit packing against an independent decoder, the
  record read back field by field, log line-aligned and maximal (offered
  one more line, the builder still can't fit it; checked on the fuzzed
  reports too), edge cases (no log, an empty log, a mid-line log, a 3 KB
  random message, a message the caller cut, a log over 16 KiB), **250
  fuzzed reports under ASan/UBSan**; every URL inflated by
  **`tools/panic-decode.py`** back to the exact record; the text rendering
  parsed back (width size + 8, (size + 9) / 2 lines: the 4-module quiet
  zone) and decoded by CoreImage in colour and plain form.
- **Boot cases** (`tests/boot/cases.d/panic.sh`, sourced by
  `tests/boot/run.sh`): `panic-qr` (4 CPUs, deliberate
  panic), `panic-qr-fault` (a null read: fault registers in the code),
  `panic-qr-pauth` and `panic-qr-pauth-nofpac` (a forged kernel return
  address under pointer authentication, decision 008: the FPAC fault on
  `-cpu max` and the poisoned jump on `neoverse-v1` both end in a code with
  that fault's registers; the panic path itself runs with `pac-ret`),
  `panic-qr-locked` (the panicking CPU holds the console lock),
  `panic-qr-long` (a 1,500-byte message: 1,023 bytes in the code, flag 2),
  `panic-qr-plain` (no escapes, version cap 25), `panic-qr-off`
  (`c2o.panic_qr=0`: no code), `panic-qr-nested` (a fault inside the QR
  code). For each code, CoreImage reads it off the serial log and
  `panic_qr_check.py` compares the decoded report with the printed one:
  URL, message, build, CPU and thread, every register, and the log equal
  to the console output right before the panic. Without CoreImage (not
  macOS) the boot check reads the printed URL instead of the drawn code.
- **Mutation checks** (`tests/boot/panic_mutate.py`, on a scratch copy):
  59 mutants across the encoder (wrong RS generator or field polynomial,
  each penalty rule off by one, mask ties, format and version bits,
  alignment, block order, pad bytes, terminator, tables), the compressor,
  the payload, the log ring and the kernel glue (a lock in the panic path,
  no nested guard, no log mark, the options ignored, no fault frame, a cut
  message not flagged): **58 caught, 1 equivalent** (dropping
  `count[0] = 0` in `canonical()` shifts every code only by multiples of
  2^length, bits never written). The script stamps each mutated file 2 s
  ahead: make 3.81 on macOS keeps 1-second times and would otherwise test
  the previous binary.
