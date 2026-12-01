# File formats and packages

Research pass 2026-11-30. Not legal advice; check patent-pool terms before
shipping any encumbered codec.

## Formats, specs, decoder size
| Format | Spec | Size |
|---|---|---|
| PNG | W3C PNG / ISO 15948 https://www.w3.org/TR/png/ | small |
| JPEG baseline | ITU-T T.81 (patents expired) | medium |
| GIF, BMP | public | small |
| WebP | RFC 9649 | large (VP8) |
| HEIC / AVIF | HEIF + HEVC / AV1 | large |
| SVG | W3C SVG | large |
| WAV | RIFF | trivial |
| FLAC | RFC 9639 | small-medium |
| MP3 | public; patents expired (2017) | medium |
| Opus / Ogg | RFC 6716 (royalty-free) | large |
| AAC | Via LA pool | medium, licence blocks it |
| MP4 / MKV | ISO 14496-12 / RFC 9559 | medium (demux) |
| H.264, HEVC | pools (Via LA, Access Advance) | very large, licence |
| VP9, AV1 | royalty-free (contested by Sisvel) | very large |
| PDF | ISO 32000-2, free from PDF Association | large |
| DOCX/XLSX/PPTX | ECMA-376 (free) | large |
| ODF | ISO 26300 | large |
| ZIP / deflate | PKWARE APPNOTE, RFC 1951 | small |
| gzip, tar | RFC 1952, POSIX | small |
| xz | https://tukaani.org/xz/format.html | medium |
| zstd | RFC 8878 | medium-large |
| RAR | proprietary; UnRAR licence forbids reuse | do not ship |
| TTF / OTF | Microsoft OpenType spec | medium |
| WOFF2 | W3C (Brotli) | large |
| ISO 9660 | ECMA-119 | small |
| VHD / VHDX | Microsoft OSP, [MS-VHDX] | medium |
| DMG | no public spec | hard |

## Licensing
- Safe: PNG, JPEG, GIF, BMP, FLAC, MP3, Opus, deflate, zstd, xz, WebP, VP8.
- Behind a licence flag, off by default: H.264, HEVC, AAC.
- Never: RAR (https://spdx.org/licenses/UnRAR.html).

## Packages from other systems
| Format | Structure |
|---|---|
| .deb | ar: debian-binary, control.tar, data.tar |
| .rpm | lead, signature, header, cpio payload |
| .pkg (macOS) | XAR: Payload (cpio), Bom, PackageInfo |
| .dmg | disk image, reverse-engineered |
| .msi | MS-CFB + tables + CAB (see windows-layer) |
| .msix / .appx | ZIP (OPC) + AppxManifest.xml |
| .apk | ZIP + signing block |
| AppImage | runtime + squashfs (MIT spec) |
| Flatpak | OSTree / OCI |
Unpacking is easy; running the contents needs the matching personality.

## Design
1. Type registry: magic table (offset, bytes, mask), extension globs, parent
   types (png conforms to image conforms to data). Model: freedesktop
   shared-mime-info + Apple UTIs.
2. Sniff bytes, then extension, then "unknown".
3. Decoder plugins with `probe/open/read/close`; containers expose child
   streams (DOCX = ZIP of XML).
4. Containers separate from codecs.
5. Each decoder carries a licence flag so builds can omit encumbered ones.

## Priority 15
text/UTF-8, PNG, JPEG, GIF, BMP, ZIP, gzip+tar, WAV, FLAC, MP3, Ogg/Opus,
PDF, WebP, TTF/OTF, ISO 9660. Then zstd, xz, Markdown/RTF, OOXML/ODF text,
MP4/MKV demux, AV1/VP9.
