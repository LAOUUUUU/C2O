# CAB, MSZIP, LZX, Quantum, Inno Setup, NSIS, MSIX: raw research notes

Read 2026-12-01 by a Haiku research agent.

Scope: web research only. No Wine, ReactOS, libmspack, 7-Zip or innoextract source was opened. Where a fact could only come from a search snippet, or from a page I could not open, it is marked UNVERIFIED. Every fact below cites the URL I actually fetched, unless marked otherwise.

## 1. MS-CAB (cabinet container)

- **Latest MS-CAB revision/date: UNVERIFIED.** `learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cab/` and `learn.microsoft.com/openspecs/windows_protocols/ms-cab/` both returned 404 in my fetches. Search found no MS-CAB openspecs page. The only Microsoft cabinet format text I could read is the archived Cabinet SDK page below.
- **Primary Microsoft text read:** `https://learn.microsoft.com/en-us/previous-versions/bb417343(v=msdn.10)` (archived; "Copyright 1997 Microsoft Corporation" on the MSZIP section). It holds these sections: Cabarc, Cabinet Format (CFHEADER/CFFOLDER/CFFILE/CFDATA/checksum), FCI/FDI, LZX Format, MakeCAB, MSZip. It has no Quantum section.
- **CFHEADER** (from the Cabinet Format section; all multi-byte fields little-endian):
  - `signature[4]` = `'M','S','C','F'`.
  - `reserved1` (u4), `cbCabinet` (u4, total file size), `reserved2` (u4), `coffFiles` (u4, absolute offset of first CFFILE), `reserved3` (u4). Reserved fields are set to zero.
  - `versionMinor`, `versionMajor` (u1 each). The page says "Currently, versionMajor = 1 and versionMinor = 3". Search snippets give the PRONOM signature `4D534346 20 0301`; I did not open PRONOM (`https://pronom.nationalarchives.gov.uk/x-fmt/414`).
  - `cFolders` (u2), `cFiles` (u2), `flags` (u2), `setID` (u2, random value linking a cabinet set), `iCabinet` (u2, first cabinet is 0).
  - Optional, present only if `cfhdrRESERVE_PRESENT` is set: `cbCFHeader` (u2, range 0 to 60000), `cbCFFolder` (u1, 0 to 255), `cbCFData` (u1, 0 to 255).
  - Optional `abReserve[]`, then NUL-terminated ASCII `szCabinetPrev`, `szDiskPrev`, `szCabinetNext`, `szDiskNext` (names up to 255 bytes).
  - Flags: `cfhdrPREV_CABINET 0x0001` (szCabinetPrev and szDiskPrev present), `cfhdrNEXT_CABINET 0x0002` (szCabinetNext and szDiskNext present), `cfhdrRESERVE_PRESENT 0x0004`. Other bits reserved.
  - **Gotcha:** the page is inconsistent about whether `cbCFData` is present when RESERVE_PRESENT is set. The sensible reading is that it is present when the flag is set. Test against real files.
- **CFFOLDER:** `coffCabStart` (u4, absolute offset of first CFDATA), `cCFData` (u2), `typeCompress` (u2), then optional `abReserve[cbCFFolder]`. Entries are contiguous right after CFHEADER.
- **typeCompress values:**
  - NONE = `0x0000` and MSZIP = `0x0001`: confirmed in Microsoft's FCIAddFile page, `https://learn.microsoft.com/en-us/windows/win32/api/fci/nf-fci-fciaddfile` (ms.date 2018-12-05, updated 2024-02-22). It lists `tcompTYPE_NONE 0x0000` and `tcompTYPE_MSZIP 0x0001`.
  - LZX: Microsoft's documented route is the macro `TCOMPfromLZXWindow(w)`, "converts window size into an LXZTCOMP value for FCIAddFile", with "Possible value range is 15-21". Source: `https://learn.microsoft.com/en-us/windows/win32/api/fdi_fci_types/nf-fdi_fci_types-tcompfromlzxwindow` (ms.date 2018-12-05, updated 2025-08-27). The macro body is not shown on that page.
  - **UNVERIFIED:** the numeric LZX value and the bit layout of the window field inside typeCompress. A search snippet pointed at a Wine header and an omnizip.org page with a different layout; I did not open either, so I have not used them. Check Microsoft's `fci.h`/`fdi_fci_types.h` definitions or a real CAB header before coding it.
  - **UNVERIFIED:** the numeric Quantum value. It is not in any Microsoft page I opened.
