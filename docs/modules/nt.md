# The NT personality and ntdll v0 (W1)

Milestone W1 of the Windows track
([research/windows-track/RESEARCH.md](../../research/windows-track/RESEARCH.md)):
ARM64 console `.exe` files built with clang and lld-link run on C2O through
the signed Windows Support pack. See
[decision 014](../decisions/014-nt-personality-w1.md) for the why; the PE
parser underneath is [pe.md](pe.md) (W0); the kernel hooks it uses are
[exec.md](exec.md) (K8 part a).

```
hub install /share/packs/windows-support.c2pack
/share/win/w1/w1-hello.exe      -> win: hello from an ARM64 .exe
```

## The pack
`windows-support.c2pack` (`mk/win.mk`, `--api 2`, signed with the dev key)
holds two files:
- `nt.o`: the kernel module, one relocatable object linked from
  `packs/windows/nt/nt_module.c`, `nt_image.c` and `packs/windows/common/pe.c`.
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
   b's demand paging landed; W2 can raise it). The module is built with the
   kernel's flags (`MODFLAGS`), so with `-mbranch-protection=pac-ret` like
   the kernel. A DLL with no entry point
   (ntdll) gets its first code section as a nominal entry for the kernel's
   check.
2. **Fixup** (`pe_fmt_fixup`, only when the kernel placed the image
   elsewhere): lay the file out as an image view in kernel memory, apply the
   base relocations for the new base (`pe_relocate`: DIR64 only), write
   every section back with `exec_write`.
3. **`exec_setup`** (`nt_exec_setup`):
   - load ntdll with `exec_load_image`, asking for its own base 0x180000000
     (it moves when the program is there);
   - read both images back (`read_view`: the first page through
     `pe_parse_view`, then the headers and each section);
   - bind the program's imports (`nt_bind_imports`): every import must name
     `ntdll.dll` (any case) and a symbol ntdll exports itself (no
     forwarders); the filled sections are written back. Binding is
     bounded: descriptors only as far as the directory's size says, and at
     most `NT_MAX_IMPORTS` (65,536) slots, each one export lookup, so a
     hostile table can't keep the kernel busy. A refusal is logged, e.g.
     `c2o: nt: PATH: imports what ntdll doesn't export: NAME`;
   - find ntdll's `C2oLdrStart` export (`nt_entry`, must be in code): the
     thread starts there;
   - note ntdll's code range (the lowest to the highest executable section)
     in the process's private data;
   - map and fill the PEB/TEB/parameters block (below).
4. **`build_stack`**: sp = the stack top (16-aligned), x0 = the PEB. No
   argument block on the stack: the command line is in the parameters.
5. **`thread_start`**: x18 = the TEB. TPIDRRO_EL0 = the CPU number.
6. **`C2oLdrStart(peb)`** in ntdll: check the stack is 16-byte aligned,
   parse the program's headers from memory (an entry point is required),
   set up its TLS (template copied into a static 16 KiB block,
   index 0, `TEB+0x58` = the one-entry array), run the TLS callbacks
   (`DLL_PROCESS_ATTACH`), call the entry point with the PEB, and end the
   process with its return value through `NtTerminateProcess`. A TLS
   template over 16 KiB ends it with `0xC0000017` before the entry runs.
   ntdll calls its TLS step through a pointer in writable data, so ntdll
   always has a base relocation and every moved-ntdll start proves
   relocations were applied.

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
`svc #0x4E`, number in x8, NTSTATUS in x0. The SVC's address (`elr - 4`)
must lie in ntdll's code range, or the process is killed with
`C2O_STATUS_GATE` (the shell prints "killed (wrong system call gate)"). A
program using the native gate `svc #0xC2` is killed by the kernel's own
gate check.

| # | Call | W1 behaviour |
|---|---|---|
| 0 | `C2oAbiVersion` | `NT_ABI_VERSION` (1) |
| 1 | `NtTerminateProcess(h, status)` | `h` = -1 (the current process) ends it with the 32-bit status (native `wait` sees the low byte); any other handle: `STATUS_INVALID_HANDLE` |
| 2 | `NtWriteFile(h, ..., iosb, buf, len, ...)` | console handles 0x10/0x14/0x18 = fd 0/1/2, through the native write, repeated until all `len` bytes are written (one native write moves at most 64 KiB); the I/O status block is checked before anything is written, then gets the status and the byte count; errors: a bad buffer or block `STATUS_ACCESS_VIOLATION`, a bad descriptor `STATUS_INVALID_HANDLE`, anything else `STATUS_UNSUCCESSFUL` |
| 3 | `NtClose(h)` | console handles: success (nothing to close yet) |
| other | | `STATUS_INVALID_SYSTEM_SERVICE` |

## Tests
- **Host** (`tests/host/test_ntimage.c`, 20,124 checks): binding real ntdll
  and real programs at chosen bases (each import slot checked against the
  export table), case-insensitive DLL names, a missing symbol (named in
  the error), a foreign DLL (W0's `hello.exe` imports `testdll.dll`), a DLL
  with no `C2oLdrStart`; UTF-16 edge cases; the command line checked
  against our own parser of Microsoft's rules on their five examples and
  20,000 random argument lists; the block layout and the longest strings
  that fit; the damaged images; a hostile import table (100 descriptors
  sharing a 1,000-entry table: refused past 65,536 slots, and only the
  descriptors the directory covers are read).
  `nt_image.c` is also compiled with kernel flags and must call no library
  function, and the linked `nt.o` may leave only `c2o_services` undefined.
- **Boot** (`tests/boot/cases.d/win.sh`, TCG; also run under HVF):
  - `win-base`: install and remove the pack; its page count is the
    baseline every other case must end with.
  - `win-run` (4 CPUs) and `win-run-1cpu`: hello, exit with `0xC0000005`
    ("exited with 5"), TLS with a callback, a TLS template over 16 KiB
    ("exited with 23"), x18 = TEB across calls and preemption, a real
    512 KiB stack frame through `__chkstk`.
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
  - `win-bad`: a `.exe` before the pack is installed, then seven damaged
    images refused with "not a program C2O can run": truncated, a W+X
    section, x64 machine, an unknown relocation type that only shows when
    the image must move, and two that fail during binding (an import from
    `ntxyz.dll`, an import of `NtWriteFilx`, each logged by name) and a
    program with absolute pointers but an emptied relocation directory
    that would have to move; after
    `hub remove` a `.exe` is refused again.

## Limits (W1)
- Only `ntdll.dll` imports; no DLL loading (W2), no kernel32 or CRT (W3).
- One thread; TLS block 16 KiB at most, 16-byte aligned (a template asking
  for more alignment isn't checked yet).
- Each image is laid out whole in kernel memory for the fixup and the
  binding: images whose `SizeOfImage` is beyond the kernel heap's largest
  block (about 4 MiB) fail with ENOMEM.
- The SVC check is about where the SVC is, not what calls it: a program
  can jump into ntdll's stubs with its own registers. Harmless with W1's
  four calls; each new call must check its arguments as if called directly.
- A moved image's header keeps its old `ImageBase` (the PEB has the real
  one). Delay-load and bound imports aren't bound (no W1 program has any).
- The full 32-bit exit value isn't visible to any user program yet (the
  shell sees the low byte); k8's tests cover `proc_wait`.
- Images linked above `USER_IMAGE_TOP` are refused (the kernel slides
  only upward).
- Stack at most 1 MiB (W2 can raise it now that K8 part b pages stacks in
  on demand).
