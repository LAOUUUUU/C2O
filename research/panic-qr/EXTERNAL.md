# External research: Panic QR code (clean-room, prose only)
**Date:** 2026-12-01

Sources read: prose only, no code. (Two mailing-list pages hold patches; only their cover/commit prose was read, and no diff or code is quoted here.)

## 1. Linux drm_panic QR code

- Feature: optional QR panic screen, merged for Linux 6.12, Rust-only, build-time option (`DRM_PANIC_SCREEN_QR_CODE`, depends on `DRM_PANIC` and `RUST`; name seen in patch text, not in a prose page I could open). Cover letter (posted 2024-08-12) says the kmsg data is "embedded in a QR code" so you "can copy/paste the debug data to a bug report". (https://lkml.iu.edu/hypermail/linux/kernel/2408.1/04241.html)
- Series page: LWN posting of the 4-patch v2 series, dated Tue 2024-07-09; the encoder runs in a panic handler, so it cannot allocate or take locks; Rust was partly chosen to learn it. (https://lwn.net/Articles/981299/)
- Payload, two modes (from search snippets of the patch and Kconfig text; the Tom's Hardware page I opened was truncated before this): with no base URL, the kmsg text goes in the code as binary, capped at about 2953 bytes; with a base URL set, the kmsg is zlib-compressed, encoded as a numeric segment, and appended as a URL parameter. (https://www.tomshardware.com/software/linux/linux-kernel-612-sees-optional-qr-code-during-kernel-panics , truncated; treat as partly verified.)
- Config names seen only in snippets: `DRM_PANIC_SCREEN_QR_CODE_URL` (base URL), `DRM_PANIC_SCREEN_QR_VERSION` (caps the QR version, default 40). The Phoronix article could not be opened (HTTP 403).
- Numeric mode, from the December 2024 patch commit prose ("Better binary encoding in QR code", archive path 2412.0): the then-current scheme "converts 13 bits of input into 4 decimal digits" packed with QR numeric encoding; the proposal converts 56 bits into 17 decimal digits (about 3.29 bits per digit vs 3.25 before). The prose says only that "the ratio is a bit better"; no percentage. The URL parameter changes from `zl=` to `z=`. (https://lkml.iu.edu/hypermail/linux/kernel/2412.0/06752.html)
- Correction to the working belief: standard QR numeric mode groups digits as 3 digits -> 10 bits, 2 -> 7 bits, 1 -> 4 bits (https://www.thonky.com/qr-code-tutorial/numeric-mode-encoding). Your belief that numeric mode is used for density is confirmed, but the kernel's groupings are 13 bits -> 4 digits and then 56 -> 17, not 10 -> 3.
- Decoder page (Fedora proposal, last updated 2026-03-25): a distro-hosted web page opens on scan; the text says "compressed panic data (URL with query parameters)" and, elsewhere, "The trace is encoded in the URL hash"; the JS "decompresses trace data"; "No information leaves the user mobile device" and the trace "sits in the URL fragment, so the server never receives it". Fragment is the intent; the query-string wording is inconsistent. (https://fedoraproject.org/wiki/Changes/DrmPanicFrontend)
- Earlier Fedora proposal (last updated 2025-06-01): needs kernel v6.11+ plus a patch "that will land in v6.12"; calls the QR screen a proof of concept; states no size limit. (https://fedoraproject.org/wiki/Changes/EnableDrmPanic)
- Trade-off raised in the discussion: a QR can point to a malicious link that mimics a panic screen (from search summary of Tom's/Phoronix comments; not verified in full).
- Not found in prose: ECC level choice, and how much of a long log fits beyond the byte cap. The 2953 vs 2956 byte figures differ between sources.

## 2. Windows blue screen QR code
- Microsoft's current bug-check doc shows a screenshot of a Windows 10 bug-check screen with a QR code but says nothing about its payload. (https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-checks--blue-screens- , updated 2025-07-23)
- The 2016 launch article (Windows 10 Insider build) says the QR code and link "take users to a webpage that discusses generic fixes for errors that might cause a crash": a static help link, not crash data. Dated 2016-04-12. (https://www.infoworld.com/article/2249792/microsofts-blue-screen-of-death-is-getting-more-descriptive-with-qr-codes-2.html)
- Conclusion: the sources read describe a static help link; none says modern Windows encodes crash data.

## 3. Other OS or firmware with crash data in a QR
- Linux: the DRM panic QR above (6.12+, optional, build flag).
- Android and ChromeOS: no QR-on-crash feature found. ChromeOS docs point to crash IDs at chrome://crashes and say reports are sent only when the diagnostic-data setting is on. (https://www.chromium.org/chromium-os/developer-library/guides/bugs/reporting-bugs/ , undated)
- Game consoles: a vendor article (Helpshift, updated 2026-11-19) says console studios put QR codes on error screens that open a phone support flow; it names no studio with an error-screen QR. Player-facing QR is a support link, not crash data. (https://www.helpshift.com/?p=28182)
- Embedded and firmware: not searched.

## 4. DecompressionStream (browser)
- Formats (MDN): "gzip" (RFC 1952), "deflate" = zlib format with header and Adler-32 checksum (RFC 1950), "deflate-raw" = raw DEFLATE without header or checksum (RFC 1951). Only documented error: TypeError for an unsupported format. Baseline "Widely available" since May 2023. (https://developer.mozilla.org/en-US/docs/Web/API/DecompressionStream/DecompressionStream)
- Support (caniuse, MDN data; ranges run to current versions, snapshot undated):
  - "deflate": Chrome 80, Edge 80, Firefox 113, Safari 16.4, iOS Safari 16.4. (https://caniuse.com/mdn-api_decompressionstream_decompressionstream_deflate)
  - "deflate-raw": Chrome 103, Edge 103, Firefox 113, Safari 16.4, iOS Safari 16.4. (https://caniuse.com/mdn-api_decompressionstream_decompressionstream_deflate-raw)
  - web.dev (undated) lists Chrome 80, Edge 80, Firefox 113, Safari 16.4 for the API overall. (https://web.dev/blog/compressionstreams)
- Trailing bytes: an error. Spec: deflate "It is an error if there is additional input data after the ADLER32 checksum"; deflate-raw "after the final block"; gzip "after the end of the member". Reaching the end of input with unconsumed chunk data throws TypeError; corrupt input also throws TypeError. (https://compression.spec.whatwg.org/ , living standard, undated)
- Unverified: how Chrome, Firefox and Safari behave in practice on trailing bytes (I read the spec only; no implementation test).

## 5. RFC 9285 (Base45)
- Published August 2022, Informational. (https://www.rfc-editor.org/rfc/rfc9285)
- Alphabet, values 0-44: 0-9 -> "0"-"9", 10-35 -> "A"-"Z", 36-44 -> space, $, %, *, +, -, ., /, :. (https://www.rfc-editor.org/rfc/rfc9285, section 4.2)
- 2 bytes [a, b]: n = a*256 + b; n = c + d*45 + e*45*45; output c, d, e (least significant first). 3 characters per 2 bytes. A trailing single byte becomes 2 characters (a = c + 45*d). (https://www.rfc-editor.org/rfc/rfc9285)
- URL: the RFC says the output "might include non-URL-safe characters"; for a URL, use percent-encoding. Base45 is not URL-safe as-is (space, %, +, etc.). (https://www.rfc-editor.org/rfc/rfc9285)
- QR: the RFC says binary data in QR codes should use Alphanumeric mode, the same 45-character set. (https://www.rfc-editor.org/rfc/rfc9285)

## Unverified
- Exact kernel config names and the default version cap: seen only in search snippets; no prose page I could open confirms them.
- 2953 vs 2956 byte limit: sources differ.
- The "about 2.5% capacity waste" figure from an early search summary: not found in the prose I read; discard.
- Current (2026) Windows QR payload: not confirmed.
- Trailing-byte behavior in shipping browsers: spec only.
- Embedded or firmware QR crash encoders: not searched.

## Sources
- https://lkml.iu.edu/hypermail/linux/kernel/2408.1/04241.html: kernel QR cover letter, posted 2024-08-12.
- https://lwn.net/Articles/981299/: LWN posting of the v2 series, dated 2024-07-09.
- https://lkml.iu.edu/hypermail/linux/kernel/2412.0/06752.html: "Better binary encoding" commit prose, December 2024.
- https://www.tomshardware.com/software/linux/linux-kernel-612-sees-optional-qr-code-during-kernel-panics: 6.12 QR news, body truncated.
- https://fedoraproject.org/wiki/Changes/DrmPanicFrontend: Fedora decoder proposal, last updated 2026-03-25.
- https://fedoraproject.org/wiki/Changes/EnableDrmPanic: earlier Fedora proposal, last updated 2025-06-01.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-checks--blue-screens-: Microsoft bug-check doc, updated 2025-07-23.
- https://www.infoworld.com/article/2249792/microsofts-blue-screen-of-death-is-getting-more-descriptive-with-qr-codes-2.html: Windows 10 Insider QR link, 2016-04-12.
- https://www.thonky.com/qr-code-tutorial/numeric-mode-encoding: QR numeric grouping, undated.
- https://www.chromium.org/chromium-os/developer-library/guides/bugs/reporting-bugs/: ChromeOS crash reporting, undated.
- https://www.helpshift.com/?p=28182: console QR support vendor article, updated 2026-11-19.
- https://developer.mozilla.org/en-US/docs/Web/API/DecompressionStream/DecompressionStream: MDN constructor page.
- https://caniuse.com/mdn-api_decompressionstream_decompressionstream_deflate: caniuse "deflate", undated snapshot.
- https://caniuse.com/mdn-api_decompressionstream_decompressionstream_deflate-raw: caniuse "deflate-raw", undated snapshot.
- https://web.dev/blog/compressionstreams: web.dev overview, undated.
- https://compression.spec.whatwg.org/: WHATWG Compression Standard, living.
- https://www.rfc-editor.org/rfc/rfc9285: RFC 9285, August 2022.
