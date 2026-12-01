# PE32+ loader facts for ARM64 images (raw notes)

Read 2026-12-01 by a Haiku research agent

Method: WebFetch returns model-summarised page text. Values below were copied from those fetches, but the live pages are the final authority. Anything not shown in a fetched page is marked UNVERIFIED. Sources are in the table at the end.

## 1. Machine values (COFF `Machine`)

| Name | Value | Status |
|---|---|---|
| IMAGE_FILE_MACHINE_ARM64 | 0xAA64 | Confirmed (pe-format; Rust object crate) |
| IMAGE_FILE_MACHINE_ARM64EC | 0xA641 | CONFLICT, see below |
| IMAGE_FILE_MACHINE_ARM64X | 0xA64E | On pe-format list, but see below |
| IMAGE_FILE_MACHINE_AMD64 | 0x8664 | pe-format (x64, reference) |

- pe-format lists ARM64EC = 0xA641 and ARM64X = 0xA64E.
- The Arm64EC page says 0xA641 is an internal MSVC value for OBJ/LIB files, "not defined in winnt.h", and "not a valid final PE machine type". Linked images show `8664 (x64) (ARM64X)` or `AA64 (ARM64) (ARM64X)`. (arm64ec)
- The Arm64X page does not give a hex value. A default Arm64X image "appear[s] to be Arm64 binaries". (arm64x-pe)
- Inference (UNVERIFIED): an ARM64X image on disk probably has Machine = 0xAA64 plus an ARM64X marker elsewhere. Check a real sample.
- Loader rule: accept 0xAA64. Treat 0xA641 and 0xA64E as "documented, not confirmed in a final image" and reject with a clear error until a sample is inspected.
- Interop: x64 processes load x64, Arm64EC and Arm64X. Arm64 processes load only Arm64 and Arm64X. (arm64ec)

## 2. Optional header (PE32+ magic 0x20B; PE32 = 0x10B)

Offsets: PE32 / PE32+ (pe-format table).

| Field | Off | Size | Loader use |
|---|---|---|---|
| ImageBase | 28 / 24 | 4 / 8 | Preferred base |
| SectionAlignment | 32 / 32 | 4 | Section VA alignment |
| FileAlignment | 36 / 36 | 4 | Raw data alignment |
| Major/MinorOperatingSystemVersion | 40, 42 | 2+2 | Informational |
| Major/MinorImageVersion | 44, 46 | 2+2 | Informational |
| Major/MinorSubsystemVersion | 48, 50 | 2+2 | Informational |
| Win32VersionValue | 52 | 4 | Not fetched in detail |
| SizeOfImage | 56 / 56 | 4 | Total mapped size |
| SizeOfHeaders | 60 / 60 | 4 | Headers, rounded to FileAlignment |
| CheckSum | 64 / 64 | 4 | Excluded from Authenticode |
| Subsystem | 68 / 68 | 2 | Numeric values UNVERIFIED |
| DllCharacteristics | 70 / 70 | 2 | Section 4 |
| SizeOfStackReserve | 72 / 72 | 4 / 8 | |
| SizeOfStackCommit | 76 / 80 | 4 / 8 | |
| SizeOfHeapReserve | 80 / 88 | 4 / 8 | |
| SizeOfHeapCommit | 84 / 96 | 4 / 8 | |
| LoaderFlags | 88 / 104 | 4 | |
| NumberOfRvaAndSizes | 92 / 108 | 4 | Count of data directory entries |

Alignment rules (pe-format, quoted):
- SectionAlignment: "must be greater than or equal to FileAlignment. The default is the page size for the architecture."
- FileAlignment: "should be a power of 2 between 512 and 64 K, inclusive. The default is 512. If the SectionAlignment is less than the architecture's page size, then FileAlignment must match SectionAlignment."
- Section VAs "must be a multiple of the SectionAlignment value". SizeOfImage "must be a multiple of SectionAlignment". SizeOfHeaders "rounded up to a multiple of FileAlignment".
- Executable images: SizeOfRawData and PointerToRawData must be multiples of FileAlignment. Section headers are 40 bytes. Sections in RVA order.
- ARM64 page size: UNVERIFIED (the ARM64 ABI page does not state it).

