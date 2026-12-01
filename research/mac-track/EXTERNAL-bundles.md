# External notes: macOS bundle, plist, icns, DMG, PKG formats

Raw research notes for C2O's clean-room loader work. Every fact has a source URL and the read date (2026-12-01). Facts marked *unverified* were not confirmed in a fetched source; they come from memory or a search snippet and must be checked before code relies on them.

Legend: CONFIRMED = read in a fetched page or a parser source. SNIPPET = only in a search result summary. UNVERIFIED = not confirmed.

---

## 1. .app bundle layout

**Source:** Apple, Core Foundation "Bundle Types" (archive), https://developer.apple.com/library/archive/documentation/CoreFoundation/Conceptual/CFBundles/BundleTypes/BundleTypes.html (read 2026-12-01)

- CONFIRMED: macOS app layout is `MyApp.app/Contents/` with `Info.plist` (required), `MacOS/` (standalone executable, required), `Resources/` (images, nibs, strings, icons, `xx.lproj` dirs), `Frameworks/` (private, revision-locked frameworks), `PlugIns/` (loadable bundles, not standalone executables), `SharedSupport/` (non-critical resources).
- CONFIRMED: iOS uses a flat layout (executable and Info.plist at the top level). Not needed for C2O's macOS target but relevant if we ever read iOS bundles.
- CONFIRMED: On macOS, `Info.plist` must start with a capital I (case-sensitive lookup). `CFBundleExecutable` names the executable in `Contents/MacOS/`.
- CONFIRMED: Framework layout: `Foo.framework/Versions/A/Foo`, `Versions/A/Resources/Info.plist`, `Versions/A/Headers/` (optional), top-level symlinks `Foo -> Versions/Current/Foo` and `Resources -> Versions/Current/Resources`, and `Versions/Current -> A`. Multiple revisions can sit side by side under `Versions/`.
- Source for bundle-root rules: Apple TN2206 (code signing and bundle layout), https://developer.apple.com/library/archive/technotes/tn2206/_index.html (read 2026-12-01). CONFIRMED from that page: only code belongs in code locations (`Contents/MacOS`, `Contents/Frameworks`, `Contents/PlugIns`, `Contents/XPCServices`, `Contents/Helpers`); data goes in `Contents/Resources`; the top level of a bundle may hold only `Contents` (and `Versions` symlinks). Stray top-level files break the seal.
- CONFIRMED (TN2206): signature data lives in `Contents/_CodeSignature/`, and `codesign -dv` reports `Sealed Resources version=2`. The file name `CodeResources` is UNVERIFIED (from memory).
- UNVERIFIED: `embedded.provisionprofile` lives at `Contents/embedded.provisionprofile` on macOS. Not confirmed from a fetched page in this run. Its only role for us is that a profile may be present; C2O should not need it.

### Info.plist keys needed to launch

Apple's "Information Property List" page (https://developer.apple.com/documentation/bundleresources/information-property-list) returned only its title on fetch (read 2026-12-01). Key descriptions below are from general knowledge and must be verified against the live page before implementation:

- `CFBundleExecutable` - name of the file in `Contents/MacOS/`. UNVERIFIED description, high confidence on purpose.
- `CFBundleIdentifier` - reverse-DNS identifier. UNVERIFIED.
- `CFBundlePackageType` - four-char code; `APPL` for apps, `FMWK` for frameworks. UNVERIFIED.
- `LSMinimumSystemVersion` - minimum macOS version string. UNVERIFIED.
- `NSPrincipalClass` - principal class name, for AppKit apps `NSApplication`. UNVERIFIED.
- `NSMainNibFile` / `NSMainStoryboardFile` - launch-time UI file. UNVERIFIED; nibs and storyboards are a large surface, so C2O can defer them.
- `CFBundleIconFile` (legacy file name) and `CFBundleIconName` (asset catalog name, current). UNVERIFIED.
- `LSArchitecturePriority` - ordered arch preference for universal binaries. UNVERIFIED and may be legacy.

Practical note for C2O: the minimum needed to find and start a binary is `CFBundleExecutable` plus `Contents/MacOS/`. Everything else is metadata or UI.

### Load paths: @rpath, @executable_path, @loader_path

