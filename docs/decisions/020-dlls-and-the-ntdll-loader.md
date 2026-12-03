# 020: DLLs: the kernel maps images, our ntdll links them

**Date:** 2026-12-01 · **Status:** accepted (W2)

Builds on [014](014-nt-personality-w1.md) (W1) and the user address space of
[010](010-user-vm.md). Plan: the W2 section of
[research/windows-track/RESEARCH.md](../../research/windows-track/RESEARCH.md);
sources in [EXTERNAL-loader-dllmain.md](../../research/windows-track/EXTERNAL-loader-dllmain.md)
and [EXTERNAL-w2-loader-vm.md](../../research/windows-track/EXTERNAL-w2-loader-vm.md).
Module page: [nt.md](../modules/nt.md).

## Decision
- **A private "map image" call** (`NTC_MAP_IMAGE`, only our ntdll uses it):
  ntdll passes a C2O path; the `nt` module opens it in the calling process,
  parses only the first page in kernel memory (`pe_parse_head`), reserves
  `SizeOfImage` at the image's base (or, when that is taken and the image
  may move, where the kernel finds room, 64 KiB aligned), commits it all
  read-write, reads the headers and each section straight from the file
  into place, relocates one field at a time from a **kernel copy** of the
  relocation table (`pe_reloc_begin`/`next`), writes the real base into the
  header's `ImageBase`, then sets each page's final protection (headers and
  gaps read-only, sections as their flags say). Code becomes executable
  only through `protect`, which cleans the caches; never W+X. Only DLLs
  (`IMAGE_FILE_DLL`); headers within one page; on any error nothing stays
  mapped. The image becomes a `MEM_IMAGE` allocation that
  `NtUnmapViewOfSection` takes away.
- **One movability rule** (`pe_movable`, for exec and DLLs alike): an image
  may move unless `IMAGE_FILE_RELOCS_STRIPPED`, when it has base relocations
  or says `DYNAMIC_BASE` with none (then nothing needs fixing). W1's rule
  (relocations required) refused our own pointer-free test DLLs; the
  damaged W1 image that must not move now also has `DYNAMIC_BASE` cleared.
- **Exec relocates the same way**: the `pe` format's fixup walks a copy of
  the table and patches fields with `exec_read`/`exec_write`; the 4 MiB
  whole-image copy is gone, and the header's `ImageBase` is updated.
- **VirtualAlloc-style memory**: `NtAllocateVirtualMemory`,
  `NtFreeVirtualMemory`, `NtProtectVirtualMemory`, `NtQueryVirtualMemory`
  (`MemoryBasicInformation`) on K8's `vm_*` services, with Windows' rules:
  reservations start on 64 KiB, commits on pages; commit only inside a
  reservation (or with no address: reserve and commit); committing again
  keeps contents and protection; release only at the base with size 0;
  decommit with size 0 up to the reservation's end; protect within one
  allocation (memory the kernel mapped outside any, like the stack, too). `PAGE_EXECUTE_READWRITE`
  and write-copy are refused (`STATUS_INVALID_PAGE_PROTECTION`);
  `PAGE_EXECUTE` gives execute-read. The module keeps each process's
  allocations (reservations and images, sorted, at most 65,536) to answer
  `AllocationBase`/`Type` and to check release and decommit. The program
  and ntdll are pinned images.
- **The pure parts are host code**: `nt_vm.c` runs against a function
  table (`struct nt_vm_ops`: the service table's `vm_*`, uaccess and
  `kmalloc`), so the host test drives the same code against a page model.
- **ntdll binds every import, including the program's** (W1 note 1). It
  opens one page at a time read-write with `NtProtectVirtualMemory`,
  writes slots and TLS indexes, and gives the page its protection back
  before moving on.
- **Load operations are transactions**: everything one `LdrLoadDll`,
  process start, delay-load or forwarder lookup maps is "new" until it is
  bound, given TLS and attached; on any failure the new modules are
  detached (those whose `DllMain` ran, in reverse), the edges to them
  dropped and the images unmapped, and older modules are as they were.
