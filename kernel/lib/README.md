# kernel/lib/

Freestanding helper functions used by the kernel.

## Subfolders
- [crypto/](crypto/README.md): SHA-512 and Ed25519 signature checks (K7), not linked into the image until K7 part 2.

## Files
| File | What |
|---|---|
| [string.c](string.c) | `memset`, `memcpy`, `memmove`, `memcmp`, `strlen`, `strcmp`: the functions the compiler may emit calls to. Declared in `kernel.h`. Plain loops; the Makefile checks after linking that `string.o` does not call any of them (a loop turned into a call to itself would hang). |
| [qr.c](qr.c) | The panic QR code's encoder (`qr.h`): QR model 2, versions 1-40, ECC L and M, numeric, alphanumeric and byte segments, Reed-Solomon, all 8 masks scored with the four penalty rules. No heap, static buffers, deterministic. Host-tested against CoreImage (macOS) and Python's `qrcode`. |
| [deflate.c](deflate.c) | A zlib compressor (`deflate.h`, RFC 1950/1951): LZ77 with hash chains, one block, fixed or dynamic Huffman, whichever is shorter. No heap; input up to 20 KiB. Host-tested against Python's zlib. |
| [panic_payload.c](panic_payload.c) | The panic report as data (`panic_payload.h`): builds the TLV record, compresses it, turns the bytes into decimal digits (13 bits per 4 digits), fits the newest log lines to the version cap, encodes the symbol and draws it as text. Pure, so host-tested; the format is in [docs/modules/panic.md](../../docs/modules/panic.md). |