- CONFIRMED (TN2206 snippet and general Mach-O knowledge in the fetched summary): `@rpath` is replaced by each `LC_RPATH` entry in turn until a library is found. `@executable_path` is the directory of the main executable (`Contents/MacOS`). `@loader_path` is the directory of the image that has the load command.
- Typical app install name for an embedded framework: `@rpath/Foo.framework/Versions/A/Foo`, with run path `@executable_path/../Frameworks`. Source for the example: the same fetched summary, which is general knowledge, so treat the exact command lines as UNVERIFIED (`otool -l`, `install_name_tool -add_rpath` are standard tools).
- CONFIRMED (TN2206): Gatekeeper rejects apps linking a dylib via `@rpath` or an absolute path outside the app (macOS 10.10.4+). This is a signing/policy point, not a loader rule, and C2O does not need Gatekeeper compatibility.

**Source for load-path details:** TN2206 page, https://developer.apple.com/library/archive/technotes/tn2206/_index.html (read 2026-12-01). The page itself does not define the `@` tokens; the definitions above come from general Mach-O knowledge and are UNVERIFIED against a primary Apple source. Apple's dyld documentation would be the primary source. Not found in this run.

---

## 2. Property lists

### XML plist
- UNVERIFIED in this run: the XML DTD is `-//Apple//DTD PLIST 1.0//EN` at `http://www.apple.com/DTDs/PropertyList-1.0.dtd`. Known from memory.

### Binary plist "bplist00"

