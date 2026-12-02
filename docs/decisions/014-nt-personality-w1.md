# 014: The NT personality runs Windows programs through our own ntdll, which only it may call

**Date:** 2026-12-01 · **Status:** accepted (W1)

## Decision
- **The Windows Support pack is one kernel module plus our own
  `ntdll.dll`**, shipped and signed together as `windows-support.c2pack`
  (module API 2). The module registers a `pe` binary format and an `nt`
  personality; ntdll is the program's interpreter, loaded by the
  personality's `exec_setup` through `exec_load_image` from
  `/packs/windows-support/lib/ntdll.dll`.
- **Gate `svc #0x4E`, call number in x8, NTSTATUS back in x0.** The numbers
  are private between our ntdll and the module (`packs/windows/common/ntcall.h`,
  `NT_ABI_VERSION`); programs only see ntdll's exports, so the numbers may
  change with any pack version.
- **An SVC must come from ntdll's executable sections.** The dispatcher
  kills the process with `C2O_STATUS_GATE` otherwise. Real Windows programs
  that make their own system calls put Windows' numbers in the `svc`
  immediate, which can collide with any gate value; checking where the SVC
  came from catches them whatever the immediate.
- **The kernel binds the program's imports in W1.** In `exec_setup` the
  module reads both mapped images back, fills the program's import address
  table from ntdll's exports (`nt_bind_imports`) and writes it back with
  `exec_write`. Only `ntdll.dll` may be imported in W1, and forwarders are
  refused, and binding is bounded (the import directory's size, at most
  65,536 slots). The IAT sits in read-only `.rdata`, and there is no way to change
  page protections from user space until K8 part b. W2's loader in ntdll
  takes this over for DLLs.
- **ntdll sets up TLS** (`C2oLdrStart`): a static one-entry TLS array and a
  16 KiB block, `TEB+0x58` pointing at the array (compiled TLS code reads
  it there), TLS callbacks with `DLL_PROCESS_ATTACH`, then the program's
  entry, whose return value ends the process.
- **The kernel chooses where images go.** An image with base relocations
  is movable (`IMG_RELOC`, 64 KiB steps), one without stays at its own base; the `pe` format's `fixup` lays the file out,
  applies the base relocations for the slide and writes each section back.
  ntdll is asked for its own base (0x180000000) and moves when the program
  sits there.
- **One block for the PEB, the first TEB and the process parameters**,
  mapped read-write by `exec_setup`: PEB at +0, TEB at +0x1000 (two pages),
  parameters at +0x3000 followed by their UTF-16 strings. Field offsets are
  Windows' (`nt_layout.h`, with static asserts). The command line is quoted
  so that Microsoft's "Parsing C command-line arguments" rules give back the
  same arguments.
- **First registers:** x0 = PEB, sp = the top of a stack sized from the
  image's `SizeOfStackReserve` (capped at 1 MiB, as written before K8 part b's
  demand paging; W2 can raise it), x18 = TEB in `thread_start` (every first entry to EL0).
  TPIDRRO_EL0 holds the CPU number (`PERS_TPIDRRO_CPU`), as on Windows.
- **Console handles stand for descriptors 0-2** (0x10, 0x14, 0x18 in the
  process parameters). `NtWriteFile` runs the native write on a scratch
  frame through `svc_native`.

## Why
- The plan's kernel/ntdll split ([research/windows-track/RESEARCH.md](../../research/windows-track/RESEARCH.md)):
  the kernel maps and protects, ntdll links, so the pack's kernel part stays
  small and most Windows behaviour lives in user space where a bug can't
  take the system down.
- Binding in the kernel is the smallest way to run W1's programs without a
  protect call; it moves out as soon as part b gives ntdll `vm_protect`.
- Asking for ntdll's own base keeps its addresses stable when nothing
  conflicts, as Windows does; the moved case is still tested
  (`w1-reloc-nt.exe` sits on ntdll's base).

## Consequences
- The kernel only slides images upward (K8's `choose_slide`), so an image
  linked above `USER_IMAGE_TOP` (0x700000000000) is refused. Windows can
  move images either way; asking k8 for downward slides is a later item.
  The moved-program test links at base 0 instead.
- Real-world programs import kernel32 and the CRT, not only ntdll: W1 runs
  our own test programs; W2 (DLL loading) and W3 (kernel32, our CRT) open
  it up.
- A TLS template over 16 KiB ends the program with `0xC0000017` until W3's
  heap.