- **CFFILE:** `cbFile` (u4, uncompressed size), `uoffFolderStart` (u4, uncompressed offset within the folder), `iFolder` (u2), `date` (u2), `time` (u2), `attribs` (u2), `szName[]` (NUL-terminated).
  - Special `iFolder` values: `ifoldCONTINUED_FROM_PREV 0xFFFD` (folder index is zero, continue from the cabinet named by szCabinetPrev), `ifoldCONTINUED_TO_NEXT 0xFFFE` (folder index is cFolders-1, continue into szCabinetNext), `ifoldCONTINUED_PREV_AND_NEXT 0xFFFF` (both).
  - Date: `((year-1980) << 9) + (month << 5) + day`. Time: `(hour << 11) + (minute << 5) + (seconds/2)`. The page says the actual definition is application-defined.
  - Attribs: `_A_RDONLY 0x01`, `_A_HIDDEN 0x02`, `_A_SYSTEM 0x04`, `_A_ARCH 0x20`, `_A_EXEC 0x40` (run after extraction), `_A_NAME_IS_UTF 0x80` (szName is UTF). Other bits reserved. Without the UTF bit, the name is locale-interpreted.
  - `szName` "may include path separator characters". The FCIAddFile page confirms `_A_EXEC` is set when fExecute is TRUE.
- **CFDATA:** `csum` (u4), `cbData` (u2, compressed bytes), `cbUncomp` (u2, uncompressed bytes), optional `abReserve[cbCFData]`, then `ab[cbData]`.
  - csum "may be set to zero if the checksum is not supplied". Extractors "do not compute or verify the checksum if the field is set to zero".
  - Split blocks: when cbUncomp is zero, cbData is only the number of bytes that fit in this cabinet. The continuation cabinet carries the rest.
- **Checksum (CSUMCompute):** the page gives the reference C code. It XORs the data into a 32-bit accumulator in little-endian 32-bit words, then XORs in the remaining 1 to 3 bytes (also little-endian, low byte first). A seed is passed in. For a non-split CFDATA the page's procedure is: (a) `partial = CSUMCompute(ab, cbData, 0)`; (b) `csum = CSUMCompute(&cbData, 4, partial)`, where the 4 bytes are cbData followed by cbUncomp; (c) store csum in the field. Split blocks follow the same pattern with the partial lengths.
- **Microsoft MSI cabinet page** (`https://learn.microsoft.com/en-us/windows/win32/msi/cabinet-files`, ms.date 2018-05-31, updated 2025-04-15): a cabinet can be inside or outside the .msi. Files are extracted in the order they are stored. At most 15 files span into a next cabinet. Windows Installer 5.0+ saves embedded cabinets before caching the package.

## 2. MSZIP

- **MS-MCI** (`https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-mci/3048c471-f739-4d30-bcb3-a962cfe84a69`, metadata updated 2025-03-18; Wikipedia gives MS-MCI as dated 13 Oct 2020, `https://en.wikipedia.org/wiki/Cabinet_(file_format)`):
  - "Each MSZIP block MUST consist of a 2-byte MSZIP signature and one or more RFC 1951 blocks."
  - Signature bytes are `0x43` then `0x4B`, i.e. "CK".
  - "Each MSZIP block is the result of a single deflate compression operation, as defined in RFC1951." The last RFC 1951 block must be marked as the end of the stream.
  - "Decoding trees MUST be discarded after each RFC 1951 block, but the history buffer MUST be maintained."
  - "Each MSZIP block MUST represent no more than 32 KB of uncompressed data."
  - "The maximum compressed size of each MSZIP block is 32 KB + 12 bytes."
- **Legacy MSZIP section** (same archived page as above, the "Microsoft MSZIP Data Compression Format" section): it gives the same facts plus:
  - "Each data block represents 32k uncompressed, except that the last block in a folder may be smaller."
  - "Whenever a cabinet folder boundary is reached, the compression history is discarded, so that decoding any folder does not require any prior data."
  - Stored sub-blocks: "The Microsoft MSZIP compressor will emit 'stored' sub-blocks with a length of exactly 32k, while some implementations do not exceed 32k-1."