## 3. Data directories (16 entries)

pe-format gives the order and no numbers. Index = table position (page: "implied by position"). Offsets PE32 / PE32+.

| Idx | Name | Off | Notes |
|---|---|---|---|
| 0 | Export Table | 96 / 112 | |
| 1 | Import Table | 104 / 120 | |
| 2 | Resource Table | 112 / 128 | |
| 3 | Exception Table | 120 / 136 | .pdata |
| 4 | Certificate Table | 128 / 144 | File offset, not RVA |
| 5 | Base Relocation Table | 136 / 152 | |
| 6 | Debug | 144 / 160 | |
| 7 | Architecture | 152 / 168 | Must be 0 |
| 8 | Global Ptr | 160 / 176 | Size must be 0 |
| 9 | TLS Table | 168 / 184 | |
| 10 | Load Config Table | 176 / 192 | |
| 11 | Bound Import | 184 / 200 | |
| 12 | IAT | 192 / 208 | |
| 13 | Delay Import Descriptor | 200 / 216 | |
| 14 | CLR Runtime Header | 208 / 224 | |
| 15 | Reserved | 216 / 232 | Must be 0 |

Quote: "do not assume that the RVAs in this table point to the beginning of a section or that the sections that contain specific tables have specific names." The numeric indices are my reading of table order (UNVERIFIED against winnt.h).

## 4. DllCharacteristics

| Flag | Value |
|---|---|
| reserved | 0x0001, 0x0002, 0x0004, 0x0008 (must be zero) |
| HIGH_ENTROPY_VA | 0x0020 |
| DYNAMIC_BASE | 0x0040 |
| FORCE_INTEGRITY | 0x0080 |
| NX_COMPAT | 0x0100 |
| NO_ISOLATION | 0x0200 |
| NO_SEH | 0x0400 |
| NO_BIND | 0x0800 |
| APPCONTAINER | 0x1000 |
| WDM_DRIVER | 0x2000 |
| GUARD_CF | 0x4000 |
| TERMINAL_SERVER_AWARE | 0x8000 |

ASLR / relocatability on ARM64:
- /DYNAMICBASE page: "Because ASLR can't be disabled on ARM, ARM64, or ARM64EC architectures, /DYNAMICBASE:NO isn't supported for these targets." So the toolchain always sets DYNAMIC_BASE for ARM64. This is linker policy. (dynamicbase, ms.date 2022-05-05)
- The loader should still honour the flag: relocate if set, and load at ImageBase or fail if not.
- pe-format: the loader "is not required to process base relocations that are resolved by the linker, unless the load image cannot be loaded at the image base".
- GUARD_CF and NX_COMPAT requirement for ARM64: UNVERIFIED (the /guard:cf page says nothing about ARM64).

## 5. Section characteristics (IMAGE_SCN_*)

| Flag | Value | Mapping use |
|---|---|---|
| CNT_CODE | 0x00000020 | Code |
| CNT_INITIALIZED_DATA | 0x00000040 | Initialised data |
| CNT_UNINITIALIZED_DATA | 0x00000080 | BSS: zero-fill, no raw data |
| LNK_INFO | 0x00000200 | Object only |
| LNK_REMOVE | 0x00000800 | Object only |
| LNK_COMDAT | 0x00001000 | Object only |
| GPREL | 0x00008000 | Object only (IA64); must not be set in image |
| ALIGN_* | 0x00100000 to 0x00E00000 | Object only |
| LNK_NRELOC_OVFL | 0x01000000 | Extended relocations |
| MEM_DISCARDABLE | 0x02000000 | Can be discarded after load (.reloc) |
| MEM_NOT_CACHED | 0x04000000 | |
| MEM_NOT_PAGED | 0x08000000 | |
| MEM_SHARED | 0x10000000 | |
| MEM_EXECUTE | 0x20000000 | Map executable |
| MEM_READ | 0x40000000 | Map readable |
| MEM_WRITE | 0x80000000 | Map writable |

