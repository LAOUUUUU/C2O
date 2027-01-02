# The NT personality and our ntdll (W1, W2)

Milestones W1 and W2 of the Windows track
([research/windows-track/RESEARCH.md](../../research/windows-track/RESEARCH.md)):
ARM64 console `.exe` files built with clang and lld-link run on C2O through
the signed Windows Support pack (W1), and load DLLs, at start and at run
time (W2). Why: [decision 014](../decisions/014-nt-personality-w1.md) (W1)
and [decision 020](../decisions/020-dlls-and-the-ntdll-loader.md) (W2); the
PE parser underneath is [pe.md](pe.md) (W0); the kernel hooks it uses are
[exec.md](exec.md) (K8 part a) and [user-vm.md](user-vm.md) (K8 part b).

```
hub install /share/packs/windows-support.c2pack
/share/win/w1/w1-hello.exe      -> win: hello from an ARM64 .exe
/share/win/w2/w2-load.exe       -> DllMain of five DLLs, dependencies first
```

## The pack
`windows-support.c2pack` (`mk/win.mk`, `--api 2`, signed with the dev key)
holds two files:
- `nt.o`: the kernel module, one relocatable object linked from
  `packs/windows/nt/nt_module.c`, `nt_image.c`, `nt_vm.c` and
  `packs/windows/common/pe.c`.
  It registers the `pe` binary format and the `nt` personality.
- `lib/ntdll.dll`: our ntdll (`packs/windows/ntdll/`), installed as
  `/packs/windows-support/lib/ntdll.dll`.

Removing the pack (`hub remove windows-support`) unregisters both; `.exe`
files are then "not a program C2O can run" again.

## Starting a program
1. **Load** (`pe_fmt_load`): `pe_parse` checks the file (every W0 rule);
   the image becomes one read-only segment for the headers and one per
   section (R, RW or RX; a section both writable and executable was already
   refused). Headers over one page are refused (ntdll and `exec_setup` read
   them as one page). Movable, in 64 KiB steps, only if it has base
   relocations to apply (not `IMAGE_FILE_RELOCS_STRIPPED`, a non-empty
   relocation directory); otherwise it runs at its own base or not at all.
   Stack size from `SizeOfStackReserve`, capped at 1 MiB (set before K8 part
   b's demand paging landed; not raised yet). The module is built with the
   kernel's flags (`MODFLAGS`), so with `-mbranch-protection=pac-ret` like
   the kernel. A DLL with no entry point
   (ntdll) gets its first code section as a nominal entry for the kernel's
   check.
2. **Fixup** (`pe_fmt_fixup`, only when the kernel placed the image
   elsewhere): copy the relocation table out of the mapped image, check it
   whole (`pe_reloc_begin`), add the slide to each field
   (`pe_reloc_next`, `exec_read`/`exec_write`), and write the new base into
   the header's `ImageBase`. No copy of the whole image (W1's 4 MiB limit
   is gone). Movable by `pe_movable`: not `RELOCS_STRIPPED`, and
   relocations or `DYNAMIC_BASE`.
3. **`exec_setup`** (`nt_exec_setup`):
   - load ntdll with `exec_load_image`, asking for its own base 0x180000000
     (it moves when the program is there);
   - read ntdll back (`read_view`), find its `C2oLdrStart` export
     (`nt_entry`, must be in code): the thread starts there;
   - note ntdll's code range (the lowest to the highest executable section)
     in the process's private data;
   - record the program and ntdll as pinned `MEM_IMAGE` allocations;
   - map and fill the PEB/TEB/parameters block (below).
   The program's imports are **not** bound here any more (W2): ntdll does it.
4. **`build_stack`**: sp = the stack top (16-aligned), x0 = the PEB. No
   argument block on the stack: the command line is in the parameters.