- **Dictionary across blocks:** yes. The history carries over between CFDATA blocks within one folder and is reset at folder boundaries. Trees are not carried over.
- **Deflate reference:** RFC 1951 (cited by both pages).

## 3. LZX (as used in CAB)

- **Public Microsoft specs:**
  - Legacy LZX section in the archived Cabinet SDK page (above). It is titled "LZX Data Compression Format" with a "LZX Compressed Data Format" subsection. It is the only Microsoft text that describes LZX for CAB that I could read.
  - MS-PATCH, "LZX DELTA Compression and Decompression". Intro (`https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-patch/2e1d3cb8-9cfb-4e50-995a-dfd00ab30ca7`, metadata updated 2024-04-16): "LZX DELTA Compression and Decompression enables one set of data to be compressed within the context of a reference set of data..." It says sections 1.7 and 2 are normative.
  - MS-PATCH "Relationship to Protocols" (`https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-patch/1eee1ae1-c6d5-4ded-b713-073d7a26fa17`, updated 2025-08-19): "LZXD (D for Delta) is an LZX variant that is modified to facilitate efficient delta compression. LZX is a compressor that is based on the Lempel-Ziv 1977 (LZ77) sliding window data compression algorithm ... that uses static Huffman encoding and a sliding window of selectable size."
  - So MS-PATCH describes LZXD as a variant of LZX. It does not describe the CAB LZX bitstream itself. The MS-PATCH .docx (`msopenspecs.microsoft.com`) failed with a TLS error, so I did not read its bitstream sections. **UNVERIFIED:** whether MS-PATCH's LZXD is bit-identical to CAB's LZX. Test against real CABs.
- **Window size:** "The window size must be a power of 2, from 2^15 to 2^21. The window size is not stored in the compressed data stream, and must instead be passed to the decoder before decoding begins." Source: legacy LZX section. MakeCAB: "CompressionMemory=15 | 16 | ... | 21", default 18 (2^18 = 256 KB). Source: same archived page.
- **Block header:** each block begins with a 3-bit block type.
  - 1 = verbatim, 2 = aligned offset, 3 = uncompressed. 0 and 4-7 are undefined.
- **Stream header / E8 preprocessing:** a single 0 bit means no preprocessing. A 1 bit is followed by a 32-bit "file translation size" (most significant 16 bits, then least significant 16 bits).
  - Preprocessing translates x86 CALL instructions (opcode `E8`) from relative to absolute offsets. The exact conversion function is only in a diagram, which I could not read.
  - The page says translation is disabled after the 32768th input frame in a folder, and no translation is done on the last 6 bytes of an input block.
- **CAB frame and reset behaviour:**
  - "Each CFDATA block must represent 32768 uncompressed bytes, with the exception of the last CFDATA block in a folder."
  - "The LZX block size is independent of the CFDATA block size; an LZX block can represent 200,000 uncompressed bytes."
  - After each 32768th uncompressed byte, "the output bit buffer is byte aligned on a 16-bit boundary by outputting 0-15 zero bits."
  - The compressor "may not emit any matches that span a 32768-byte boundary."
  - Folder boundaries: MakeCAB describes a folder as "a decompression boundary". I did not confirm exactly what state is reset at a folder boundary for LZX. **UNVERIFIED:** whether the LZX dictionary, Huffman trees and R0/R1/R2 are all reset per folder. Verify before coding.
- **Position slots and match coding:**
  - Slots 0 to 2 are repeated offsets R0, R1, R2.
  - Slot table (partial, from the archived page): slot 4 has base 4 and 1 extra bit; slot 32 has base 65536 and 15 extra bits; slot 49 has base 1966080 and 17 extra bits, covering offsets up to 2097151. Slots 36 to 49 have 17 extra bits.
  - Aligned offsets: "the lower 3 bits of the position footer are the aligned offset bits". Offsets with formatted_offset <= 15 have no aligned bits. The decoder reads aligned bits only if extra > 3, and verbatim bits otherwise.
  - Match length header is 0 to 7. For longer matches, length_footer = match_length - 9.
  - Gotcha: the pseudocode in the legacy page renders an arrow as "?" (e.g. "curpos ? curpos + match_length"). Read it as an assignment.