- **Order**: `DLL_PROCESS_ATTACH` dependencies first (a depth-first walk;
  a cycle is cut where the walk meets it), each module's TLS callbacks
  before its `DllMain`, the program's TLS callbacks last;
  `DLL_PROCESS_DETACH` in reverse (the program's callbacks first) through
  `RtlExitUserProcess`, which our CRT's exit calls; `NtTerminateProcess`
  skips it, as on Windows. `lpReserved` is non-NULL at start and exit,
  NULL for dynamic loads and `LdrUnloadDll`. A `DllMain` returning FALSE
  fails the load with `STATUS_DLL_INIT_FAILED` (it gets
  `DLL_PROCESS_DETACH` first); at start the process ends.
- **Reference counts**: explicit loads plus one per depending module.
  `LdrUnloadDll` drops only what `LdrLoadDll` counted, so a DLL the program
  or another DLL imports can't be unloaded under it. Unloading to zero
  detaches and releases dependencies. A cycle keeps its
  own counts up and stays loaded until the process ends (W2 limit).
- **Search order** (no current folder, no `PATH` yet): an API set name
  goes to its host; a loaded module of that name is used, whatever folder
  it came from; known DLLs (the pack's: `ntdll.dll`) only from System32;
  then the program's folder and System32 by default, or the
  `LOAD_LIBRARY_SEARCH_*` folders (DLL load dir, application, user dirs
  from `LdrAddDllDirectory`, System32) when flags or
  `LdrSetDefaultDllDirectories` say so, or the caller's own `;`-list.
  **System32 is the pack's `lib` folder** (`/packs/windows-support/lib`)
  until the `C:` mount exists (W3). Each folder is tried with the name as
  asked, then folded to lower case (the VFS is case-sensitive until KP6).
- **Our `LdrLoadDll` convention**: a first argument under 0x10000 is
  `LoadLibraryEx`'s search flags (what our kernel32 will pass); a pointer
  is a `;`-separated folder list.
- **API sets: our own table and matching rule** (Microsoft documents the
  idea, not the schema): names starting `api-`/`ext-`, compared without
  case and `.dll`, the last `-<n>` (minor version) ignored. W2's table holds
  only our test contract; hosts arrive with their DLLs (kernelbase, W3).
- **TLS**: every module with a TLS directory (start-up or later) gets the
  lowest free slot (1,024) and its own block (a page-aligned allocation,
  which covers any alignment the directory can state); `TEB+0x58` points
  at the slot array. W1's 16 KiB limit is gone.
- **Delay-loads**: our crt0's `__delayLoadHelper2` calls ntdll's
  `C2oLdrResolveDelayImport`, which checks the descriptor and slot against
  the image's delay-load directory, loads the DLL once (its handle slot),
  resolves and fills the slot. A failure ends the process with the
  loader's status and a message (exceptions are W4).
- **Missing pieces end the program before `main`** with Windows' status
  and one line on standard error naming it:
  `ntdll: PROGRAM: w2d.dll!d_nope: no such entry point (0xC0000139)`.
  The shell sees the low byte (DLL not found 53, entry point 57, ordinal
  56, init failed 66, bad image 123).
- **NT call numbers 4-9**, `NT_ABI_VERSION` 2 (private to the pack).
  No native syscalls and no kernel files changed.

## Why
- The plan's split (decision 014): the kernel maps and protects, ntdll
  links. Reading sections straight from the file and relocating per field
  keeps big DLLs out of kernel memory (KP1's "map a file image without
  reading it whole").
- One copy of the relocation table, parsed once, means a program changing
  its own pages while the kernel works can only hurt itself.
- Transactions make every failure path the same path, which the boot cases
  and the host fuzz exercise.

## Consequences
- Known incompatibilities: no current-folder or `PATH` search; Windows
  paths (`C:\`) arrive with W3's translation; ASCII-only case folding;
  cycles never unload; `PAGE_GUARD` through `NtProtectVirtualMemory` isn't
  supported (`STATUS_NOT_SUPPORTED`: the service table has no way to make
  committed pages guard pages); the loader lock spins (threads are W4).
- `STATUS_NOT_MAPPED_VIEW` (0xC0000019) and `STATUS_INVALID_PARAMETER_3..5`
  are taken from [MS-ERREF]'s sequence without a page read in this run
  (`_1` = 0xC00000EF and `_2`/`_6` were read; the host test checks them).
- Clean room: the `LDR_DATA_TABLE_ENTRY` offsets past the published
  struct, the `PEB_LDR_DATA` list heads other than `InMemoryOrderModuleList`,
  and the `Ldr*`/`NtProtectVirtualMemory` parameter lists are ABI facts
  from [community] sources (Geoff Chappell, ntdoc), marked so in the code
  and each checked by a static assert or a boot case; the private fields
  of our records carry our own names. No reimplementation's source was read.
- A program can make ntdll's code writable and executable again with
  its own SVCs in it: the "SVCs only from ntdll" check (decision 014) is
  about compatibility, not a security boundary; every NT call checks its
  arguments as if called directly.
- New threads (W4) must get `DLL_THREAD_ATTACH` and their own TLS blocks
  for every slot, and the module's per-process allocation list needs a lock
  of its own once a process has threads (K9 locked the kernel's address
  space, not this list; the memory calls' two-pass commit and their
  write-backs assume one thread). K9's interface for W4 is in the
  coordinator's shared note `k9-interface.md`.