- Mapping: place each section at ImageBase + VirtualAddress, size VirtualSize, zero-fill past SizeOfRawData. Quote: "If this value is greater than SizeOfRawData, the section is zero-padded."
- Typical pairs (pe-format): .text = CNT_CODE|MEM_EXECUTE|MEM_READ; .bss = CNT_UNINITIALIZED_DATA|MEM_READ|MEM_WRITE; .idata = INITIALIZED_DATA|MEM_READ|MEM_WRITE; .pdata, .rdata = read-only; .reloc = MEM_DISCARDABLE.
- Policy of never mapping W+X is a design choice, not a Microsoft rule (UNVERIFIED as a Windows requirement).

## 6. Base relocations (dir 5)

- Block: Page RVA (4), Block Size (4, includes the 8-byte header), then WORD entries: high 4 bits = type, low 12 bits = offset in page. Blocks start 32-bit aligned. Page says each block covers "a 4K page".
- Apply: delta = actual base - ImageBase; skip if 0.

| Type | Value |
|---|---|
| IMAGE_REL_BASED_ABSOLUTE | 0 (padding, skip) |
| IMAGE_REL_BASED_HIGH | 1 |
| IMAGE_REL_BASED_LOW | 2 |
| IMAGE_REL_BASED_HIGHLOW | 3 |
| IMAGE_REL_BASED_HIGHADJ | 4 (occupies two slots) |
| 5 | MIPS JMPADDR / ARM MOV32 / RISC-V HIGH20 |
| 6 | Reserved, must be zero |
| 7 | Thumb MOV32 / RISC-V LOW12I |
| 8 | RISC-V LOW12S / LoongArch |
| 9 | MIPS16 jump |
| IMAGE_REL_BASED_DIR64 | 10 (64-bit add, PE32+) |

- ARM64-specific base relocation type: none listed on pe-format. DIR64 (10) is the expected type for 64-bit pointers. "DIR64 is the only type in ARM64 images" is UNVERIFIED.
- ADRP/ADD/B/BL fixups are linker work, resolved before the image exists. The COFF object relocs below apply to .obj files.
- COFF ARM64 object relocs (pe-format, reference): ABSOLUTE 0x0000, ADDR32 0x0001, ADDR32NB 0x0002, BRANCH26 0x0003, PAGEBASE_REL21 0x0004, REL21 0x0005, PAGEOFFSET_12A 0x0006, PAGEOFFSET_12L 0x0007, SECREL 0x0008, SECREL_LOW12A 0x0009, SECREL_HIGH12A 0x000A, SECREL_LOW12L 0x000B, TOKEN 0x000C, SECTION 0x000D, ADDR64 0x000E, BRANCH19 0x000F, BRANCH14 0x0010, REL32 0x0011.

## 7. Import directory (dir 1)

- IMAGE_IMPORT_DESCRIPTOR (20 bytes): OriginalFirstThunk/ILT RVA (0), TimeDateStamp (4), ForwarderChain (8), Name RVA (12), FirstThunk/IAT RVA (16). Last entry all zero.
- TimeDateStamp: "set to zero until the image is bound."
- ILT/IAT entries are 64-bit in PE32+. Bit 63 (0x8000000000000000) = import by ordinal, ordinal in bits 15-0 (bits 62-16 must be zero). Otherwise bits 62-31 must be zero and bits 30-0 are the Hint/Name RVA.
- Hint/Name: WORD hint, case-sensitive null-terminated name, pad byte to even length.
- IAT starts identical to ILT; the loader overwrites it with real VAs.
- Bound imports (dir 11): format not fetched. UNVERIFIED for ARM64.

## 8. Delay-load (dir 13)

Descriptor (pe-format): Attributes (0), Name RVA (4), Module Handle RVA (8), Delay IAT RVA (12), Delay INT RVA (16), Bound delay IAT RVA (20), Unload delay IAT RVA (24), TimeStamp (28).
- Attributes bit 0 = RvaBased (dlattrRva, 0x1). If set, all address fields are RVAs. If clear, they are VAs (old form). Other bits must be zero.
- Helper patches the delay IAT with real entry points. The unload table is an exact copy of the original IAT, used to restore thunks on unload.

## 9. Export directory (dir 0)