- **Errata:** I did not find a published errata list for either the legacy LZX text or MS-PATCH. **UNVERIFIED:** whether any errata exist. The rendering problem above is a page-format artifact, not a known erratum.
- **Scope note:** Microsoft's MakeCAB text says: "The cabinet file format is capable of supporting multiple forms of compression. At this time, MSZIP and LZX are the compression formats supported by Microsoft." Source: legacy Cabinet SDK page (MakeCAB section). Also: "MSZIP is the default compression type supported by Microsoft."

## 4. Quantum

- **No Microsoft spec found.** The archived Cabinet SDK library (`https://learn.microsoft.com/en-us/previous-versions/bb417343(v=msdn.10)`) lists six documents: Cabarc, Cabinet Format, FCI/FDI, LZX Format, MakeCAB, MSZip. None is Quantum. The FCIAddFile page documents only NONE and MSZIP (plus LZX via macro). Microsoft's own statement is that MSZIP and LZX are the supported CAB formats (quoted in section 3).
- **Third-party references (read, but second-hand):** Wikipedia (`https://en.wikipedia.org/wiki/Cabinet_(file_format)`) says Quantum was "licensed from David Stafford" and "not available in all versions of makecab.exe/diamond.exe". Wikipedia cites Matthew Russotto's "Quantum compression format" page (archived 2021), which I did not open.
- **Real-world use:** UNVERIFIED. I found no source with frequency data for Quantum in MSI or other installers. Treat "rare" as a working assumption, not a finding. Sample data would have to come from your own corpus.
- **Implication:** a Quantum decoder would be built from third-party descriptions, not a Microsoft spec. That is a clean-room risk. Consider deferring Quantum until a real sample requires it.

## 5. Inno Setup

- **Official documentation:**
  - The Inno Setup help does not document the internal installer format. `https://jrsoftware.org/ishelp/index.php?topic=setup_introduction` is a frameset, and the topic it loads (`https://jrsoftware.org/ishelp/topic_whatisinnosetup.htm`) says nothing about the internal format or about decompilers.
  - Disk spanning (`https://jrsoftware.org/ishelp/topic_setup_diskspanning.htm`): "the compiler will split it into multiple Setup-*.bin files". "Each generated slice contains a number in its name which indicates the disk onto which it should be copied." "The generated Setup.exe always goes on disk 1 along with the Setup-1*.bin file." Slice sizes come from DiskSliceSize and SlicesPerDisk. "The installation will still function correctly if all the Setup-*.bin files are placed on the same disk." DiskSpanning must be yes if the compressed size exceeds 4,200,000,000 bytes.
  - **UNVERIFIED:** the name `setup-0.bin` and the single-EXE layout (appended data plus an internal pointer). The official slice page mentions only Setup.exe and Setup-N.bin files. I did not open any reverse-engineering source for these details.
  - Compression directive (`https://jrsoftware.org/ishelp/topic_setup_compression.htm`): allowed values "zip", "zip/1" to "zip/9", "bzip", "bzip/1" to "bzip/9", "lzma" (fast, normal, max, ultra, ultra64), "lzma2" (fast, normal, max, ultra, ultra64) and "none". Default "lzma2/max". The page says nothing about setup-0.bin or slices.
- **Version history (official "what's new" pages):**
  - 6.3 (`https://jrsoftware.org/files/is6.3-whatsnew.htm`, newest entry 6.3.3, 2024-07-12): "Setup now officially supports the installation of x64 apps on Arm64 Windows 11 systems". New `x64compatible`/`IsX64Compatible` and `arm32compatible`. "all of the above remains unsupported on Arm64 Windows 10."
  - 6.5 (`https://jrsoftware.org/files/is6.5-whatsnew.htm`, 6.5.0 2025-08-12 through 6.5.4 2025-09-24): raised LZMANumBlockThreads max from 32 to 256 (6.5.0). Added RAR5 extraction (6.5.2). "The size limit of 2 GB for a single Setup.exe and for disk slices has been removed" (listed under 6.5.x). No ARM64 mention.
  - 7.0.0-beta (`https://jrsoftware.org/files/is7-whatsnew.htm`, dated 2026-05-18): "On Arm64-based Windows 11, they use an ARM64EC binary (islzma-Arm64EC.dll) for native performance." 64-bit installers allow LZMA/LZMA2 dictionaries up to 3.8 GB instead of 1 GB. LZMAUseSeparateProcess is ignored by 64-bit compilers. Breaking changes: EnableFsRedirection removed; `#` lines in .isl files abort compilation; AppVerName default changed; TimeStampsInUTC default changed.
  - 7.0.2 (2026-07-13): compile fails on invalid code-page bytes in .iss/.isl.
  - 7.1.0 (2026-08-12): added `--no-compression` (`-nc`). Compiler warnings to stderr.
  - 7.1.1 (2026-10-28): fixed LZMA2 installers with dictionary above 3 GB failing with a "corrupted" error. Reverted Sign Tool path change.
  - **Note:** the is7 page lists 7.0.1-beta on 2026-05-26 with no matching mention, so there may be unlisted items there.