5. **`thread_start`**: x18 = the TEB. TPIDRRO_EL0 = the CPU number.
6. **`C2oLdrStart(peb)`** in ntdll (W2's loader, `packs/windows/ntdll/ldr.c`):
   check the stack is 16-byte aligned, point `PEB.Ldr` at our
   `PEB_LDR_DATA`, make the TLS slot array (`TEB+0x58`), make records for
   the program and ntdll, then load the program's imports as one operation
   (below), attach everything, call the program's entry with the PEB, and
   end through `RtlExitUserProcess` with its value. ntdll calls its start
   step through a pointer in writable data, so ntdll always has a base
   relocation and every moved-ntdll start proves relocations were applied.

## DLLs (W2)
**Mapping** (kernel, `NTC_MAP_IMAGE`, `nt_vm.c: nt_map_image`): ntdll passes
a C2O path. The module opens the file in the calling process (native
`open`/`seek`/`read` through `svc_native`), reads the first page through a
scratch page into kernel memory and parses only that (`pe_parse_head`):
a PE32+ ARM64 DLL whose headers fit in a page. It reserves `SizeOfImage`
at the DLL's base (`NOREPLACE`), or anywhere 64 KiB-aligned if that is
taken and `pe_movable`, else `STATUS_CONFLICTING_ADDRESSES`; commits it all
read-write; reads the headers and each section's raw data from the file
into place; relocates from a kernel copy of the table (at most 4 MiB) one
field at a time and writes the real `ImageBase`; then protects the whole
image read-only and each section to its flags (code becomes executable
through `protect`, which cleans the caches). The out pointers are checked
writable before anything is mapped; every error unmaps what was made.

**Linking** (ntdll, `ldr.c` + the pure `ldr_core.c`):
- *One operation at a time* under the loader lock (recursive, by thread
  id): everything mapped by one `LdrLoadDll`, the start, a delay-load or a
  forwarder `LdrGetProcedureAddress` is new until it is bound, given TLS and
  attached; a failure rolls all of it back (detach those whose `DllMain`
  ran, drop edges, unmap).
- *Names*: `.dll` appended when the base name has no extension, one
  trailing `.` removed; compared without (ASCII) case. A loaded module of
  that name is reused, whatever folder it came from; a path is used as it is.
- *API sets*: `api-*`/`ext-*` names go to their host from ntdll's table,
  matched without case, `.dll` and the last `-<n>`; no host: DLL not found.
- *Search*: known DLLs (`ntdll.dll`) only from System32; else the caller's
  `;`-list, or the `LOAD_LIBRARY_SEARCH_*` folders (DLL load dir,
  application, `LdrAddDllDirectory` folders, System32) from the call or
  `LdrSetDefaultDllDirectories`, or by default the program's folder then
  System32 (= `/packs/windows-support/lib` until W3's `C:`). Each folder is
  tried with the name as asked, then in lower case.
- *Binding* (`ldr_bind`): descriptors as far as the import directory's size
  says, by name (hint first), hint or ordinal; forwarders `DLL.name` and
  `DLL.#n` followed (at most 16 hops, each target loaded as a dependency of
  the forwarding DLL); at most 65,536 slots per module. Slots are written by
  opening one page at a time read-write (`NtProtectVirtualMemory`) and
  giving it its protection back before the next.
- *TLS*: every module with a TLS directory gets the lowest free of 1,024
  slots, its own page-aligned block (template + zero fill), its index
  written at `AddressOfIndex`.
- *Attach*: depth first, dependencies before dependants (a cycle is cut
  where the walk meets it again), each module's TLS callbacks then its
  `DllMain(DLL_PROCESS_ATTACH)`; `lpReserved` non-NULL at start, NULL later;
  the program's own TLS callbacks last. `FALSE` fails the operation with
  `STATUS_DLL_INIT_FAILED` after a `DLL_PROCESS_DETACH`.
- *Lists*: `PEB_LDR_DATA` (in-load, in-memory, in-initialisation order)
  of `LDR_DATA_TABLE_ENTRY` records (`DllBase`, `EntryPoint`,
  `SizeOfImage`, `FullDllName` = the C2O path, `BaseDllName`, `TlsIndex`);
  the program first, then ntdll.
- *Unload*: `LdrUnloadDll` drops one of the module's explicit loads (a
  module only imported by others isn't touched); the count (explicit
  loads + depending modules) at zero: `DLL_PROCESS_DETACH` (`lpReserved` NULL), its
  dependencies released, TLS freed, unmapped. A cycle stays loaded.
- *Exit*: `RtlExitUserProcess(status)` (our crt0's `mainCRTStartup` and
  `C2oLdrStart` end through it) detaches in reverse: the program's TLS
  callbacks, then each DLL, `lpReserved` non-NULL. `NtTerminateProcess`
  doesn't.
- *Delay-loads*: crt0's `__delayLoadHelper2` → `C2oLdrResolveDelayImport`
  (the descriptor and slot checked against the delay directory; the DLL
  loaded once through its handle slot).
- *Failures at start* end the program before `main` with a line on
  standard error and Windows' status, e.g.
  `ntdll: /share/win/w2/w2-missord.exe: w2d.dll!#99: no such ordinal (0xC0000138)`.

**ntdll exports** (W2): `LdrLoadDll(PathOrFlags, Characteristics, Name,
*Handle)`, `LdrUnloadDll`, `LdrGetProcedureAddress(Handle, Name|NULL,
Ordinal, *Address)` (`STATUS_PROCEDURE_NOT_FOUND`/`ORDINAL_NOT_FOUND`;
names keep their case), `LdrGetDllHandle`, `LdrAddDllDirectory`,
`LdrRemoveDllDirectory`, `LdrSetDefaultDllDirectories`,
`RtlExitUserProcess`, `C2oLdrResolveDelayImport`, the memory calls below,
and `memset`/`memcpy`/`memmove` internally (clang emits calls to them).

## Memory calls (W2, `nt_vm.c`)
| Call | W2 behaviour |
|---|---|
| `NtAllocateVirtualMemory(-1, *base, 0, *size, type, protect)` | `MEM_RESERVE` (start down to 64 KiB, end up to a page; at `*base` or anywhere), `MEM_COMMIT` inside one of our reservations (pages already committed keep contents and protection; all or nothing), both, or a commit with no address (reserves too). `PAGE_NOACCESS/READONLY/READWRITE/EXECUTE/EXECUTE_READ` (+`GUARD`, `NOCACHE`, `WRITECOMBINE`); `EXECUTE_READWRITE`, write-copy: `STATUS_INVALID_PAGE_PROTECTION`. Taken: `STATUS_CONFLICTING_ADDRESSES`. |
| `NtFreeVirtualMemory(-1, *base, *size, type)` | `MEM_RELEASE`: the base, size 0 (else `STATUS_FREE_VM_NOT_AT_BASE` / invalid parameter 3); `MEM_DECOMMIT`: a range inside one reservation, size 0 = to its end. Images: invalid parameter 2. |
| `NtProtectVirtualMemory(-1, *base, *size, new, *old)` | committed pages only (`STATUS_NOT_COMMITTED`), inside one allocation (`STATUS_CONFLICTING_ADDRESSES`), page-rounded, the first page's old protection back; never W+X; `PAGE_GUARD`: `STATUS_NOT_SUPPORTED`. |
| `NtQueryVirtualMemory(-1, base, 0, buffer, length, *returned)` | `MEMORY_BASIC_INFORMATION` (48 bytes): the run of pages like the one at `base` inside its allocation; state, protection, `AllocationBase`, `AllocationProtect`, `MEM_PRIVATE`/`MEM_IMAGE`. Other classes: `STATUS_INVALID_INFO_CLASS`. |
| `NtUnmapViewOfSection(-1, base)` | an image the map call made, by its base; the program and ntdll are pinned. |

## The block
One read-write mapping, built by `nt_build_block` (pure, host-tested):

| Offset | What |
|---|---|
| +0x0000 | PEB: `ImageBaseAddress` (+0x10), `ProcessParameters` (+0x20) |
| +0x1000 | TEB, two pages: `NtTib.StackBase`/`StackLimit` (+0x08/+0x10), `Self` (+0x30), `ClientId` (+0x40: the pid, thread 1), `ThreadLocalStoragePointer` (+0x58, ntdll fills it), `ProcessEnvironmentBlock` (+0x60) |
| +0x3000 | `RTL_USER_PROCESS_PARAMETERS` (flags: normalized, the pointers are addresses): `StandardInput/Output/Error` (+0x20/+0x28/+0x30 = handles 0x10/0x14/0x18), `ImagePathName` (+0x60), `CommandLine` (+0x70); then the two strings in UTF-16 |

Offsets are Windows' 64-bit ones, checked by static asserts in
`packs/windows/common/nt_layout.h`. Strings: UTF-8 to UTF-16, invalid or
overlong sequences become U+FFFD; at most 32,766 units each (so
`MaximumLength`, which counts the terminator, fits 16 bits) (the program
is refused with E2BIG past that). The command line: every argument is
quoted when it is empty or has a space, tab or quote. argv[0] follows
Windows' rule for the program name: quotes only group, so quote characters
in it are dropped (they can't be represented). Other arguments escape their
quotes and double the backslashes before a quote, so Microsoft's
"Parsing C command-line arguments" rules give back the same argv.

## Calls (`ntcall.h`)
`svc #0x4E`, number in x8, NTSTATUS in x0 (`NT_ABI_VERSION` 2 since W2). The SVC's address (`elr - 4`)
must lie in ntdll's code range, or the process is killed with
`C2O_STATUS_GATE` (the shell prints "killed (wrong system call gate)"). A
program using the native gate `svc #0xC2` is killed by the kernel's own
gate check.

| # | Call | W1 behaviour |
|---|---|---|
| 0 | `C2oAbiVersion` | `NT_ABI_VERSION` (2) |
| 1 | `NtTerminateProcess(h, status)` | `h` = -1 (the current process) ends it with the 32-bit status (native `wait` sees the low byte); any other handle: `STATUS_INVALID_HANDLE` |
| 2 | `NtWriteFile(h, ..., iosb, buf, len, ...)` | console handles 0x10/0x14/0x18 = fd 0/1/2, through the native write, repeated until all `len` bytes are written (one native write moves at most 64 KiB); the I/O status block is checked before anything is written, then gets the status and the byte count; errors: a bad buffer or block `STATUS_ACCESS_VIOLATION`, a bad descriptor `STATUS_INVALID_HANDLE`, anything else `STATUS_UNSUCCESSFUL` |
| 3 | `NtClose(h)` | console handles: success (nothing to close yet) |
| 4 | `C2oMapImage(path, len, *base, *size)` | W2, private: map a DLL (above) |
| 5 | `NtUnmapViewOfSection` | W2 |
| 6-9 | `NtAllocateVirtualMemory`, `NtFreeVirtualMemory`, `NtProtectVirtualMemory`, `NtQueryVirtualMemory` | W2 (above). Every pointer argument goes through uaccess and is checked writable before anything changes. |
| other | | `STATUS_INVALID_SYSTEM_SERVICE` |

## Tests
- **Host**:
  - `tests/host/test_ntimage.c`: `C2oLdrStart` found in our real ntdll at
    any base, a DLL without it; UTF-16 edge cases; the command line checked
    against our own parser of Microsoft's rules on their five examples and
    20,000 random argument lists; the block layout and the longest strings
    that fit; the damaged images. `nt_image.c` is also compiled with kernel
    flags and must call no library function, and the linked `nt.o` may
    leave only `c2o_services` undefined.
  - `tests/host/test_ntvm.c` (W2, about 1.5 million checks): `nt_vm.c`
    against a page model of the kernel's `vm_*` services (W^X,
    FIXED/NOREPLACE/RESERVE, top-down 64 KiB picks, uaccess honouring EL0
    permissions, `kmalloc(0)` = nothing): the protection table; reserve,
    commit (again: contents kept), protect, decommit, release and query on
    hand-written cases; 30,000 random operations against an independent
    page model of Windows' rules (state, protection, `AllocationBase`, the
    run `RegionSize` covers); out-of-memory at every step leaving nothing
    behind; real DLLs mapped at their base and again (moved), compared byte
    for byte with `pe_map` + `pe_relocate` (and the new `ImageBase`) and
    page by page for protections, including a DLL with no relocations;
    stripped relocations at a taken base refused; 6,000 damaged copies of
    a DLL, each refused with nothing left mapped and no kernel memory held,
    or mapped exactly as the oracle says.
  - `tests/host/test_ldr.c` (W2, about 100,000 checks): names (`.dll`,
    trailing `.`, folders), UTF-8/UTF-16 both ways for every code point
    tested, lone surrogates, the API set rule, forwarder strings; the real
    W2 programs bound against the real DLLs laid out in memory, every slot
    checked against the target's export table; forwarders by name, ordinal,
    two hops and to an API set; a cycle; delay-load slots found from their
    descriptors; every refusal with the name it reports; a forwarder loop;
    a hostile import table (only the descriptors the directory covers,
    refused past 65,536 slots); 30,000 damaged import and export tables
    under ASan.
  - `tests/host/test_pe.c` (W2 additions): `pe_parse_head` agrees with
    `pe_parse` whenever the headers are in hand, and the one-field-at-a-time
    relocation walk gives the same bytes and verdict as `pe_relocate`, on
    300,000 damaged images.
