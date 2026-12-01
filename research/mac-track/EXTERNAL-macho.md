# Mach-O for arm64: loader notes (research 2026-12-01)

Scope: what a kernel loader for macOS arm64 Mach-O needs. Clean-room: field tables written in our own words; no header text or code bodies copied.

Confidence tags:
- [CONFIRMED] read from a primary source this session (URL and date given)
- [MEMORY] standard value I know well but did NOT re-read this session; verify against loader.h before relying on it
- [UNVERIFIED] could not confirm; treat as open

## Source status (2026-12-01)

| Source | Result |
|---|---|
| https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/EXTERNAL_HEADERS/mach-o/loader.h | ECONNRESET, not read |
| https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h | HTTP 503, not read |
| https://github.com/apple-oss-distributions/cctools/blob/main/include/mach-o/fat.h | HTTP 503, not read |
| https://developer.apple.com/documentation/kernel/mach_header_64 | Page loaded but only the title; no field text |
| https://raw.githubusercontent.com/llvm/llvm-project/main/llvm/include/llvm/BinaryFormat/MachO.h | ECONNRESET, not read |
| https://www.llvm.org/doxygen/BinaryFormat_2MachO_8h.html | READ OK (2026-12-01): flags, filetypes, arm64 subtypes, S_* section types, fat magics, LC_REQ_DYLD |
| https://raw.githubusercontent.com/llvm/llvm-project/main/llvm/include/llvm/BinaryFormat/MachO.def | ECONNRESET, not read (this holds the LC_* and PLATFORM_* tables) |
| https://git.saurik.com/apple/dyld.git/blob/HEAD:/dyld3/MachOFile.h | HTTP 503, not read |
| https://www.llvm.org/doxygen/BinaryFormat_2MachO_8h.html (page 2) | No LC_* or PLATFORM_* values on the page |

Because the Apple headers did not load, the struct field offsets (sections 1, 3) are [MEMORY] and must be checked against loader.h before the loader is written. A retry later is the first task.

## 1. mach_header_64

Fields (32 bytes total, 64-bit header):

| Field | Offset | Size | Meaning |
|---|---|---|---|
| magic | 0 | 4 | 0xfeedfacf for a 64-bit header; little-endian on disk for arm64 [MEMORY for the value] |
| cputype | 4 | 4 | CPU_TYPE_ARM64 = 0x0100000c (the 64-bit ABI bit set) [MEMORY] |
| cpusubtype | 8 | 4 | See the subtype table below |
| filetype | 12 | 4 | See the filetype table below |
| ncmds | 16 | 4 | Number of load commands after the header |
| sizeofcmds | 20 | 4 | Total bytes of all load commands |
| flags | 24 | 4 | MH_* bits (table below) |
| reserved | 28 | 4 | Padding, should be zero |

The 32-bit header is 28 bytes with magic 0xfeedface [MEMORY].

Filetypes [CONFIRMED, LLVM doxygen, 2026-12-01]:

| Name | Value |
|---|---|
| MH_OBJECT | 0x1 |
| MH_EXECUTE | 0x2 |
| MH_FVMLIB | 0x3 |
| MH_CORE | 0x4 |
| MH_PRELOAD | 0x5 |
| MH_DYLIB | 0x6 |
| MH_DYLINKER | 0x7 |
| MH_BUNDLE | 0x8 |
| MH_DYLIB_STUB | 0x9 |
| MH_DSYM | 0xA |
| MH_KEXT_BUNDLE | 0xB |
| MH_FILESET | 0xC |

arm64 CPU subtypes [CONFIRMED, LLVM doxygen, 2026-12-01]:

| Name | Value |
|---|---|
| CPU_SUBTYPE_ARM64_ALL | 0 |
| CPU_SUBTYPE_ARM64_V8 | 1 |
| CPU_SUBTYPE_ARM64E | 2 |
| CPU_SUBTYPE_ARM64E_X1 | 12 (a newer subtype variant; meaning not re-read, [UNVERIFIED] for the loader) |

Pointer-auth ABI bits in the subtype [CONFIRMED, LLVM doxygen, 2026-12-01]:

| Mask | Value | Meaning (own words) |
|---|---|---|
| VERSIONED_PTRAUTH_ABI | 0x80000000 | High bit: the file uses the versioned ptrauth ABI |
| KERNEL_PTRAUTH_ABI | 0x40000000 | Bit 30: kernel-side ptrauth ABI flag |
| PTRAUTH mask | 0x0f000000 | Bits 24-27 (the high byte's low nibble): ptrauth ABI version |

So a loader must mask the top byte of cpusubtype before comparing the base subtype (ALL vs V8 vs ARM64E). The "arm64e" tests use the base value after masking the flag bits.

Header flags [CONFIRMED, LLVM doxygen, 2026-12-01] (selected, loader-relevant):

| Flag | Value | Loader use |
|---|---|---|
| MH_NOUNDEFS | 0x1 | No undefined symbols at link time |
| MH_DYLDLINK | 0x4 | Needs dynamic linker |
| MH_TWOLEVEL | 0x80 | Two-level namespace imports |
| MH_PIE | 0x200000 | Position-independent; slide applies |
| MH_SUBSECTIONS_VIA_SYMBOLS | 0x2000 | Linker-side |
| MH_ALLOW_STACK_EXECUTION | 0x20000 | Legacy, should be clear |
| MH_DEAD_STRIPPABLE_DYLIB | 0x400000 | Linker-side |
| MH_HAS_TLV_DESCRIPTORS | 0x800000 | Image has thread-local variable descriptors; set up TLS |
| MH_NO_HEAP_EXECUTION | 0x1000000 | Heap must not be executable |
| MH_APP_EXTENSION_SAFE | 0x2000000 | Informational |
| MH_NLIST_OUTOFSYNC_WITH_DYLDINFO | 0x4000000 | Symbol table may disagree with dyld info |
| MH_SIM_SUPPORT | 0x8000000 | Simulator |
| MH_DYLIB_IN_CACHE | 0x80000000 | Image lives in the dyld shared cache |

Other flags (MH_INCRLINK, MH_BINDATLOAD, MH_PREBOUND, MH_FORCE_FLAT, MH_WEAK_DEFINES, MH_BINDS_TO_WEAK, MH_ROOT_SAFE, MH_SETUID_SAFE, MH_NO_REEXPORTED_DYLIBS) are listed in the same source; not needed for a minimal loader.

## 2. Load commands

General layout [MEMORY]: every load command begins with a 4-byte cmd and a 4-byte cmdsize. cmdsize covers the whole command including the header, and is a multiple of 8 for 64-bit images. Commands are walked by advancing cmdsize from the end of mach_header_64, ncmds times, and the total must equal sizeofcmds.

LC_REQ_DYLD = 0x80000000 [CONFIRMED, LLVM doxygen, 2026-12-01]. If the bit is set, a loader that does not understand the command must refuse the image. If it is clear, the command can be ignored.

Load command values. The LC_REQ_DYLD bit is in the value where the command is marked required.

| Command | Value | Required? | Status |
|---|---|---|---|
| LC_SEGMENT_64 | 0x19 | no | [MEMORY] |
| LC_SYMTAB | 0x2 | no | [MEMORY] |
| LC_DYSYMTAB | 0xB | no | [MEMORY] |
| LC_LOAD_DYLINKER | 0xE | no | [MEMORY] |
| LC_UUID | 0x1B | no | [MEMORY] |
| LC_BUILD_VERSION | 0x32 | no | value CONFIRMED via search result (dyld and cctools mirror, 2026-12-01); otherwise [MEMORY] |
| LC_SOURCE_VERSION | 0x2A | no | [MEMORY] |
| LC_MAIN | 0x80000028 | yes | [MEMORY] |
| LC_LOAD_DYLIB | 0xC | no | [MEMORY] |
| LC_FUNCTION_STARTS | 0x26 | no | [MEMORY] |
| LC_DATA_IN_CODE | 0x29 | no | [MEMORY] |
| LC_CODE_SIGNATURE | 0x1D | no | [MEMORY] |
| LC_RPATH | 0x8000001C | yes | [MEMORY] |
| LC_UNIXTHREAD | 0x5 | no | [MEMORY] |
| LC_DYLD_INFO_ONLY | 0x80000022 | yes | [MEMORY] |
| LC_DYLD_EXPORTS_TRIE | 0x80000033 | yes | [MEMORY] |
| LC_DYLD_CHAINED_FIXUPS | 0x80000034 | yes | value CONFIRMED via search result (2026-12-01); otherwise [MEMORY] |

Note: LC_DYLD_CHAINED_FIXUPS is marked required, so a loader that ignores fixups must reject an arm64 image that has it. Anything not listed (LC_ENCRYPTION_INFO_64, LC_LINKER_OPTION, LC_ATOM_INFO, LC_FILESET_ENTRY, LC_NOTE, LC_VERSION_MIN_*) is in MachO.def, which I could not read.

## 3. segment_command_64, section_64, and the standard segments

Layout [MEMORY, not re-read]: segment_command_64 carries cmd, cmdsize, segname (16 bytes), vmaddr, vmsize, fileoff, filesize (all 8 bytes), maxprot, initprot, nsects, flags (4 bytes each). section_64 carries sectname (16), segname (16), addr, size (8 each), offset, align, reloff, nreloc, flags, reserved1, reserved2, reserved3 (4 each; reserved3 only in 64-bit form).

Semantics:
- vmaddr/vmsize: virtual range the segment maps.
- fileoff/filesize: file range backing it. filesize may be smaller than vmsize; the excess is zero-filled.
- maxprot/initprot: VM_PROT bits (read=1, write=2, execute=4). initprot is applied at load time; maxprot is the ceiling.

Section types [CONFIRMED, LLVM doxygen, 2026-12-01]:

| Type | Value | Loader meaning |
|---|---|---|
| S_ZEROFILL | 0x1 | Zero-filled; no file bytes |
| S_THREAD_LOCAL_REGULAR | 0x11 | Thread-local initial data |
| S_THREAD_LOCAL_ZEROFILL | 0x12 | Thread-local zero data |
| S_THREAD_LOCAL_VARIABLES | 0x13 | TLV descriptor array |
| S_THREAD_LOCAL_VARIABLE_POINTERS | 0x14 | TLV pointers |
| S_THREAD_LOCAL_INIT_FUNCTION_POINTERS | 0x15 | TLV initializer pointers |

Standard segments [MEMORY]: __PAGEZERO (no file bytes, no permissions, no sections, covers 0 to the base address), __TEXT (r-x), __DATA_CONST (r-- after fixups), __DATA (rw-), __LINKEDIT (read-only, holds symbol, string, fixup and export data; not mapped into the process for the loader's purposes beyond reading).

Page size and alignment [MEMORY]: arm64 macOS uses 16 KiB pages. Segment vmaddr and fileoff must be 16 KiB aligned.

__PAGEZERO on arm64 [MEMORY]: 4 GiB (0x100000000) of unmapped space starting at 0, with no access, so null dereferences fault. The loader must reserve it as no-access and must not map anything there. The default base for a PIE executable is 0x100000000 [MEMORY]; ASLR adds a slide to the whole image.

## 4. LC_MAIN vs LC_UNIXTHREAD

LC_MAIN [MEMORY]: entryoff (8 bytes, file offset of the entry in __TEXT) and stacksize (8 bytes; 0 means the default). Used by normal executables; dyld starts them.

LC_UNIXTHREAD [MEMORY]: the thread state flavor ARM_THREAD_STATE64 = 6, a count, then the register block. The arm64 register block for this flavor is x0 to x28, fp, lr, sp, pc, cpsr, pad (34 registers per the usual layout) [MEMORY; field order not re-read].

Linker behavior [MEMORY]: ld64 emits LC_MAIN for normal executables that need dyld. Static and preload-style images (for example with -static or -preload) use LC_UNIXTHREAD and do not need dyld.

Open questions, all [UNVERIFIED] as of 2026-12-01:
- Whether current XNU still runs an arm64 LC_UNIXTHREAD executable with no dyld on a current macOS. I found no statement either way.
- Whether a fully static arm64 executable is allowed on current macOS. I found no statement either way. Treat it as unsupported for now.

## 5. Fat / universal files

Magics [CONFIRMED, LLVM doxygen, 2026-12-01]:

| Name | Value | Note |
|---|---|---|
| FAT_MAGIC | 0xCAFEBABE | Stored big-endian on disk |
| FAT_MAGIC_64 | 0xCAFEBABF | 64-bit slice table |

fat_header and fat_arch / fat_arch_64 layouts [MEMORY, not re-read]: fat_header is magic plus nfat_arch (both big-endian). fat_arch has cputype, cpusubtype, offset, size, align (4 bytes each, big-endian). fat_arch_64 widens offset and size to 8 bytes and adds a reserved word. Slice offsets are aligned to 2^align; for arm64 slices use 16 KiB alignment.

Slice selection: pick the entry whose cputype is CPU_TYPE_ARM64 and whose subtype matches the loader's supported subtype (ALL or V8, plus ARM64E only if ptrauth is supported). The loader then reads the thin Mach-O at the slice offset.

Java conflict: 0xCAFEBABE is also the Java class file magic. A loader must check the next field: for a fat file nfat_arch is small (typically 1 to 4); a Java class file has a minor and major version in that position. Reject ambiguous files by checking nfat_arch bounds and the slice's own magic.

## 6. LC_BUILD_VERSION platform values

Command value 0x32 [CONFIRMED via search, 2026-12-01]. Layout [MEMORY]: cmd, cmdsize, platform, minos, sdk (each 4 bytes; minos and sdk are xxxx.yy.zz packed as nibbles: major in bits 16-31, minor bits 8-15, patch bits 0-7), ntools, then ntools tool entries.

Platform values:

| Name | Value | Status |
|---|---|---|
| PLATFORM_MACOS | 1 | CONFIRMED via dyld and Go linker mirrors (2026-12-01) |
| PLATFORM_IOS | 2 | CONFIRMED via Go linker mirror (2026-12-01) |
| PLATFORM_TVOS | 3 | CONFIRMED via Go linker mirror (2026-12-01) |
| PLATFORM_WATCHOS | 4 | CONFIRMED via Go linker mirror (2026-12-01) |
| PLATFORM_BRIDGEOS | 5 | [MEMORY] |
| PLATFORM_MACCATALYST | 6 | [MEMORY] |
| PLATFORM_IOSSIMULATOR | 7 | [MEMORY] |
| PLATFORM_TVOSSIMULATOR | 8 | [MEMORY] |
| PLATFORM_WATCHOSSIMULATOR | 9 | [MEMORY] |
| PLATFORM_DRIVERKIT | 10 | [MEMORY] |
| PLATFORM_VISIONOS | 11 | [MEMORY] |
| PLATFORM_VISIONOSSIMULATOR | 12 | [MEMORY] |

dyld rejects a file that has LC_BUILD_VERSION alongside the older LC_VERSION_MIN_* commands [CONFIRMED via search summary of dyld mirror, 2026-12-01; exact rule unverified].

## 7. Changes in macOS 15 / 26 / 27 relevant to a loader

- No new Mach-O load command or header format change for macOS 26 Tahoe was found [UNVERIFIED; search returned nothing definitive].
- A Mozilla bug report (search result, date not confirmed) says macOS 27 dyld rejects binaries whose LINKEDIT contents overlap, run past the segment end, or are misaligned when built against a recent SDK. Treat it as a stricter check; a loader should validate LINKEDIT bounds and alignment. Source: https://bugzilla.mozilla.org/show_bug.cgi?id=2091466 (listed in search, not fetched).
- Apple Developer Forums report a dyld crash before main on macOS Tahoe 26 tied to shared-cache mapping. Runtime issue, not a format change. Source: https://developer.apple.com/forums/thread/837945 (listed, not fetched).
- Xcode 26.3 builds set LC_BUILD_VERSION on dylibs (forum post, listed, not fetched).
- Not checked: macOS 15 changes, and anything in the macOS 27 SDK headers.

## Sources read or listed (2026-12-01)

- Read OK: https://www.llvm.org/doxygen/BinaryFormat_2MachO_8h.html (flags, filetypes, arm64 subtypes, S_* types, fat magics, LC_REQ_DYLD)
- Search result (2026-12-01): https://git.saurik.com/apple/dyld.git/blob/HEAD:/dyld3/MachOFile.h and https://opensource.apple.com/source/cctools/cctools-949.0.1/otool/fixup-chains.h.auto.html (LC_BUILD_VERSION 0x32, LC_DYLD_CHAINED_FIXUPS 0x80000034, PLATFORM values 1-4)
- Search result (2026-12-01): https://go.dev/src/cmd/link/internal/ld/macho.go (PLATFORM_MACOS/IOS/TVOS/WATCHOS)
- Not read (failed): xnu loader.h, cctools fat.h, LLVM MachO.h and MachO.def, dyld MachOFile.h. Retry these first.

## Open items

1. Re-fetch xnu EXTERNAL_HEADERS/mach-o/loader.h and fat.h, and LLVM MachO.def, to confirm every LC_* value, segment and section struct layout, and PLATFORM values 5-12.
2. Confirm the arm64 thread state register order for LC_UNIXTHREAD against loader.h.
3. Find whether current XNU accepts LC_UNIXTHREAD arm64 images without dyld, and whether static arm64 executables run.
4. Check the macOS 27 SDK loader.h for new commands or strict LINKEDIT checks.