- **Latest release:** `https://jrsoftware.org/isdl.php` says the latest stable is Inno Setup 7.1.1 (2026-10-28), 64-bit recommended, and a 32-bit edition exists. It also lists 7.2.0-preview-1 dated 2026-11-23, marked not for production. The page does not mention ARM64 builds of the compiler or Setup. `https://jrsoftware.org/isinfo.php` also lists 7.1.1 (2026-10-28) but oddly shows "6.7.4" with the same date. **UNVERIFIED:** that 6.7.4 entry. Recheck the page before citing a version list.
- **ARM64 status:** Inno 6.3 added x64 installer support on Arm64 Windows 11 via emulation. Inno 7.0.0-beta uses an ARM64EC `islzma` DLL on Arm64 Windows 11. **UNVERIFIED:** whether the Setup stub itself ships as native ARM64.
- **Licence:** `https://jrsoftware.org/isinfo.php` (fetched): "Inno Setup is copyrighted software. There are some restrictions on distribution and use; see the LICENSE.TXT file for details." "All commercial users of Inno Setup are requested to purchase a commercial license." It says full source is on GitHub. It does not say the product is free. **Gotcha:** this is not a plain permissive licence. Read LICENSE.TXT before reuse. The GitHub copy I tried (`https://github.com/jrsoftware/issrc/blob/main/LICENSE.TXT`) returned 404, so I have not read the text.
- **Third-party parser (innoextract), docs only:**
  - `https://constexpr.org/innoextract/` (no page date; latest release 1.9, announced 2020-08-09): "innoextract currently supports installers created by Inno Setup 1.2.10 to 6.2.2." It also says "innoextract cannot guarantee good forward compatibility as the Inno Setup data format changes frequently." License: zlib/libpng. Build deps: boost iostreams with zlib and bzip2; liblzma for newer installers.
  - Consequence: innoextract's documented range stops at 6.2.2. It does not cover 6.3 to 7.1.1, which the official notes show changed the runtime. Do not assume it works on current installers without testing.
  - The Debian copy of its README (`https://sources.debian.org/src/innoextract/1.9-2/README.md`) returned 404 on my fetch.

## 6. NSIS

- **Official docs read:**
  - `https://nsis.sourceforge.io/Features` (last edited 2022-07-30): "You can choose between three different integrated compression methods (ZLib, BZip2, LZMA)." "a full-featured NSIS installer has an overhead of only 34 KB." Compression can apply to files "individually or together". Installer self-verification uses CRC32.
  - `https://nsis.sourceforge.io/Reference/SetCompressor` (last edited 2013-06-03): "This command sets the compression algorithm used to compress files/data in the installer." Values zlib, bzip2, lzma. Default "ZLIB". `/SOLID`: "all of the installer data is compressed in one block." `/FINAL` makes later SetCompressor calls ignored.
  - **Solid vs non-solid:** defined by SetCompressor /SOLID. The page does not define non-solid precisely, so treat the non-solid behaviour as a reading of the page, not a quote.
- **Installer layout (stub + firstheader + data):** UNVERIFIED. The official pages I read do not describe the on-disk layout. Do not state it from memory. The NSIS source is out of scope.
- **Licence:** `https://nsis.sourceforge.io/License` (fetched; copyright "1999-2026 Contributors"; page last edited 2013-03-22): the main NSIS source, plug-ins, documentation and graphics are under the zlib/libpng license. The zlib module uses zlib/libpng. The bzip2 module uses the bzip2 licence. The LZMA module uses the Common Public License 1.0. The LZMA module licence is the one to watch if you ship it.
- **Versions (`https://nsis.sourceforge.io/Docs/AppendixF.html`):**
  - 3.11: "Released on March 8th, 2025".
  - 3.12: "Released on April 19th, 2026". Build System item: "Preliminary ARM64 support in makensis.nsi". That is the compiler build side, not a confirmed native ARM64 installer stub.
  - 3.13: "Released on September 27th, 2026". No ARM64, compression, or format items in my read.
  - 3.14: release date is a placeholder on the page.