**Sources:**
- Search snippet pointing to Apple's open-source CoreFoundation `CFBinaryPList.c` (https://opensource.apple.com/source/CF/CF-368/Parsing.subproj/CFBinaryPList.c.auto.html). Used as a reference for the layout only. Do not copy code; write the parser from this description.
- https://keramics.github.io/plist.html (read 2026-12-01). CONFIRMED fields below.
- SNIPPET only: Rust `apple-plist` parser (https://docs.rs/crate/apple-plist/1.0.0/source/src/binary/parser.rs) and Go `go-plist` bplist parser (https://sources.debian.org/src/golang-github-dhowett-go-plist/0.0~git20160708.0.fec78c8-1/bplist.go) list the same trailer positions.

**Header**
- CONFIRMED: first 8 bytes are ASCII `bplist00`.

**Object markers** (high nibble; low nibble is a size/count parameter):
- `0x00` null; `0x08` false; `0x09` true
- `0x1#` integer (2^# bytes)
- `0x2#` real (2^# bytes)
- `0x33` date (8-byte real, seconds since 2001-01-01)
- `0x4#` data
- `0x5#` ASCII string
- `0x6#` UTF-16BE string
- `0x8#` UID
- `0xA#` array
- `0xC#` set
- `0xD#` dictionary
- CONFIRMED (keramics page). Note: that page labels the integer constant with a probable typo; the value 0x1# is what matters.

**Offset table**
- CONFIRMED: an array of object offsets, each `offset-size` bytes, measured from the start of the file. Located by the trailer.
- Container objects (array, set, dict) store object references of `ref-size` bytes, which are indexes into the offset table, not file positions.

**Trailer (32 bytes, last bytes of file)** - CONFIRMED by keramics and two search-snippet parsers:

| Offset in trailer | Size | Field |
|---|---|---|
| 0 | 5 | unused (zero) |
| 5 | 1 | unused (sort version, 0) |
| 6 | 1 | offset-table entry size in bytes |
| 7 | 1 | object-reference size in bytes |
| 8 | 8 | number of objects (big-endian) |
| 16 | 8 | top (root) object index |
| 24 | 8 | offset of the offset table, from file start |

- CONFIRMED: integers are big-endian.
- UNVERIFIED: whether the trailer's last 8 bytes are a separate field in some writers; the sources disagree on unused bytes. Check CFBinaryPList.c before finalizing the parser.

**Clean-room note:** Describe the parser in our own terms; do not copy CFBinaryPList.c. Apple's CF is open source under Apple's license, so reading it as a spec is fine, but C2O's code must be written independently.

---

## 3. .icns icon format

**Source:** https://en.wikipedia.org/wiki/Apple_Icon_Image_format (read 2026-12-01). The Wikipedia summary gives the table below. Confirm against Apple's own docs if they exist; none fetched in this run.

- CONFIRMED: File header is 8 bytes: magic `icns` (`69 63 6E 73`), then total file length, big-endian 32-bit.
- CONFIRMED: Elements follow: 4-byte type code, then 4-byte big-endian length that includes the 8-byte element header, then payload.
- CONFIRMED element types and sizes from the table:
  - `ic04` 16x16, ARGB / JPEG 2000 / PNG
  - `ic05` 32x32 (16@2x), ARGB / JPEG 2000 / PNG
  - `ic07` 128x128, JPEG 2000 / PNG
  - `ic08` 256x256, JPEG 2000 / PNG
  - `ic09` 512x512, JPEG 2000 / PNG
  - `ic10` 1024x1024, JPEG 2000 / PNG
  - `ic11` 32x32 (16@2x), JPEG 2000 / PNG
  - `ic12` 64x64 (32@2x), JPEG 2000 / PNG
  - `ic13` 256x256 (128@2x), JPEG 2000 / PNG
  - `ic14` 512x512 (256@2x), JPEG 2000 / PNG
- CONFIRMED: ARGB payloads (ic04, ic05) use per-channel run-length style compression; ic07-ic14 are PNG or JPEG 2000 directly.
- CONFIRMED: ARGB is supported on macOS 11+ according to the page; the table has no `ic06` entry. `ic06` (and older 1-bit/mask types) are UNVERIFIED.
- For C2O: PNG-only support covers ic07-ic14. Skipping JPEG 2000 is a reasonable first cut, but the element header rules are the same for all types.

---

## 4. .dmg (UDIF)

### Container and trailer

- CONFIRMED (Wikipedia Apple Disk Image page, https://en.wikipedia.org/wiki/Apple_Disk_Image, read 2026-12-01): the metadata sits at the end of the file in a 512-byte trailer with magic `koly`; all values are big-endian. The trailer is 512 bytes as of 2013 (version 4), and it holds data fork and resource fork offset/length, the XML plist offset and length, sector count, and checksums.
- CONFIRMED (newosxbook "Demystifying the DMG File Format", https://newosxbook.com/DMG.html, read 2026-12-01): koly field layout, derived from the struct listing in the article. Offsets (big-endian):

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | signature `koly` |
| 4 | 4 | version |
| 8 | 4 | header size (512) |
| 12 | 4 | flags |
| 16 | 8 | running data fork offset |
| 24 | 8 | data fork offset |
| 32 | 8 | data fork length |
| 40 | 8 | resource fork offset |
| 48 | 8 | resource fork length |
| 56 | 4 | segment number |
| 60 | 4 | segment count |
| 64 | 16 | segment ID (UUID) |
| 80 | 4 | data checksum type |
| 84 | 4 | data checksum size |
| 88 | 128 | data checksum |
| 216 | 8 | XML offset |
| 224 | 8 | XML length |
| 232 | 120 | reserved |
| 352 | 4 | master checksum type |
| 356 | 4 | master checksum size |
| 360 | 128 | master checksum |
| 488 | 4 | image variant |
| 492 | 8 | sector count |
| 500 | 12 | reserved |

  The offsets were computed from the struct, not stated by the article; verify against the struct listing before coding.

### XML plist and blkx

- CONFIRMED (Wikipedia): the XML plist contains a `resource-fork` dictionary with a `blkx` array. Each entry has a base64 `Data` field holding a `mish` block table, plus `Name` and `ID`. (Key names `resource-fork`, `blkx`, `Data`, `Name`, `ID` are from the page; the `Name`/`ID` detail is UNVERIFIED beyond that.)

### mish / BLKX table

- CONFIRMED (newosxbook): `mish` header fields: signature `mish`, version (4 bytes), sector number (8), sector count (8), data offset (8), buffers needed (4), block descriptors (4), reserved (24), then a checksum. The number of chunk entries and the entry array follow. Chunk entry size is 40 bytes per a parser source (SNIPPET, fstool / udif docs).
- CONFIRMED chunk type values:

| Type | Value |
|---|---|
| zero fill | 0x00000000 |
| raw (uncompressed) | 0x00000001 |
| ignore | 0x00000002 |
| comment | 0x7FFFFFFE |
| ADC | 0x80000004 |
| zlib (UDZO) | 0x80000005 |
| bzip2 (UDBZ) | 0x80000006 |
| terminator | 0xFFFFFFFF |

  Sources: newosxbook (above) for all of these, and two Rust parsers in search snippets (udif 0.3.4 `format.rs`, https://docs.rs/crate/udif/0.3.4/source/src/format.rs; dmgwiz 1.1.0 `lib.rs`) for zlib and bzip2 agreement.
- UNVERIFIED: LZFSE = 0x80000007 and LZMA = 0x80000008. These come from the brief, not from any fetched source. Newer udif or dmgwiz source files would confirm them; check before relying on them.
- The Wikipedia page names LZFSE (macOS 10.11+) and LMZA (macOS 10.15+) as UDIF-supported compressions but gives no values.
- Chunk payloads: each chunk carries its own compressed length and sector count; raw and zero-fill chunks need no decompression.

### Checksums

- CONFIRMED (newosxbook): data fork and master checksums use a type field, a size field, and a fixed array. The article does not name the algorithms for each type value. UNVERIFIED: CRC32 for type 2 and that the master checksum covers the whole file's data. Check a parser before implementing.

### Encrypted DMGs

- UNVERIFIED: encrypted UDIF (AES-128, `cdsa` / `CDSA` keyblob in the XML) is not covered by any fetched source. Treat as out of scope; C2O should detect and refuse.

### Filesystem inside the DMG

- **HFS+:** Apple TN1150, "HFS Plus Volume Format". Archived copy at https://developer.apple.com/library/archive/technotes/tn/tn1150.html (search snippet, read 2026-12-01). The direct URL in our first fetch returned 404 (https://developer.apple.com/library/archive/technotes/tn1150/_index.html). Scope per snippet: on-disk format only, no APIs. Covers volume header, B-trees, catalog, extents overflow, allocation and attributes files. The 2012 mailing-list post said Mark Day planned an update; none found in this run. Treat the archived version as the reference. A PDF copy exists at hwiegman.home.xs4all.nl (third-party host; use only if the archive is down).
- **APFS:** Apple File System Reference, PDF. Found in search at https://developer.apple.com:443/support/apple-file-system/Apple-File-System-Reference.pdf (snippet, read 2026-12-01). It is public. The revision and date are UNVERIFIED: the fetched PDF bytes were compressed and unreadable in this run, and third-party listings describe a 143-page 2018 edition. Confirm the cover date by opening the PDF. Apple's APFS docs were retired from the archive in favour of this PDF.
- The LZFSE compression used in some DMGs (below) is separate from APFS encryption and file-system details.

### LZFSE licence

- CONFIRMED (https://github.com/lzfse/lzfse, read 2026-12-01): BSD-3-Clause. Reference C implementation of LZFSE (an LZ-style scheme with FSE entropy coding). Usable in C2O under BSD-3 terms with the notice kept. An independent implementation is also possible; the format is described by the repository's own docs (not fetched in this run).

---

## 5. .pkg (XAR, flat, pbzx)

### XAR container

- CONFIRMED (https://github.com/mackyle/xar/wiki/xarformat, read 2026-12-01):
  - Header: magic `xar!` (32-bit big-endian); header size (16-bit, at least 28, includes magic); version (16-bit, currently 1, readers ignore); TOC compressed length and TOC uncompressed length (64-bit each); checksum algorithm (0 none, 1 SHA-1, 2 MD5, 3 named hash follows; if 3, header size is a multiple of 4, at least 32, name not empty or "none").
  - Compressed TOC follows the header and is exactly `toc_length_compressed` bytes. The digest covers the compressed TOC.
  - TOC is UTF-8 XML under `<xar><toc>` with a top-level `<checksum style size offset>`, then `<file id=...>` elements with `name type mode uid gid user group size`, and `<data>` with `offset size length extracted-checksum archived-checksum encoding`. Optional `<ea>` elements carry extended attributes.
  - Heap starts right after the compressed TOC; TOC offsets are relative to the heap start. `length` is stored bytes; `size` is extracted bytes. Extended attributes come before their file's data in a streaming layout.
- Note: the mackyle page is a wiki on the xar project and is the best public description; the Apple `xar` man page is a related source but was not fetched.

### Flat package structure

- UNVERIFIED in this run (general knowledge, to confirm on Apple's `pkgutil` documentation or the open-source `pkgutil`/`installer` docs): flat package (`.pkg` as XAR) contains `Distribution` (XML, optional, for multi-component installers), `PackageInfo` (XML: identifier, version, install-location, pre/post-install script references), `Bom` (binary file list and permissions), `Payload` (the compressed cpio archive), `Scripts` (preinstall, postinstall files).

### Payload: pbzx and cpio

- CONFIRMED (search snippets to pkg-extractor 0.1.1 `pbzx.rs` at https://docs.rs/crate/pkg-extractor/0.1.1/source/src/pbzx.rs and Mozilla `macpkg.py`, read 2026-12-01):
  - `pbzx` magic at the start of the stream. Used from OS X 10.10 onward for the Payload of flat packages.
  - After the magic: chunks. Each chunk has two big-endian 64-bit sizes: decompressed size and compressed size. If they are equal, the chunk is stored raw; otherwise it is LZMA/xz.
  - Concatenate the decompressed chunks to get a cpio archive; the reference invocation is `pbzx Foo.pkg | cpio -i`.
- CONFIRMED (snippet, gist sources): some chunks may be raw, so check each chunk's xz magic before decoding.
- UNVERIFIED: the `Payload` file is sometimes plain gzip or cpio without pbzx in older packages. The search found no gzip-specific source. Treat gzip as a fallback to verify before coding.
- cpio: the "odc" (POSIX.1 old-character cpio, magic `070707`) variant is what the snippets describe for Payload. The format itself is UNVERIFIED in this run; the POSIX `cpio` spec is the primary reference.

### Bom

- NOT FOUND in this run. No fetched source describes the Bom format. Known from general knowledge: a binary file-tree and permission table (BOM magic `BOMStore`). Mark UNVERIFIED; a primary source would be Apple's `mkbom` / `lsbom` tool docs or the open-source `bomutils` project. Search before implementing.

### Install scripts

- UNVERIFIED: `preinstall` and `postinstall` are plain executables in `Scripts` (or a `Scripts` payload), run as root by `installer`. Not fetched in this run.
- Recommendation for C2O (opinion, not sourced): do not run package scripts by default. They execute arbitrary code as root and are outside the bundle model. Surface them to the user, and only run them in an explicit mode.

---

## 6. Launch Services basics

- Apple's Launch Services concepts page (https://developer.apple.com/library/archive/documentation/Carbon/Conceptual/LaunchServicesConcepts/LSConcepts/LSConcepts.html) returned 404 on fetch (read 2026-12-01). Not confirmed.
- CONFIRMED (ss64 open command summary, https://ss64.com/mac/open.html, read 2026-12-01; a third-party reference, not Apple):
  - `open -a <app>` opens with the named app; `-b <bundle-id>` selects by bundle identifier.
  - `-n` starts a new instance even if one runs.
  - `--args` passes remaining arguments to the app's `main()` as `argv`; `open` does not interpret them.
  - With no `-a` or `-b`, `open` uses the LaunchServices default for the file type, same as double-click.
- UNVERIFIED: the old `-psn_<process serial number>` argument that LaunchServices passed to GUI apps (pre-10.x era). Not confirmed; check Apple docs or the `open` man page on the target macOS.
- UNVERIFIED: working directory of a launched app (believed to be `/` for GUI apps launched by LaunchServices). Not confirmed.
- UNVERIFIED: how LaunchServices picks the executable: believed to be `CFBundleExecutable` in `Contents/Info.plist`, relative to `Contents/MacOS`. Consistent with the Bundle Types page above (CONFIRMED that `CFBundleExecutable` names the executable).

---

## Gaps and next steps

1. Verify the Info.plist key descriptions on Apple's live docs (the page returned only its title).
2. Find a primary Apple or dyld source for `@rpath` / `@executable_path` / `@loader_path` definitions.
3. Confirm LZFSE (0x80000007) and LZMA (0x80000008) chunk type values in a parser source (udif or dmgwiz).
4. Confirm the APFS Reference PDF revision date by opening the PDF directly.
5. Research the Bom format (no source found).
6. Confirm gzip vs pbzx for Payload in newer packages.
7. Confirm Launch Services behaviour (`-psn`, working directory) against Apple's current docs.
8. Pre/postinstall script handling: decide policy; no source was consulted.

## Sources (read 2026-12-01)

- https://developer.apple.com/library/archive/documentation/CoreFoundation/Conceptual/CFBundles/BundleTypes/BundleTypes.html
- https://developer.apple.com/documentation/bundleresources/information-property-list (title only)
- https://developer.apple.com/library/archive/technotes/tn2206/_index.html
- https://developer.apple.com/library/archive/technotes/tn/tn1150.html (search snippet; direct tn1150/_index.html URL returned 404)
- https://developer.apple.com:443/support/apple-file-system/Apple-File-System-Reference.pdf (search snippet; fetch returned binary PDF bytes)
- https://opensource.apple.com/source/CF/CF-368/Parsing.subproj/CFBinaryPList.c.auto.html (search snippet, spec only)
- https://keramics.github.io/plist.html
- https://en.wikipedia.org/wiki/Apple_Icon_Image_format
- https://en.wikipedia.org/wiki/Apple_Disk_Image
- https://newosxbook.com/DMG.html
- https://docs.rs/crate/udif/0.3.4/source/src/format.rs (search snippet)
- https://github.com/mackyle/xar/wiki/xarformat
- https://docs.rs/crate/pkg-extractor/0.1.1/source/src/pbzx.rs (search snippet)
- https://github.com/lzfse/lzfse
- https://ss64.com/mac/open.html
- https://developer.apple.com/library/archive/documentation/Carbon/Conceptual/LaunchServicesConcepts/LSConcepts/LSConcepts.html (404)