- **Boot** (`tests/boot/cases.d/win.sh`, TCG; also run under HVF):
  - `win-base`: install and remove the pack; its page count is the
    baseline every other case must end with.
  - `win-run` (4 CPUs) and `win-run-1cpu`: hello, exit with `0xC0000005`
    ("exited with 5"), TLS with a callback, a 20,000-byte TLS template
    (refused in W1, works since W2), x18 = TEB across calls and preemption,
    a real 512 KiB stack frame through `__chkstk`.
  - `win-calls`: ntdll moved (`w1-reloc-nt.exe` sits on its base and
    checks where ntdll went), the program moved (`w1-reloc-zero.exe` is
    linked at 0); `w1-calls.exe` checks every call's error answers, the
    I/O status block, a 66,000-byte write, the standard handles, returns
    0x12A from main (the shell must see 42), and prints its image path and
    command line for the case to compare; a write with a bad status block
    must print nothing (checked by its absence) (`one "two three" "" a\\b`).
  - `win-gate`: an SVC #0x4E from the program's own code, below ntdll and
    above it (`w1-gate-high.exe` is linked at 0x200000000), and an SVC
    #0xC2 are all killed; the next program still runs.
  - `win-bad`: a `.exe` before the pack is installed, then damaged images
    refused with "not a program C2O can run" (truncated, a W+X section,
    x64 machine, an unknown relocation type that only shows when the image
    must move, an image that can't move linked where it can't stay), two
    whose imports ntdll can't satisfy (`ntxyz.dll`: exited with 53;
    `NtWriteFilx`: 57, each named on standard error); after `hub remove` a
    `.exe` is refused again.
  - `win-dll` (W2) and `win-dll-1cpu`: `w2-load.exe` pulls in a diamond
    (a → b, c → d), a DLL with static TLS (a 64-byte aligned variable and
    a callback), an ordinal-only and a data import; `DllMain` order d, b,
    c, a, then the TLS DLL's callback and `DllMain`, and the reverse at
    exit, checked line by line; the `PEB_LDR_DATA` list starts with the
    program and ntdll; `w2-fwd.exe` (forwarders by name, ordinal, two hops,
    to an API set with a later minor version), `w2-apiset.exe`,
    `w2-base.exe` (a DLL linked at the program's base must move and its
    pointers follow), `w2-delay.exe` (loaded at the first call, after
    "before").
  - `win-dyn`: `w2-dyn.exe` (load, get by name and ordinal, handles,
    counts: the first unload doesn't detach, the second detaches b then d;
    not found by DLL, name, ordinal, case; `DllMain` FALSE: attach,
    detach, gone; a damaged DLL and an `.exe` refused; dynamic TLS; a
    forwarder through `LdrGetProcedureAddress` loading w2d and freeing it
    with w2fwd; search folders: hidden, `LdrAddDllDirectory` + user-dirs
    flag, a `;`-list, default folders, removed; a cycle), `w2-vm.exe`
    (reserve, commit, touch, query, protect, no W+X, commit outside,
    RW → RX running new code, decommit, release, the program is
    `MEM_IMAGE` and can't be released, bad pointers and handles).
  - `win-dll-bad`: missing DLL (53), name (57), ordinal (56), `DllMain`
    FALSE at start (66), a damaged DLL (123), an API set with no host (53),
    a missing delay-loaded DLL failing only at its first call (53); each
    message checked; `main` never runs.

- **Mutation checks** (`tests/boot/w2_mutate.py`, run in a scratch copy
  with `nice -n 15`): 92 mutants over `pe.c`'s W2 parts, `nt_vm.c`,
  `ldr_core.c`, `ldr.c` and `nt_module.c`; 89 caught, 3 equivalent (the
  64 KiB check on kernel-picked addresses, the map call's early check of
  its out pointers, restoring the outer operation after a nested one:
  each is a second line of defence nothing reaches today).
- **HVF**: `HVF=1 tools/win/boot.sh build/c2o.img` runs the Windows cases
  under Apple's hypervisor on the Mac.

## Limits
- No kernel32 or CRT yet (W3): programs call ntdll themselves.
- One thread (W4): the loader lock spins, new threads get no
  `DLL_THREAD_ATTACH` or TLS blocks yet, guard pages aren't reported.
- DLL search has no current folder and no `PATH`; Windows paths (`C:\`)
  arrive with W3; System32 is the pack's `lib` folder; case folding is
  ASCII on the second try only (the pack's folder is case-sensitive; K10's
  case-insensitive mounts are not used for it yet).
- A dependency cycle never unloads.
- `NtProtectVirtualMemory` can't make pages guard pages (`PAGE_GUARD`):
  the service table has no call for it.
- The kernel copies a relocation table whole: tables over 4 MiB are
  refused (`STATUS_NO_MEMORY`); fields are patched one uaccess at a time
  (fine for today's sizes).
- The SVC check is about where the SVC is, not what calls it: a program
  can jump into ntdll's stubs with its own registers. Every call checks
  its arguments as if called directly.
- Bound imports aren't used (always bound fresh).
- The full 32-bit exit value isn't visible to any user program yet (the
  shell sees the low byte); k8's tests cover `proc_wait`.
- Images linked above `USER_IMAGE_TOP` are refused (the kernel slides
  only upward).
- Stack at most 1 MiB, all committed (growing stacks with exceptions: W4).