Export directory table (pe-format): Flags (0), TimeDateStamp (4), Major/MinorVersion (8, 10), Name RVA (12), OrdinalBase (16, "usually set to 1"), AddressTableEntries (20), NumberOfNamePointers (24), ExportAddressTable RVA (28), NamePointer RVA (32), OrdinalTable RVA (36).
- Forwarder: an EAT entry whose RVA lies inside the export directory range (dir 0 VA..VA+size) is a forwarder string "DLL.name" or "DLL.#ord". Otherwise it is a code/data RVA.
- Name lookup: i = search NamePointerTable; ordinal = OrdinalTable[i] (16-bit, unbiased); rva = EAT[ordinal]; biased ordinal = ordinal + OrdinalBase.

## 10. TLS directory (dir 9, PE32+ layout)

| Off PE32/PE32+ | Size | Field |
|---|---|---|
| 0 / 0 | 4 / 8 | Raw Data Start VA (a VA: needs a base relocation) |
| 4 / 8 | 4 / 8 | Raw Data End VA |
| 8 / 16 | 4 / 8 | Address of Index (loader writes TLS index) |
| 12 / 24 | 4 / 8 | Address of Callbacks (null-terminated VA array) |
| 16 / 32 | 4 | Size of Zero Fill |
| 20 / 36 | 4 | Characteristics: bits 23-20 = IMAGE_SCN_ALIGN_* |

- Callback: (PVOID DllHandle, DWORD Reason, PVOID Reserved), Reserved = 0. Reason: DLL_PROCESS_DETACH 0, DLL_PROCESS_ATTACH 1, DLL_THREAD_ATTACH 2, DLL_THREAD_DETACH 3.
- Callbacks run in array order. An empty list is one null pointer.
- Template is copied into each new thread's TLS block.
- ARM64 TLS access via x18 is in the ARM64 ABI page (x18 = TEB in user mode). The 0x2C TEB offset on the TLS page is x86-only.

## 11. Exception directory (.pdata, dir 3), ARM64

- pe-format documents only the x64/Itanium 12-byte entry. Do not use it for ARM64.
- ARM64 entry = 8 bytes (arm64-exception-handling):
  - Word 0: 32-bit Function Start RVA.
  - Word 1: low 2 bits = Flag. 0 = .xdata RVA (4-byte aligned). 1 and 2 = packed unwind data. 3 = link record to a parent entry (jump islands). The rest of word 1 is the data.
  - Packed data fields: Function Length 11 bits (bytes/4, function up to 8 KB), Frame Size 9 bits (bytes/16), CR 2 bits, H 1 bit, RegI 4 bits, RegF 3 bits.
  - Full .xdata header: Function Length 18 bits (bytes/4), Vers 2 bits (only 0 defined), X, E, Epilog Count 5 bits, Code Words 5 bits.
- Leaf functions with no stack use and no saved registers need no record (arm64-exception-handling).
- Entries must be sorted by Function Start RVA.
- Unwind codes: 1 to 4 bytes, one per prolog/epilog instruction. Pseudo-code ComputeXdataSize is on the page; re-read before coding.
- Whether non-leaf code can omit .pdata: UNVERIFIED.

## 12. Load config (dir 10)

pe-format layout (PE32 / PE32+ offsets):

| Off | Size | Field |
|---|---|---|
| 0 | 4 | Characteristics (unused) |
| 4 | 4 | TimeDateStamp |
| 8 / 10 | 2 / 2 | MajorVersion / MinorVersion |
| 12 / 16 | 4 / 4 | GlobalFlagsClear / GlobalFlagsSet |
| 20 | 4 | CriticalSectionDefaultTimeout |
| 24 | 4 / 8 | DeCommitFreeBlockThreshold |
| 28 / 32 | 4 / 8 | DeCommitTotalFreeThreshold |
| 60 / 88 | 4 / 8 | SecurityCookie (VA) |
| 72 / 112 | 4 / 8 | GuardCFCheckFunctionPointer (VA) |
| 76 / 120 | 4 / 8 | GuardCFDispatchFunctionPointer (VA) |
| 80 / 128 | 4 / 8 | GuardCFFunctionTable (VA of sorted RVA list) |
| 84 / 136 | 4 / 8 | GuardCFFunctionCount |
| 88 / 144 | 4 | GuardFlags |
| 92 / 148 | 12 | CodeIntegrity |
| 104 / 160 | 4 / 8 | GuardAddressTakenIatEntryTable |
| 108 / 168 | 4 / 8 | GuardAddressTakenIatEntryCount |
| 112 / 176 | 4 / 8 | GuardLongJumpTargetTable |
| 116 / 184 | 4 / 8 | GuardLongJumpTargetCount |

