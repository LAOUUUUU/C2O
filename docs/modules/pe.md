# PE32+ parser and the ARM64 PE test kit (W0)

The first piece of the Windows track
([research/windows-track/RESEARCH.md](../../research/windows-track/RESEARCH.md),
milestone W0). See [decision 007](../decisions/007-pe-parser-and-test-kit.md)
for the why. Nothing here runs Windows programs yet: W0 reads them. W1 maps
and runs them through our own ntdll.

## What W0 adds
- **A pure PE32+ parser for ARM64** (`packs/windows/common/pe.c`, `pe.h`).
  It will be compiled into both halves of the Windows Support pack: the
  kernel module (which maps `.exe`/`.dll` files into a process, so it must
  survive hostile files) and our ntdll (which links them). No allocation, no
  library calls, explicit little-endian loads at checked offsets.
- **A test kit** (`tools/win/`, `mk/win.mk`) that builds ARM64 Windows
  programs and DLLs with clang and lld-link and **no Microsoft headers or
  libraries**: our own startup object, `__chkstk`, a placeholder delay-load
  helper, and import libraries made from `.def` files.
- **`test_pe`**: hand-built images for every rule, the kit's real programs
  checked against `llvm-readobj` (an independent PE reader), and 300,000
  mutated images under ASan/UBSan.

## The parser
Two views of an image:
- the **file** (bytes on disk): `pe_probe` and `pe_parse` read it;
- the **image view**: the file laid out at its RVAs, exactly SizeOfImage
  bytes (headers at 0, each section's raw data at its VirtualAddress, zero
  elsewhere). `pe_map` builds one; the kernel will build the same thing page
  by page. Everything after mapping works on a view.