- **ARM64 status:** the only ARM64 entry I found is the 3.12 "preliminary" build-system item. A SourceForge feature request (#579) said the ARM64 assembly was not written as of April 2025. That is a search snippet only, so **UNVERIFIED**. Plan on x86/x64 NSIS stubs needing emulation on ARM64 Windows.
- **Changelog pages:** `https://nsis.sourceforge.io/rn/v3.11` redirected to a SourceForge page that I did not open. Use AppendixF instead.

## 7. Practical question: run the installer, or write unpackers?

- For C2O, "run the installer under a Windows-compatible layer" is not an option that C2O owns. C2O is its own OS. The Windows-compatible route would need a Windows-compatibility layer on C2O, which is a separate project.
- What I can confirm: Inno 6.3+ runs x64 apps on Arm64 Windows 11 through emulation, but says Arm64 Windows 10 is unsupported. Inno 7.0.0-beta uses an ARM64EC `islzma` DLL on Arm64 Windows 11. NSIS has only a "preliminary" ARM64 build-system entry in 3.12.
- Unpacking the container is probably simpler than running it. For Inno, the official docs do not describe the format at all, so any unpacker is reverse-engineered. The fact that innoextract's docs stop at 6.2.2 suggests an unpacker must be maintained against each release. NSIS is documented better, but only at the feature level.
- **Recommendation for the caller:** do not rely on any single ARM64 path. Plan for a per-format unpacker, with each format's version range recorded explicitly and tested against real installers.

## 8. MSIX / AppX

- `https://learn.microsoft.com/en-us/windows/msix/overview` (ms.date 2026-09-30, updated 2026-10-12): "Inside an MSIX package": payload files (app code and assets) and footprint files.
  - **AppxManifest.xml**: "declares the package identity, dependencies, capabilities, visual elements, and extension points."
  - **AppxBlockMap.xml**: "lists package files with cryptographic hashes for each 64 KB block." Used for differential updates and integrity.
  - **AppxSignature.p7x**: "contains the package signature. All MSIX packages must be signed before installation."
- ZIP: `https://learn.microsoft.com/en-us/training/modules/m365-wvd-application-management/2-what-is-msix` (ms.date 2021-06-18, updated 2025-08-25): "To extract the contents of the MSIX package, change the .msix file extension to .zip, and then extract the files by using File Explorer." It also lists the same three footprint files. The ZIP statement is therefore on Microsoft Learn, but only as a practical tip.
- **UNVERIFIED:** the reserved-name rule for footprint files (seen only in a DevBlogs search snippet, not opened). **UNVERIFIED:** whether MSIX is formally Open Packaging Conventions (ISO/IEC 29500-2). Microsoft's OPC fundamentals page (`https://msdn.microsoft.com/en-us/library/windows/apps/dd742818.aspx`) appeared in search only; I did not open it.

## Key findings (summary)

- MS-CAB openspecs page: could not open; latest revision is UNVERIFIED. The archived Cabinet SDK page is the field-level source.
- CFHEADER, CFFOLDER, CFFILE, CFDATA, the flags, the iFolder special values, the date and time layouts, the attribute bits and the checksum (CSUMCompute) are all in that archived page.
- typeCompress: NONE 0x0000 and MSZIP 0x0001 confirmed by Microsoft (fci.h doc). LZX window range 15 to 21 confirmed. The LZX numeric value and bit layout are UNVERIFIED.
- MSZIP: signature "CK" (0x43 0x4B), RFC 1951 deflate, 32 KB uncompressed per block, 32 KB + 12 bytes compressed max, history kept between blocks within a folder, reset at folder boundaries.
- LZX: described only in the archived Cabinet SDK page (plus MS-PATCH for LZXD). Window 2^15 to 2^21, block types 1/2/3, E8 preprocessing with a 32-bit file size, 32 KB frames aligned to 16-bit boundaries.
- Quantum: no Microsoft spec. Microsoft lists only MSZIP and LZX as supported. Rarity is UNVERIFIED.
- Inno Setup: internal format not in official docs. Official slice info: Setup.exe, Setup-1*.bin, Setup-*.bin. Compression: zip, bzip, lzma, lzma2 (default lzma2/max), none. Latest stable 7.1.1 (2026-10-28). Licence is not a plain permissive one (LICENSE.TXT).
- innoextract (third party, docs only): supports Inno 1.2.10 to 6.2.2, zlib/libpng. Does not cover 6.3 to 7.x.
- NSIS: zlib (default), bzip2, lzma; /SOLID option. Licence zlib/libpng (main), with bzip2 and CPL 1.0 for modules. Latest 3.13 (2026-09-27). ARM64: only a "preliminary" build-system item in 3.12.
- MSIX: AppxManifest.xml, AppxBlockMap.xml (64 KB block hashes), AppxSignature.p7x. Rename .msix to .zip works (Microsoft Learn training page).

## Breaking changes / gotchas

- The MS-CAB revision history and the LZX typeCompress encoding are the two gaps most likely to cause an interop bug. Check against real CABs.
- The archived MS-CAB page is inconsistent about cbCFData being present with RESERVE_PRESENT.
- The legacy LZX pseudocode renders an arrow as "?". Read it as assignment.
- Inno 7.x changed compile-time behaviour and added a 3.8 GB LZMA dictionary option for 64-bit compilers. Installers built with those settings may need a decoder that handles large dictionaries. The 7.1.1 fix for dictionaries above 3 GB is a warning sign.
- innoextract stops at Inno 6.2.2 (per its docs).
- Inno Setup licence is not permissive; read LICENSE.TXT before reuse.

## Unverified

- MS-CAB latest revision and date (openspecs page would not load).
- Numeric LZX typeCompress value and window-bit placement.
- Numeric Quantum typeCompress value.
- Whether MS-PATCH LZXD is bit-identical to CAB LZX.
- Whether the LZX dictionary and trees reset at each CAB folder boundary.
- LZX errata (none found; not checked exhaustively).
- Quantum frequency in real MSI/installers.
- NSIS installer on-disk layout (stub, firstheader, data).
- Inno setup-0.bin naming and the single-EXE appended layout (official docs mention only Setup.exe and Setup-N.bin files).
- Whether the Inno and NSIS stubs ship as native ARM64 binaries.
- Inno Setup LICENSE.TXT text.
- Inno isinfo.php lists "6.7.4" with the 7.1.1 date (anomaly).
- Whether MSIX is formally OPC.
- Reserved footprint-file names rule (search snippet only).

## Sources

| Title | URL | Page date (as shown) | What it gave |
|---|---|---|---|
| Microsoft Cabinet Format (archived Cabinet SDK, incl. CFHEADER/CFFOLDER/CFFILE/CFDATA, checksum, LZX, MSZip, MakeCAB) | https://learn.microsoft.com/en-us/previous-versions/bb417343(v=msdn.10) | Copyright 1997 (archived; no per-page date) | Structures, flags, iFolder values, date/time/attribs, CSUMCompute, LZX bitstream, MSZIP details, MakeCAB window range |
| [MS-MCI] Structures | https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-mci/3048c471-f739-4d30-bcb3-a962cfe84a69 | updated 2025-03-18 | MSZIP "CK" signature, RFC 1951, 32 KB limit, history rules |
| [MS-PATCH] Introduction | https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-patch/2e1d3cb8-9cfb-4e50-995a-dfd00ab30ca7 | updated 2024-04-16 | LZX DELTA overview, normative sections |
| [MS-PATCH] Relationship to Protocols | https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-patch/1eee1ae1-c6d5-4ded-b713-073d7a26fa17 | updated 2025-08-19 | LZXD is an LZX variant; LZX is LZ77 with static Huffman, selectable window |
| FCIAddFile (fci.h) | https://learn.microsoft.com/en-us/windows/win32/api/fci/nf-fci-fciaddfile | ms.date 2018-12-05; updated 2024-02-22 | typeCompress NONE 0x0000, MSZIP 0x0001; use TCOMPfromLZXWindow for LZX |
| TCOMPfromLZXWindow macro | https://learn.microsoft.com/en-us/windows/win32/api/fdi_fci_types/nf-fdi_fci_types-tcompfromlzxwindow | ms.date 2018-12-05; updated 2025-08-27 | LZX window range 15 to 21; macro body not shown |
| Cabinet Files (MSI) | https://learn.microsoft.com/en-us/windows/win32/msi/cabinet-files | ms.date 2018-05-31; updated 2025-04-15 | Cabinets inside or outside .msi; file order; 15-file span limit |
| MSIX overview | https://learn.microsoft.com/en-us/windows/msix/overview | ms.date 2026-09-30; updated 2026-10-12 | AppxManifest.xml, AppxBlockMap.xml (64 KB hashes), AppxSignature.p7x |
| What is MSIX? (training) | https://learn.microsoft.com/en-us/training/modules/m365-wvd-application-management/2-what-is-msix | ms.date 2021-06-18; updated 2025-08-25 | Rename .msix to .zip to extract; footprint files list |
| Inno Setup disk spanning | https://jrsoftware.org/ishelp/topic_setup_diskspanning.htm | not shown | Setup-*.bin slices; Setup.exe with Setup-1; DiskSliceSize/SlicesPerDisk; 4.2 GB threshold |
| Inno Setup Compression directive | https://jrsoftware.org/ishelp/topic_setup_compression.htm | not shown | zip, bzip, lzma, lzma2, none; default lzma2/max |
| Inno Setup about/licence | https://jrsoftware.org/isinfo.php | current (shows 7.1.1, 2026-10-28) | Restrictions, LICENSE.TXT, commercial licence request; anomalous "6.7.4" entry |
| Inno Setup 6.3 what's new | https://jrsoftware.org/files/is6.3-whatsnew.htm | newest entry 6.3.3, 2024-07-12 | x64 apps on Arm64 Windows 11; Arm64 Windows 10 unsupported |
| Inno Setup 6.5 what's new | https://jrsoftware.org/files/is6.5-whatsnew.htm | 6.5.0 2025-08-12 to 6.5.4 2025-09-24 | LZMANumBlockThreads 256; RAR5; 2 GB single-EXE limit removed |
| Inno Setup 7 what's new | https://jrsoftware.org/files/is7-whatsnew.htm | 7.0.0-beta 2026-05-18 to 7.1.1 2026-10-28 | ARM64EC islzma DLL; 3.8 GB LZMA dictionary; breaking changes; 7.1.1 LZMA2 >3 GB fix |
| Inno Setup downloads | https://jrsoftware.org/isdl.php | current | Latest stable 7.1.1 (2026-10-28); 64-bit recommended; 7.2.0-preview-1 (2026-11-23) |
| innoextract (project page) | https://constexpr.org/innoextract/ | no date (latest release 1.9, 2020-08-09) | Supports Inno 1.2.10 to 6.2.2; zlib/libpng; format changes frequently |
| NSIS Features | https://nsis.sourceforge.io/Features | last edited 2022-07-30 | ZLib, BZip2, LZMA; 34 KB overhead; CRC32 |
| NSIS SetCompressor | https://nsis.sourceforge.io/Reference/SetCompressor | last edited 2013-06-03 | zlib default; bzip2, lzma; /SOLID; /FINAL |
| NSIS License | https://nsis.sourceforge.io/License | last edited 2013-03-22; copyright 1999-2026 | zlib/libpng; bzip2 module; LZMA module CPL 1.0 |
| NSIS Appendix F (changelog) | https://nsis.sourceforge.io/Docs/AppendixF.html | 3.13 released 2026-09-27 (page date not shown) | 3.11 2025-03-08; 3.12 2026-04-19 (preliminary ARM64 in makensis); 3.13 2026-09-27 |
| Wikipedia, Cabinet (file format) | https://en.wikipedia.org/wiki/Cabinet_(file_format) | current (not shown) | Quantum licensed from David Stafford, not in all makecab versions; cites MS-MCI dated 2020-10-13; LZX invented by Forbes and Poutanen (third-party) |
| Not opened or failed: MS-CAB openspecs (404); MS-PATCH .docx (TLS error); Inno GitHub LICENSE.TXT and innoextract GitHub (404); omnizip.org codes (connection reset); Wine/innospect/other source code (excluded by rule, not read) | see text | n/a | Nothing relied on |