(Remaining fields: ProcessAffinityMask, ProcessHeapFlags, CSDVersion, DependentLoadFlags, EditList, LockPrefixTable, MaximumAllocationSize, VirtualMemoryThreshold, SEHandlerTable/Count (x86), see pe-format.)

- The pe-format page does NOT list CHPEMetadataPointer or DynamicValueRelocTable. Their ARM64 offsets and layout are UNVERIFIED.
- GuardFlags (pe-format):
  - IMAGE_GUARD_CF_INSTRUMENTED 0x00000100
  - IMAGE_GUARD_CFW_INSTRUMENTED 0x00000200
  - IMAGE_GUARD_CF_FUNCTION_TABLE_PRESENT 0x00000400
  - IMAGE_GUARD_SECURITY_COOKIE_UNUSED 0x00000800
  - IMAGE_GUARD_PROTECT_DELAYLOAD_IAT 0x00001000
  - IMAGE_GUARD_DELAYLOAD_IAT_IN_ITS_OWN_SECTION 0x00002000
  - IMAGE_GUARD_CF_EXPORT_SUPPRESSION_INFO_PRESENT 0x00004000
  - IMAGE_GUARD_CF_ENABLE_EXPORT_SUPPRESSION 0x00008000
  - IMAGE_GUARD_CF_LONGJUMP_TABLE_PRESENT 0x00010000
  - IMAGE_GUARD_CF_FUNCTION_TABLE_SIZE_MASK 0xF0000000 (extra bytes per entry), SHIFT 28
- Load config size must match the structure version. The page gives 64 for x86 only. The PE32+ value is UNVERIFIED.
- Community (Denuvo DVRT page, undated, x64-focused): load config holds DynamicValueRelocTableOffset (uint32) and DynamicValueRelocTableSection (uint16); table header = Version (uint32, only 1 defined) and Size (uint32). Entry types 3, 4, 5 are x64 control-transfer types. No ARM64 layout.

## 13. Debug directory (dir 6)

Entry = 28 bytes: Characteristics (0), TimeDateStamp (4), MajorVersion (8), MinorVersion (10), Type (12), SizeOfData (16), AddressOfRawData (20, RVA, 0 if unmapped), PointerToRawData (24).
- Types: UNKNOWN 0, COFF 1, CODEVIEW 2, FPO 3, MISC 4, EXCEPTION 5 (copy of .pdata), FIXUP 6 (reserved), OMAP_TO_SRC 7, OMAP_FROM_SRC 8, BORLAND 9, RESERVED10 10, CLSID 11, REPRO 16 (deterministic build), 17 and 19 ("Undefined" in table), EX_DLLCHARACTERISTICS 20.
- Type 20 bits: EX_CET_COMPAT 0x0001; EX_FORWARD_CFI_COMPAT 0x0040 (page: "not used by Windows").
- Loader needs no debug data to run.

## 14. Certificate table (dir 4) and Authenticode

- The first field is a FILE POINTER, not an RVA. Certificates are not mapped into memory.
- Authenticode hash excludes: CheckSum, the Certificate Table entry, and the certificate data. Bytes past the last section are not hashed.
- Certificate alignment (8 bytes): UNVERIFIED (not in fetched text).

## 15. Other notes

- Resource tree: 3 levels (Type, Name, Language). Strings Unicode, word-aligned. High bit 1 of an entry = subdirectory.
- Little-endian only on ARM64 Windows; x18 = platform register; stack 16-byte aligned; x29 must point to previous {x29, x30} pair (arm64-windows-abi-conventions).
- TLS callbacks vs DllMain ordering on Windows: UNVERIFIED.
- ARM64EC/ARM64X internals (thunks, entry/exit points, CHPE metadata) are not covered beyond the machine and interop facts above.

## Unverified