| Function | What it does |
|---|---|
| `pe_probe(head, len)` | 1 for `MZ` and a plausible `e_lfanew` (64..64 KiB, 4-aligned) in the first 64 bytes. The `PE\0\0` header may lie beyond the 256-byte binfmt probe window, so everything else is `pe_parse`'s job. |
| `pe_parse(file, len, img)` | Reads and checks the headers and section table into `struct pe_image` (below). |
| `pe_map(file, len, img, view, view_len)` | Lays the file out as an image view; re-checks the image struct and every copy against `len` and `view_len` first, so nothing is written on an error. |
| `pe_parse_head(head, head_len, file_len, img)` | W2. `pe_parse` with only the file's first `head_len` bytes in hand: the headers must lie inside them; section data and certificates are checked against `file_len`. The kernel maps DLLs from the first page this way, without reading the file whole. |
| `pe_relocate(view, len, img, new_base)` | Adds `new_base - image_base` to every DIR64 field. Checks the whole table first (a relocation may not target the table itself): on an error the view is unchanged. |
| `pe_reloc_begin(table, len, img, it)`, `pe_reloc_next(it, &rva)` | W2. The same rules on a copy of the relocation table alone: `begin` checks it whole, `next` gives each DIR64 field's RVA. For callers that patch an image they can't hold whole (the kernel's exec fixup and map-image call). |
| `pe_movable(img)` | W2. 1 if the image may go elsewhere than its `ImageBase`: not `RELOCS_STRIPPED`, and base relocations or `DYNAMIC_BASE`. |
| `pe_import_dll` / `pe_delay_dll` / `pe_import_sym` | Walk import and delay-load descriptors and their symbols by index (0, 1, ... until `PE_END`): DLL name, lookup table, IAT slot, by name (with hint) or by ordinal. |
| `pe_exports`, `pe_export_by_ordinal`, `pe_export_by_name`, `pe_export_name` | The export table: by ordinal, by name (the hint first, then a binary search of the sorted name table), and in name order; forwarders (`DLL.name`, `DLL.#n`) come back as strings. |
| `pe_tls`, `pe_tls_callback` | The TLS directory (its VAs turned into RVAs for the base the image sits at, and since W2 the alignment its Characteristics state, 15 refused) and its NULL-terminated callback list. |
| `pe_pdata_count`, `pe_pdata_entry`, `pe_pdata_find` | ARM64 `.pdata`: the 8-byte entries decoded (packed, `.xdata`, fragment, link record) and the function containing an address (a link record resolves to its parent). |

Every output struct is all zero unless the call returned `PE_OK`. Walkers
are constant time per call (walk `idx` = 0, 1, ... and stop at the first
`PE_END`), so a hostile table can't make the kernel loop quadratically, and
they re-check every table read against the view, so a struct from the wrong
view gives an error, never a read outside it. Names and forwarders point
into the view: a caller whose view the program can write copies them first.

### The rules `pe_parse` enforces
Everything the mapper and loader rely on, so they don't re-check it:
- `MZ`, `e_lfanew` 64..64 KiB and 4-aligned, `PE\0\0`, machine **0xAA64**
  (x64 and ARM64EC, which lld-link writes as 0x8664, are refused until the
  translator), PE32+ magic `0x20B`, the executable flag.
- Optional header: big enough for its directories; at most the 16 defined
  directories; SectionAlignment a power of 2 **at least 4 KiB** (we map with
  page protections); FileAlignment a power of 2 in 512..64 KiB and no larger
  than SectionAlignment; ImageBase a multiple of 64 KiB, base + size not
  wrapping; SizeOfImage section-aligned, at most 1 GiB; SizeOfHeaders
  covering the section table, file-aligned, inside the file. A stack or heap
  commit larger than its reserve is clamped to it.
- Sections: 1 to 96 (the Windows loader's limit); each section-aligned,
  ascending, **never sharing a page** with the headers or the section before
  (Microsoft asks for adjacent; gaps are allowed), inside SizeOfImage; a zero
  VirtualSize means the raw size; the bytes copied from the file
  (min(raw, virtual)) file-aligned and inside the file; **never both writable
  and executable**.
- The entry point in an executable section (only a DLL may have none).
- Every data directory inside the image; the certificate table (a file
  range) inside the file; size 0 means absent.

### The walkers' rules
- Names are non-empty, NUL-terminated inside the view and shorter than
  4,096 bytes; pointers returned always point into the view.
- Import lookup entries: by ordinal, bits 16-62 zero (the spec's text says
  "62-15", which would leave only 15 bits for a 16-bit ordinal); by name,
  bits 31-62 zero. Delay-load descriptors must be RVA-based (attributes
  exactly 1) with a name, handle slot, IAT and name table.
- Exports: at most 65,536 address-table slots (name ordinals are 16-bit);
  each table inside the view; a forwarder lies inside the export directory,
  ends inside it and contains a dot; a name pointing at an empty slot is an
  error.
- TLS: the template, index slot and callback array are VAs inside the image
  at the given base (a template of start = end = 0 means none: a directory
  with only callbacks); template plus zero fill at most 1 GiB; each callback
  is code (in an executable section); a callback list that runs off the
  image before its NULL is an error.
- Relocations: blocks of at least 8 bytes, multiples of 4, tiling the
  directory exactly; only DIR64 (10) and ABSOLUTE padding (0) (no other type
  appears in ARM64 images); every target inside the image and outside the
  relocation table itself (the apply pass re-reads it); new bases 64 KiB
  aligned; an image whose relocations were stripped
  (IMAGE_FILE_RELOCS_STRIPPED) doesn't move, while one that simply needs none
  moves as it is.
- `.pdata`: whole 8-byte entries; `.xdata` inside the view; a link record's
  parent is an entry of the same table and not a link itself. A link record
  has no length, so any address from the island to the next entry resolves
  to the parent.

## The test kit
`make win-kit` (and `make test-host`, which needs it) builds into
`build/win/`:

| File | What it is |
|---|---|
| `c2o-crt0.lib` | `crt0.c` (`mainCRTStartup` → `main` → ntdll's `RtlExitUserProcess`), `tls.c` (`_tls_used`, the `.tls` and `.CRT$XL*` brackets, `_tls_index`: pulled in by programs and DLLs with TLS; split out in W2 so DLLs needn't take `mainCRTStartup`), `chkstk.S`, `delayhelper.c` (`__delayLoadHelper2`, which since W2 calls our ntdll's `C2oLdrResolveDelayImport`). |
| `ntdll.lib` | Import library from `tools/win/def/ntdll.def` (W0's programs; W1/W2 programs link our ntdll's own import library). |
| `hello.exe` | Imports by name and ordinal, a delay-loaded DLL, a TLS variable and callback, relocated pointers, a 20 KB frame (`__chkstk`), `.pdata`. |
| `hello-align.exe`, `hello-stub.exe` | The same program with Microsoft-style alignment (4 KiB in the file, 64 KiB in memory) and with a 512-byte DOS stub (the PE header past the 256-byte probe window). |
| `testdll.dll` | Named, ordinal-only (`@7 NONAME`), data and forwarder (`td_exit = ntdll.NtTerminateProcess`) exports, an entry point, a relocation. |
| `delaydll.dll` | The delay-loaded DLL. |
| `hybrid-x.dll`, `hybrid-ec.dll` | One source built as ARM64X (machine 0xAA64, ARM64 + ARM64EC code; parsed as plain ARM64) and as ARM64EC (lld-link writes machine 0x8664; refused). |
| `*.facts` | `tools/win/readobj_facts.py`: what `llvm-readobj` sees in each file, as plain lines. |
| `pe-kernel.ok`, `pe-windows.ok` | `pe.c` compiled with the kernel's flags and for the Windows target, with `llvm-nm -u` showing no undefined symbol (so no hidden `memset`/`memcpy`). |

Build facts found on the way (also in
[the toolchain probe notes](../../research/windows-track/EXTERNAL-toolchain-probe.md)):
`-ffreestanding` turns off unwind tables, so the kit passes
`-fasynchronous-unwind-tables` (`.pdata`/`.xdata`, which SEH needs);
`/nodefaultlib` leaves `_tls_used`, `__chkstk` and `__delayLoadHelper2` to
us; lld-link's ARM64EC/ARM64X links want `_load_config_used` and
`__chpe_metadata` (a CRT's) and `__os_arm64x_dispatch_ret` (an OS
library's): the hybrid fixtures get a null stub and no load config, so
they are not complete ARM64X images (no CHPE metadata, no ARM64X dynamic
relocations).

## Tests
`test_pe` (in `make test-host`):
- Probe and parse: the hand-built image's every field; each header,
  section, entry-point and directory rule refused with its own error code; accepted corner cases (VirtualSize 0, gaps, `.bss` with no raw
  data, DLLs with no entry point, bound imports in the headers).
- Map: headers, sections, zero fill, nothing written past the view or on
  an error, a short file refused.
- Relocate: up and down, no move, the 64 KiB rule, every malformed block,
  errors leaving the view unchanged, images with no or stripped relocations.
- Imports, delay-load, exports, TLS, `.pdata`: good tables and each kind of
  damage (names off the end or too long, reserved bits, forwarders, hints,
  binary search, wrong bases, callbacks outside code, link records).
- **Oracle:** for each of the six kit files, our parser's facts must equal
  `llvm-readobj`'s, line by line: headers, directories, sections (with
  file offsets), each DLL's lookup table and IAT, imports with hints,
  delay-load handle/IAT/name tables, exports and forwarders, TLS, `.pdata`
  functions (length and packed / fragment / `.xdata`), and the relocations,
  found by mapping the image again 64 KiB higher and seeing which fields
  moved.
- **Review fixes** (W0's Sonnet review): `pe_map` with a tampered image
  struct, a relocation aimed at its own table, outputs zeroed after every
  error, clamped commits, a TLS directory with no template, headers
  reaching into the first section, the 65,536-slot export cap, an
  ordinal-only delay import, ordinal base 0, an unsorted name table, export
  calls given a struct from elsewhere, and a million-entry import table and
  callback list each walked in constant time per entry (0.03 s).
- **Fuzz:** 300,000 mutated images (the six hand-built kinds and the four
  real files; bit flips, random bytes, interesting 32-bit values,
  truncation) in exact-size buffers under ASan/UBSan. Every accepted image
  is re-checked against the rules above by independent code, then mapped
  and walked (imports, exports by name and ordinal, TLS, `.pdata` lookups,
  relocation to a random 64 KiB-aligned base and back to the same bytes).
  Edits fall half in the headers and first pages, half anywhere. Then
  20,000 rounds of random image, import, export and TLS structs handed to
  `pe_map` and every walker.
- Mutation checks: see [docs/state.md](../state.md) (W0).

## Not yet
The load configuration directory (security cookie, CFG tables, CHPE
metadata, ARM64X dynamic relocations), resources (`.rsrc`), the debug
directory and certificates are not read. `__chkstk` is assembled but runs
only from W1 on.