- ARM64 page size.
- Whether ARM64 images use only DIR64 among base relocation types.
- On-disk machine value of an ARM64X image (0xAA64 vs 0xA64E); doc conflict.
- CHPEMetadataPointer and DynamicValueRelocTable offsets and ARM64 layout.
- ARM64 dynamic value relocation (DVRT) layout (only x64/community docs read).
- GUARD_CF / NX_COMPAT requirement for ARM64.
- PE32+ load config size value.
- Numeric IMAGE_SUBSYSTEM_* values.
- Bound import format for ARM64.
- Certificate blob alignment.
- TLS callbacks vs DllMain order.
- LLVM COFF.h ARM64X constants: only a search snippet was seen, no page opened. No claim made.

## Sources

| Title | URL | Page date | What it gave |
|---|---|---|---|
| PE Format (Microsoft Learn) | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | ms.date 2026-09-10, updated 2026-09-10 (fetch metadata) | Machine values; optional header offsets; DllCharacteristics; data directory order; IMAGE_SCN_*; alignment rules; base reloc types (DIR64=10); import/ILT; delay-load (dlattrRva 0x1); exports; TLS; load config and GuardFlags; debug types; COFF ARM64 relocs; Authenticode exclusions. No ARM64 .pdata or ARM64 load-config fields. |
| /DYNAMICBASE (Microsoft Learn, MSVC) | https://learn.microsoft.com/en-us/cpp/build/reference/dynamicbase-use-address-space-layout-randomization | 2022-05-05 | ASLR cannot be disabled on ARM, ARM64, ARM64EC. |
| /guard (Control Flow Guard) (Microsoft Learn, MSVC) | https://learn.microsoft.com/en-us/cpp/build/reference/guard-enable-control-flow-guard | 2025-02-24 | /guard:cf needs /GUARD:CF and /DYNAMICBASE; CFG binaries show "Guard", "CF Instrumented", "FID table present". No ARM64 text. |
| Arm64 exception handling (Microsoft Learn, MSVC) | https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling | 2026-10-14, updated 2026-10-15 | ARM64 .pdata = 8 bytes; Flag bits; .xdata header; unwind codes; leaf functions need no .pdata. |
| Overview of ARM64 ABI conventions (Microsoft Learn, MSVC) | https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions | 2025-04-08, updated 2025-11-05 | Little-endian; x18; x29 frame chain; 16-byte stack; RtlAddFunctionTable for dynamic code; global alignment table. No page size. |
| Arm64EC for Windows 11 apps on Arm (Microsoft Learn) | https://learn.microsoft.com/en-us/windows/arm/arm64ec | 2026-03-24, updated 2026-03-25 | Interop table; "8664 (x64) (ARM64X)" and "AA64 (ARM64) (ARM64X)" on final images; 0xA641 is OBJ-only, "not a valid final PE machine type". |
| Arm64X PE Files (Microsoft Learn) | https://learn.microsoft.com/en-us/windows/arm/arm64x-pe | 2025-11-06, updated 2025-11-07 | Arm64X = one file with Arm64 and Arm64EC code; appears as Arm64 by default. No hex values. |
| Rust `object` crate pe.rs, vendored in Rust toolchain (third-party implementation) | https://android.googlesource.com/toolchain/rustc/+/ee32a8b31351dab7161ea2edd877e46fc49c72d0/vendor/object/src/pe.rs | Not shown (pinned commit) | Cross-check: ARM64 0xAA64, ARM64EC 0xA641, DIR64 = 10, DLLCHARACTERISTICS and IMAGE_SCN_* values. No ARM64X constant. Community. |
| Denuvo DVRT details (Denuvo Anti-Cheat blog) | https://denuvosoftwaresolutions.github.io/DVRT/dvrt | Not shown | Community. Load config DVRT fields, table version 1, x64 entry types 3/4/5. No ARM64 layout. |
| CrowdStrike blog, "Solving Intractable Performance Problems Through Vertical Engineering" | https://www.crowdstrike.com/en-us/blog/owning-image-object-file-format-compiler-toolchain-operating-system-solving-intractable-performance-problems-vertical-engineering/ | 2016-05-06 (per fetch) | Vendor. Load config extended with DynamicValueRelocTable (x64 kernel). Not ARM64. |
