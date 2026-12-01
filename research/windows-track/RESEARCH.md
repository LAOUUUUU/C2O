# Research: the Windows track (roadmap phase 4)
**Date:** 2026-12-01
**Status:** Approved by Lao (2026-12-01). The open questions at the end are still to be answered; each one is settled before the milestone that needs it.
**Researcher:** Claude Code (session `win`, Opus plan; Haiku web research; own probes on the build box)

## Question
How should C2O run Windows ARM64 programs (`.exe`, `.dll`) and install
`.msi` packages, as a signed **Windows Support** `.c2pack` (one kernel
module plus user-space DLLs), with nothing Windows-specific in the base
OS, written clean-room from public documents? And in what order, so that
coding can start the day K7 lands?

## Context
This deepens [../windows-layer/RESEARCH.md](../windows-layer/RESEARCH.md)
(the 2026-11-30 overview) into a buildable plan. Roadmap phase 4:
ARM64 first; the x86-64 translator (phase 5) comes later and serves both
x64 `.exe` files and Intel Mac apps.

### What the kernel gives us today (read 2026-12-01)
- **K5** ([decision 004](../../docs/decisions/004-processes-personalities-binfmt.md),
  [processes.md](../../docs/modules/processes.md)): `struct binfmt
  { name; probe(head, 256 bytes); load(file, len, exec_image) }` and
  `struct personality { name; svc_imm; nr_reg; dispatch(frame) }`, picked
  once at exec. A wrong SVC immediate kills the process (status -129).
  `exec_image` holds an entry point, **at most 8 segments** and a
  personality name. **One thread per process.** User faults kill the
  process; there is no way to hand a fault to user code. EL0 gets no
  counter, timer or PMU access (`CNTKCTL_EL1 = 0`). The user stack is a
  fixed 64 KiB at `USER_STACK_TOP`. W^X everywhere; a W+X segment is refused.
- **x18:** the kernel is built `-ffixed-x18` and uses x18 only as scratch
  in the vectors for entries **from EL1**. Entries from EL0 save the user's
  x18 in the trap frame and restore it (`vectors.S`; the K5 `user-regs`
  boot test checks x1-x30 survive system calls and preemption, and a
  mutation that dropped the x18 restore was caught). **So EL0 x18 is free
  and survives every trap: it can hold the TEB.** At every switch the
  kernel loads the thread's `TPIDR_EL0` and writes `TPIDRRO_EL0 = 0`
  (`process.c`).
- **K6** ([files.md](../../docs/modules/files.md), decision 005, A's,
  read only): one VFS over ramfs/devfs/initfs, paths under 256 bytes and
  components up to **63 bytes**, **case-sensitive**, no times, attributes,
  rename, links or pipes; 64 MiB per file; everything in RAM (lost at
  power-off); exec reads the whole program into one heap block (**4 MiB
  limit**); spawn/exec by path with an argv block of at most 32 strings
  and 1,024 bytes (x0 = argc, x1 = argv); **no environment**; children
  inherit only fd 0-2 and there is no `dup`; exit codes are 0-255; no
  wall clock (`clock_ms` since boot only); a cooked-mode console (line
  discipline), no signals.
- **K7** (brief `research/k7-modules-packs/RESEARCH.md` in the `k7`
  worktree, waiting for Lao): packs are signed with Ed25519 and carry at
  most one kernel module (an ELF `ET_REL` linked against an explicit
  kernel export table, the "module API", versioned) plus library and data
  files; modules register binfmts/personalities in `init` and unregister
  in `exit`; registries get locks and unregister in part 2. Modules should
  stay small ("registration glue"); the bulk goes in user space.
- **Gate registry** (`~/C2O/STATUS.md`): native `svc #0xC2` / x8, test
  `svc #0x7E` / x16. The coordinator assigns new gates.
- **Build box:** Ubuntu clang 21.1.8 with `lld-link`, `llvm-dlltool`,
  `llvm-lib`, `llvm-rc`, `llvm-readobj`, `llvm-objdump`; no llvm-mingw,
  no Microsoft SDK.

## Findings
Raw notes, all read 2026-12-01, each with its own sources table:
| File | Topic |
|---|---|
| [EXTERNAL-pe-arm64.md](EXTERNAL-pe-arm64.md) | PE32+ headers, sections, relocations, imports, delay-load, exports, TLS, load config |
| [EXTERNAL-arm64-unwind.md](EXTERNAL-arm64-unwind.md) | `.pdata`/`.xdata`, unwind codes, SEH runtime, CONTEXT, exception codes |
| [EXTERNAL-loader-dllmain.md](EXTERNAL-loader-dllmain.md) | search order, API sets, DllMain and the loader lock, TLS slots, forwarders, delay-load helper, PEB_LDR_DATA |
| [EXTERNAL-nt-syscall-teb.md](EXTERNAL-nt-syscall-teb.md) | how ARM64 Windows enters the kernel, x18, TEB/PEB/process parameters, KUSER_SHARED_DATA |
| [EXTERNAL-nt-api-minimal.md](EXTERNAL-nt-api-minimal.md) | the Nt*/Rtl* calls for files, memory, heap, threads, waits; console; NTSTATUS |
| [EXTERNAL-kernel32-crt.md](EXTERNAL-kernel32-crt.md) | CRT imports, UCRT redistribution, API sets, our CRT options |
| [EXTERNAL-abi-arm64ec.md](EXTERNAL-abi-arm64ec.md) | Windows ARM64 ABI, ARM64EC, ARM64X, app prevalence, Prism |
| [EXTERNAL-registry.md](EXTERNAL-registry.md) | registry API, limits, views, regf, keys programs read |
| [EXTERNAL-user32-gdi.md](EXTERNAL-user32-gdi.md) | minimum user32/gdi32, messages, threading, resources, DPI |
| [EXTERNAL-msi-cfb.md](EXTERNAL-msi-cfb.md) | [MS-CFB], MSI tables, actions, custom actions, Summary Information |
| [EXTERNAL-cab-installers.md](EXTERNAL-cab-installers.md) | CAB, MSZIP, LZX, Quantum, Inno Setup, NSIS, MSIX |
| [EXTERNAL-cleanroom.md](EXTERNAL-cleanroom.md) | OSP, spec licences, SDK headers, Google v. Oracle, redistribution, fonts, trademarks |
| [EXTERNAL-toolchain.md](EXTERNAL-toolchain.md) | clang/lld-link/llvm-mingw for ARM64 PE without MS libraries |
| [EXTERNAL-toolchain-probe.md](EXTERNAL-toolchain-probe.md) | **our own probes on the box** (built a fake ntdll + hello.exe; codegen facts) |

The web notes were taken by a small model through summarising fetches.
Any exact number goes back to the Microsoft page before it goes into code
(each milestone's first step, see "Next steps").

### 1. PE for ARM64
- **Machine** `0xAA64` (ARM64). The PE page also lists `0xA641` (ARM64EC)
  and `0xA64E` (ARM64X), but the ARM64EC page says 0xA641 is an
  object/library value, "not a valid final PE machine type". An ARM64X
  image is `0xAA64` on disk (patched to `0x8664` only when loaded into an
  x64 process); a final ARM64EC image reports `0x8664` (see below).
- **Relocation is effectively mandatory:** `/DYNAMICBASE` cannot be turned
  off for ARM, ARM64 or ARM64EC, so every ARM64 image has base
  relocations. Our probe image had only `IMAGE_REL_BASED_DIR64` (type 10)
  entries plus `ABSOLUTE` padding; no ARM64-specific base relocation type
  is listed in the spec. lld-link's default DllCharacteristics are
  DYNAMIC_BASE | HIGH_ENTROPY_VA | NX_COMPAT | TERMINAL_SERVER_AWARE
  (`0x8160`); default exe base `0x140000000`.
- **Imports:** descriptor → ILT and IAT; ordinal bit
  `0x8000000000000000`; hint/name entries. **Delay-load:** a directory with
  the RVA-based attribute bit `0x1`; the helper `__delayLoadHelper2` is
  linked **into the program** (delayimp.lib), so the OS side only needs
  working `LoadLibrary`/`GetProcAddress`. **Exports:** an RVA inside the
  export directory is a forwarder string (`DLL.func` or `DLL.#ord`).
- **TLS directory:** its start/end/index/callback fields are **virtual
  addresses**, so base relocations cover them (seen in the probe).
  Callbacks are a NULL-terminated array of `(DllHandle, Reason, Reserved)`.
- **Compiled TLS access is hard ABI** (probe): `__declspec(thread)` reads
  compile to `ldr x9, [x18, #0x58]` (TEB.ThreadLocalStoragePointer), then
  `_tls_index`, then the variable's section offset. Our loader must keep
  TEB+0x58 pointing at a per-thread array of each module's TLS block.
- **Unwind (`.pdata`/`.xdata`):** 8-byte `.pdata` entries (start RVA +
  either an `.xdata` RVA or packed unwind data, Flag in bits 0-1); `.xdata`
  header, epilog scopes and the full unwind-code list are in the notes.
  Two of Microsoft's own worked examples do not decode to their comments,
  so they are not usable as test vectors. clang 21 emits `.pdata`/`.xdata`
  for ordinary functions, compiles `__try/__except` (calls
  `__C_specific_handler`) and C++ `try/catch` (calls `__CxxFrameHandler3`)
  for `aarch64-pc-windows-msvc` (probe).
- **Loader rules that programs depend on:** search order (12 steps: API
  sets, loaded modules, KnownDLLs, the app's folder, System32, ... PATH);
  dependencies resolved by **name** even if the parent was loaded by path;
  DllMain reasons 0-3, `lpReserved` non-NULL for static loads; loader lock
  rules; Microsoft guarantees **no** DLL_PROCESS_ATTACH order across
  independent DLLs (in practice dependencies first); TLS slots: at least
  64, at most 1,088 (64 + 1,024 expansion); since Vista the loader also
  allocates TLS for DLLs loaded at run time; API set contract names are
  not files and their schema format is undocumented.
- **What we refuse at first:** machine `0x8664` until the translator
  (phase 5). That one check also refuses ARM64EC images, since a final
  ARM64EC image is reported to carry `0x8664` in its header (the notes
  could not confirm this on a Microsoft page; W0 checks it with a
  `/machine:arm64ec` link if lld supports it). **ARM64X** images carry
  `0xAA64` on disk; their ARM64X dynamic value relocations rewrite the
  headers only for an x64 process. Microsoft says Windows 10 on Arm loads
  an ARM64X DLL into an ARM64 process without understanding the format, so
  we **load ARM64X as plain ARM64** and ignore those relocations. This is
  untested until we have an ARM64X image (W0: try lld-link
  `/machine:arm64x`; otherwise a downloaded system-style DLL, with Lao's
  yes). Images that ask for CFG checks get no-op guard function pointers
  (enforcement later). Unknown load-config fields are ignored, never trusted.

### 2. NT personality: kernel entry, TEB/PEB
- **Microsoft does not document how ntdll enters the kernel.** Community
  write-ups (unverified against a disassembly) say ARM64 ntdll stubs are
  `svc #<number>; ret`, the call number in the **SVC immediate**, args in
  x0-x7 then the stack, result in x0. Numbers change between builds
  (community per-build tables), which is why programs call ntdll, never
  the kernel. Microsoft's ABI page says nothing about system calls.
- **This suits our design:** our own clean-room `ntdll.dll` exports the
  stable documented names (`NtCreateFile`, `RtlAllocateHeap`, ...) and talks
  to the C2O NT personality through a **private, versioned call table**.
  ntdll and the kernel module ship in the same pack, so the numbers can
  change between pack versions without breaking any program. A program
  that inlines real Windows system calls (some anti-cheat, some malware)
  uses `svc #<its number>`; real numbers run into the hundreds and above,
  so one of them *can* equal our gate. Therefore the NT dispatcher also
  **checks that the SVC came from inside ntdll's text** (ELR within the
  image the kernel mapped at exec) and kills the process otherwise. Then
  every inlined system call is killed, whatever its immediate, and no
  program but our ntdll reaches the private table.
- **Proposed gate (coordinator assigns): `svc #0x4E` ('N'), call number
  in x8**, arguments x0-x7 and then `[sp]`, `[sp+8]`, ... (NtCreateFile has
  11; the stub is a leaf with no frame, so the extra arguments sit at the
  caller's sp; the kernel copies them with `copy_from_user`), NTSTATUS in
  x0. x8 matches the native personality (one less thing to get wrong) and
  is never an argument register for calls that return NTSTATUS.
- **x18 = TEB** in user mode (Microsoft ABI page: x18 is KPCR in kernel
  mode, TEB in user mode; `NtCurrentTeb()` reads x18). Our kernel already
  preserves EL0 x18, so the NT personality just sets x18 = TEB in each
  thread's first frame. User code must not change it (the ABI treats it as
  fixed). Microsoft lists **TPIDR_EL0 as reserved** and **TPIDRRO_EL0 as
  the CPU number**. We leave TPIDR_EL0 alone. `proc_switch` already writes
  TPIDRRO_EL0 (a constant 0) at every switch, so writing the CPU number
  there instead is a free change for the kernel lane (KP5).
- **Counters:** the same ABI page says Windows lets EL0 read the cycle
  counter (`PMCCNTR_EL0`). C2O sets `PMUSERENR_EL0 = 0`, so a program that
  reads it is killed: a **known refusal** (rare outside profilers and
  games). The virtual counter is open question 3.
- **Red zone:** Windows guarantees the 16 bytes below sp survive an
  exception or interrupt. Our traps use the kernel stack, so that already
  holds; exception delivery (W4) must build its frame below `sp - 16`.
- **TEB/PEB layout:** Microsoft's `winternl.h` pages publish only a few
  fields (PEB: BeingDebugged 0x2, Ldr 0x18, ProcessParameters 0x20,
  SessionId 0x2C0; RTL_USER_PROCESS_PARAMETERS: ImagePathName,
  CommandLine; PEB_LDR_DATA and LDR_DATA_TABLE_ENTRY partly). The rest of
  the x64 layout (NT_TIB, ClientId 0x40, ThreadLocalStoragePointer 0x58,
  ProcessEnvironmentBlock 0x60, LastErrorValue 0x68, TlsSlots 0x1480,
  TlsExpansionSlots 0x1780; PEB ImageBaseAddress 0x10, ProcessHeap 0x30)
  comes from community references. ARM64 Windows is the same LLP64
  layout as x64 as far as anything public shows. **Rule:** fields that
  compiled code or the documented `winternl.h` structures read are ABI and
  get a boot test each; everything else in the TEB/PEB is private to our
  own DLLs.
- **KUSER_SHARED_DATA** (read-only page at `0x7FFE0000`, exists on ARM64)
  is read directly by some old code; Microsoft documents no field list. A
  page whose tick and interrupt times never move would hang any loop that
  waits on them, so: W1-W3 map **nothing** there (a read faults visibly,
  and the fault report names the address); the page comes only once the
  kernel can keep its time fields current (a timer-tick update in the NT
  module), if real programs need it.
- **Minimal Nt set** (W1-W4), each documented by Microsoft as `Nt*`/`Zw*`
  (WDK or winternl.h) or marked community in the notes: NtTerminateProcess,
  NtClose; files NtCreateFile, NtOpenFile, NtReadFile, NtWriteFile,
  NtQueryInformationFile, NtSetInformationFile, NtQueryDirectoryFile,
  NtQueryAttributesFile, NtQueryVolumeInformationFile (consoles answer
  FILE_DEVICE_CONSOLE); memory NtAllocateVirtualMemory,
  NtFreeVirtualMemory, NtProtectVirtualMemory, NtQueryVirtualMemory,
  NtFlushInstructionCache; threads NtCreateThreadEx-equivalent,
  NtTerminateThread; waits NtCreateEvent, NtSetEvent, NtResetEvent,
  NtWaitForSingleObject, NtWaitForMultipleObjects, NtCreateMutant,
  NtReleaseMutant, NtCreateSemaphore, NtReleaseSemaphore,
  NtDelayExecution, a wait-on-address pair; time NtQuerySystemTime,
  NtQueryPerformanceCounter; NtQueryInformationProcess/Thread,
  NtQuerySystemInformation (basic info only); later sections
  (NtCreateSection/NtMapViewOfSection for `CreateFileMapping`/
  `MapViewOfFile`, which many programs use), named objects (`Global\...`
  mutexes for single-instance checks and installers, `\BaseNamedObjects`),
  and token/security queries answered by stubs. Pseudo-handles (-1 =
  current process, -2 = current thread) and `INVALID_HANDLE_VALUE` vs NULL
  are handled in ntdll/kernelbase. Our *private* kernel calls need not
  match these one to one: ntdll is free to combine them.
- **Kernel-side rules for the NT module:** it never reads TEB or PEB
  fields (user memory it doesn't own); nested user structures
  (OBJECT_ATTRIBUTES → UNICODE_STRING → buffer) are copied into kernel
  memory **once** and only the copy is checked and used (no double
  fetch); per-process state (the handle table) hangs off a
  personality-private pointer in `struct process`, freed by a `proc_exit`
  hook.

### 3. kernel32/kernelbase, CRT, console, registry
- **CRT:** the UCRT is a Windows component, and its DLLs (`ucrtbase.dll`,
  `vcruntime140.dll`) may only be redistributed by licensed Visual Studio
  users with their own apps. **C2O ships none of them.** We write our own
  `ucrtbase.dll` and `vcruntime140.dll` exporting what programs import
  (C standard library + Microsoft's documented CRT extensions), plus the
  `api-ms-win-crt-*` names resolved through our API set table. No public
  ARM64 import list was found: we produce our own by building programs
  and reading their imports (`llvm-readobj --coff-imports`).
- **C++ programs need more:** MSVC-built C++ imports `msvcp140.dll` (the
  C++ standard library) and often `vcruntime140_1.dll` (the newer "FH4"
  C++ exception handler); clang 21 emits `__CxxFrameHandler3` (probe).
  Microsoft does **not** document the FH3/FH4 handler tables or the
  `_CxxThrowException` / exception-code `0xE06D7363` object layout.
  Candidate clean-room sources, to clear with Lao (open question 13):
  Microsoft's own public STL repository (`microsoft/STL`, reported as
  Apache-2.0 with LLVM exception: licence to be checked) for `msvcp140`
  behaviour, and LLVM's public Microsoft C++ ABI / WinEH documentation for
  the table layouts. Until then, MSVC-built C++ apps (Notepad++,
  LibreOffice, VS Code) are **out of reach**; C programs and programs we
  build ourselves come first.
- **Programs built with llvm-mingw** unwind with libunwind and call
  `RtlLookupFunctionEntry`, `RtlVirtualUnwind`, `RtlUnwindEx`,
  `RtlCaptureContext`, `RtlRestoreContext`, `RtlAddFunctionTable` and
  `RaiseException`: W4's export list includes them.
- **mingw-w64** (headers and CRT) is ZPL-2.1 with per-file exceptions
  (some headers LGPL). We may use llvm-mingw as a **compiler** for test
  programs; nothing from mingw-w64 goes into C2O's own source.
- **kernel32 vs kernelbase:** Windows moved most of kernel32 into
  kernelbase. Programs import `kernel32.dll` and API set names, so we
  implement in `kernelbase.dll` and make `kernel32.dll` mostly forwarders
  (forwarders are plain export-table strings, cheap). API set names map
  to our DLLs through one generated table in ntdll.
- **First kernel32 scope** = what our test programs and the CRT import:
  process/thread basics, GetLastError/SetLastError (TEB+0x68), files and
  directories, std handles and console, heap, virtual memory, TLS/FLS,
  critical sections/SRW/condition variables/WaitOnAddress, events and
  waits, time and performance counter, environment and command line,
  module handles/LoadLibrary/GetProcAddress, code-page conversion
  (UTF-8/UTF-16 and CP 437/1252 first), error-mode, SetUnhandledExceptionFilter.
- **Console:** since Windows 8 console handles are `FILE_DEVICE_CONSOLE`
  handles served by ConDrv + conhost. Ours: the std handles in the process
  parameters wrap C2O fds 0-2; `WriteFile`/`WriteConsoleW` convert to
  UTF-8 and write to the tty; `ReadConsoleW`/`ReadFile` read a line;
  Microsoft now recommends VT sequences, which our serial console already
  speaks, so `ENABLE_VIRTUAL_TERMINAL_PROCESSING` is effectively always
  on and the classic cursor/colour calls become VT sequences. `WriteFile`
  bytes are converted from the console's output code page
  (`SetConsoleOutputCP`; UTF-8 = 65001 passes through). Missing from K6
  and needed later: raw input (`ENABLE_LINE_INPUT` off,
  `ReadConsoleInput`) needs a raw tty mode, and Ctrl-C events
  (`SetConsoleCtrlHandler`) need a way for the tty to notify a process
  (K6 has no signals). Both are kernel-lane requests (KP10).
- **Registry:** Microsoft documents the API (Reg*, the WDK Zw*Key
  routines, value types, limits: key name 255 characters, value name
  16,383, tree depth 512) but **not the hive file format**; the regf
  description is a community spec. We don't need regf: nothing reads hive
  files except Windows itself, so the store is **our own format**
  (`C2OREG1`, fuzzed), with `.reg` text import/export in a user-space
  tool. Where it lives is a trade-off (open question 2):
  - *In the NT kernel module* (Windows' own design): shared by every
    process with one lock, no IPC needed, available from W5. Costs: a few
    thousand more lines of kernel code running with full rights (against
    the K7 "keep modules small" rule); hive files parsed in the kernel
    (must be fuzzed like `elf.c`); kernel memory used by an unbounded tree,
    so it needs a quota (e.g. per-hive size cap, as K6 caps ramfs); crash
    consistency on write-back (write a new file, then rename).
  - *A user-space registry server* (a process the NT programs talk to):
    the code runs unprivileged and can crash and restart. Costs: needs IPC
    (KP8 pipes would do as a first transport, but every Reg* call becomes
    a round trip) and a server that is always running.
  - The `win` session leans to the **user-space server once pipes exist**,
    with an in-kernel store only if the round trips prove too slow; this
    is Lao's call.
  HKCR is a merged view of HKLM/HKCU `Software\Classes`. `Wow6432Node`
  matters for x86 programs (later); that ARM64 and x64 programs share the
  native view is an inference (Microsoft's emulation page says x64
  programs get no WOW64 layer). A default hive holds the keys programs
  read at start (CurrentVersion, ProgramFilesDir, environment, fonts, the
  Uninstall key installers write).
- **user32/gdi32 path** (after a C2O window server exists): Windows splits
  user32/gdi32 (user space) from win32k (kernel, through `win32u.dll`).
  Ours: user32/gdi32 talk to the C2O window server instead. Hard parts
  found: per-thread message queues created on first use, synchronous
  `SendMessage` across threads and processes (the sender keeps handling
  sent messages while it waits), window handles valid across processes,
  message order on window creation (Microsoft documents only pairs:
  NCCREATE → NCCALCSIZE → CREATE; WM_SHOWWINDOW is *not* sent for
  `SW_SHOWNORMAL` from ShowWindow), low-priority WM_PAINT/WM_TIMER,
  hooks, DPI awareness (per-monitor v2), comctl32 v6 behind a manifest
  (activation contexts). Fonts: we can't ship Segoe UI or Arial; OFL
  replacements exist (Selawik for Segoe UI, Liberation for
  Arial/Times/Courier, Carlito for Calibri). Resources (`.rsrc`, string
  tables in blocks of 16, dialog templates) are documented in the PE spec
  and come earlier (version info and string tables, W5).

### 4. .msi, CAB and other installers
- **[MS-CFB]** (compound file) is fully specified (13.0, dated
  2026-10-26) and on Microsoft's Open Specifications Promise list.
- **The MSI database layer above CFB is NOT documented by Microsoft**: the
  string pool streams, the table stream layout and the stream-name
  encoding appear only in third-party reimplementations (Wine, msitools,
  the Rust `msi` crate, LessMsi), which we may not read. What Microsoft
  does document: every table and column type, the text archive format
  (`.idt` files, `MsiDatabaseExport`/`Import`), sequences, standard
  actions, custom action types, formatted strings, conditions, and the
  Summary Information property set ([MS-OLEPS]; Template
  `Arm64;<lang>` and PageCount ≥ 500 for ARM64 packages).
  **Proposed clean-room route:** derive the storage layout by black-box
  experiment: build databases with known contents from `.idt` text
  archives, look at the CFB streams they produce, and write our own
  format description (`docs/formats/msi-storage.md`) with each experiment
  that proves a rule. This is "behaviour we observe ourselves" under
  CLEANROOM.md; it needs a tool that writes MSI files (open question 4).
  A generator that is itself a reimplementation (`wixl`) only shows what
  *it* writes, so the oracle must be packages made by Microsoft's tools
  (in a Windows VM) or real vendor packages. Rob Mensching's public 2003
  blog post "Inside the MSI file format" (a table per stream, one shared
  string stream; no byte layout) is background, not a spec.
- **CAB:** field layout from the archived Cabinet SDK page
  (the [MS-CAB] Open Specification page would not load: to recheck).
  MSZIP ([MS-MCI]): each block starts `CK`, is RFC 1951 deflate of at most
  32 KiB output, history carries across blocks within a folder. LZX: only
  the Cabinet SDK's LZX section (window 2^15-2^21, verbatim/aligned/
  uncompressed blocks, E8 translation); [MS-PATCH] describes LZXD as a
  variant. **Quantum has no spec: refused.**
- **Standard actions:** Microsoft publishes the suggested
  InstallExecuteSequence. A minimal console install needs CostInitialize,
  FileCost, CostFinalize, InstallValidate, InstallInitialize,
  ProcessComponents, InstallFiles, WriteRegistryValues, RegisterProduct,
  PublishProduct, InstallFinalize, plus Directory resolution, properties,
  conditions and formatted strings. Uninstall needs RemoveFiles,
  RemoveRegistryValues, RemoveFolders and the unpublish steps. CostFinalize
  asks for free disk space (a VFS "free space" query, KP6). The system
  folder properties (`ProgramFiles64Folder`, `TempFolder`,
  `LocalAppDataFolder`, `ProgramMenuFolder`, ...) need a fixed C2O
  layout of `C:` (open question 11).
- **Custom actions:** "set property" (51), "set directory" (35) and
  "error" (19) are data, done in-process. DLL and EXE actions (types 1, 2,
  17, 18, 34, 50 and their in-script variants) run **installer code**; they
  run in a separate NT process. A real sandbox needs users and
  permissions, which C2O doesn't have yet (open question 8). VBScript and
  JScript actions are refused. **Expect few real packages to pass at
  first:** even ARM64 MSIs often carry x86/x64 custom action DLLs, which
  need the translator (phase 5). W6 targets packages with no code actions
  or ARM64 ones; their exit codes are 32-bit (1602 = cancelled, 3010 =
  reboot needed), which C2O's 0-255 exit codes can't carry yet (KP5).
- **Inno Setup:** the format is undocumented by its author and changes
  with versions; its licence isn't plain permissive; Inno 7's beta uses an
  ARM64EC LZMA DLL. **NSIS:** zlib/libpng licence, layout undocumented,
  stubs are x86. Both are mostly x86/x64 stubs, so the practical path is
  **running the installer itself** under the x64 translator (phase 5);
  unpackers only if that fails. Both move after phase 5.
- **MSIX/AppX:** a ZIP with `AppxManifest.xml`, a block map and a
  signature; easy to unpack, needs the packaged-app model to run. Later.

### 5. Building legal ARM64 PE test programs
Probe on the box (details in
[EXTERNAL-toolchain-probe.md](EXTERNAL-toolchain-probe.md)), no Microsoft
files anywhere:
```
clang --target=aarch64-pc-windows-msvc -ffreestanding -O2 -c ntdll.c
lld-link /dll /noentry /nodefaultlib /machine:arm64 /def:ntdll.def \
         /out:ntdll.dll /implib:ntdll.lib ntdll.o
clang --target=aarch64-pc-windows-msvc -ffreestanding -O2 -c hello.c
lld-link /nodefaultlib /machine:arm64 /subsystem:console \
         /entry:mainCRTStartup /out:hello.exe hello.o ntdll.lib
```
gave a 3.5 KiB `hello.exe` importing two functions from our `ntdll.dll`,
with a TLS directory and callback, DIR64 relocations, `.pdata`.
`llvm-dlltool -m arm64` also makes import libraries from a `.def`. What
`/nodefaultlib` leaves to us, in a small static `c2o-crt0.lib`:
`_tls_used` and the `.CRT$XL*` brackets, `__chkstk` (x15 = size/16,
4 KiB steps; or `-mno-stack-arg-probe`), and the stack cookie pair if
`-fstack-protector` is used. `__debugbreak()` compiles to `brk #0xF000`,
`__fastfail()` to `brk #0xF003`; integer division by zero compiles to a
bare `sdiv` (no trap on AArch64, so no divide exception from clang code).

For real programs later: llvm-mingw `20261117` (LLVM 23.1.6, 2026-11-18)
ships an aarch64 UCRT toolchain (ISC scripts, Apache-2.0 LLVM). Programs it
builds import `api-ms-win-crt-*`/UCRT names that our own `ucrtbase.dll`
then provides. Real third-party native ARM64 builds exist for Notepad++,
7-Zip, Git for Windows, Python, LibreOffice, VS Code (official download
pages), useful as test inputs only (C ones first: see "C++ programs need
more"). Binaries built with llvm-mingw contain mingw-w64 runtime code
(ZPL/LGPL per file): they are **test inputs only**, built on the box,
never part of C2O.

**How test programs reach a boot:** like the K6 programs, the W0-W2 test
`.exe`/`.dll` files and our DLLs go into the initfs of a test build
(`/win/c/...`), so boot cases don't depend on pack signing; the same files
then ship in a dev-key-signed test pack once K7 part 2 can install one,
and one boot case per milestone installs through the pack path.

### 6. Clean-room and licences
- The OSP is a **patent** promise; [MS-CFB] is on its list. [MS-CAB],
  [MS-MCI], [MS-PATCH], [MS-OLEPS], [MS-ERREF] were not on the lists read;
  each Open Specification's own IP notice allows copies for implementation.
- The PE/COFF page on learn.microsoft.com has no separate licence in the
  parts read; the old (2017, rev. 11) PDF licence restricted its patent
  grant to compilers/linkers. Reading it to write a loader is what every
  open loader does; we copy no text, only facts (names, values, layouts).
- WDK/SDK licences forbid reverse engineering and don't list headers as
  distributable: **we never copy SDK/WDK headers**; struct layouts come from
  the Learn reference pages, re-typed. `microsoft/win32metadata` publishes
  its `.winmd` under MIT: a machine-readable source of signatures and
  layouts worth using if Lao agrees (open question 12).
- Google v. Oracle (2021): reimplementing API declarations for a new
  program was fair use (syllabus). It is a US ruling (fair use is a US
  doctrine; Canada has "fair dealing"), so we don't lean on it beyond what
  we do anyway: re-typed declarations, no copied headers. The ReactOS 2006
  audit is the cautionary tale: keep every file's source trail.
- Community references (Geoff Chappell, ntdoc) partly derive from symbols
  and disassembly of Windows, which CLEANROOM.md forbids *us* to do. We
  use them for **facts only** (an offset, a value), marked "community",
  each with a test, never for code or structure beyond the fact.
- **Never ship** Microsoft DLLs or fonts, and never tell users to copy
  them from a Windows install (outside the Windows licence terms).
- **Trademarks:** truthful compatibility statements are allowed; no
  Windows logo or icon without a licence.

## Recommendation

### The shape
```
Windows Support pack (.c2pack, signed)
├─ module nt.o            kernel: PE binfmt + image mapper, NT personality
│                         (gate svc #0x4E/x8), handles and objects, TEB/PEB
│                         setup, exception delivery (registry: question 2)
└─ files  /win/c/Windows/System32/
          ntdll.dll       loader (imports, exports, TLS, DllMain, API sets),
                          Rtl* (heap, strings, unwinder, SEH), Nt* stubs
          kernelbase.dll  the Win32 base: files, console, memory, threads, sync
          kernel32.dll    forwarders to kernelbase + a few of its own
          ucrtbase.dll, vcruntime140.dll   our CRT
          advapi32.dll    registry API (later: security stubs)
          msiexec.exe     our installer (an ARM64 PE run by the NT personality)
          (later) user32, gdi32, comctl32, shell32 subsets
```
- **Kernel/ntdll split, like Windows:** the **kernel maps images**: one
  pure, fuzzed PE mapper (headers, sections by RVA, DIR64 relocations,
  final page protections, I-cache sync), used at exec for the `.exe` and
  `ntdll.dll`, and later through a private "map image" call for every DLL.
  User code never writes code pages, so W^X stays enforced in one place.
  **ntdll does the rest in user space** (imports, forwarders, API sets,
  TLS, DllMain, the loader lock).
- **Keep the module thin.** The K7 brief wants modules to be registration
  glue, and every kernel symbol `nt.o` imports freezes part of the module
  API. So: **ntdll** does NT-path → C2O-path translation (drive letters,
  `\\?\`, `\??\`, UTF-16 → UTF-8) and passes plain C2O paths down; NT file
  calls are thin forwarders to the native VFS handlers, with only the NT
  extras (share modes, dispositions, information classes) in the module;
  waits, events and threads reuse the generic KP2/KP3 primitives.
  What stays in the module: the PE mapper, the gate and call table, the
  handle table, TEB/PEB setup, exception delivery. Estimated 3-5k lines
  by W5 (not the size of `elf.c`): bigger than the K7 ideal, so W1 writes
  the module's import list into the decision file and every later
  milestone has to justify each new import.
- **Processes start like this:** `binfmt_pe` probes only `MZ` and a sane
  `e_lfanew` (the `PE\0\0` header may sit beyond the 256-byte probe
  window); `load` checks the rest (`PE\0\0`, machine `0xAA64`, PE32+).
  K5's `load` takes a read-only file and the process code copies segments
  straight from it, which leaves no room for relocation, so KP5 adds a
  **post-map fixup step** (the mapper applies relocations to the freshly
  mapped pages before their final protections are set). The NT
  personality's exec hook then maps ntdll, the PEB, process parameters,
  the first TEB and its TLS array (TEB+0x58, built by the kernel at exec in
  W1, before KP1 exists), and the **main stack sized from the exe's
  `SizeOfStackReserve`/`SizeOfStackCommit`** (default 1 MiB reserve, not
  K5's fixed 64 KiB) with NT_TIB StackBase/StackLimit set to match. It
  sets x18 = TEB and starts at ntdll's loader entry, which loads the
  imports and calls the exe's entry point. Started from `/bin/sh` like any
  program; std handles wrap fds 0-2.
- **Command line and environment:** K6's spawn takes at most 32 strings
  and 1,024 bytes and passes no environment; Windows command lines reach
  32,767 characters and are one string (argv→string is lossy). KP5 adds an
  opaque **personality start-up block** passed through spawn (command line,
  environment, inherited handles) that the NT exec hook unpacks; a native
  parent like `/bin/sh` still passes argv, which the hook joins with
  Windows quoting.
- **Paths:** drive `C:` is `/win/c` (system-wide); `\??\C:\` is the NT form;
  `C:\Windows\System32` holds the pack's DLLs. Windows paths are
  case-insensitive, so `/win/c` needs a **case-insensitive,
  case-preserving mount** (a generic VFS feature the Mac track wants too:
  APFS and HFS+ default to it). Its fold rule must be fixed once
  (simple Unicode upper-casing per UTF-16 unit, like NTFS's upcase table,
  not just ASCII). Windows names may hold lone surrogates, which have no
  UTF-8 form: we store them WTF-8-style (surrogates encoded as if they
  were code points) or refuse them; W3 decides with a test. Who creates
  the mount and how pack files land in `C:\Windows\System32` depends on
  K7 part 2's install layout (relative paths under an install root):
  the pack's `init` (or the Hub) mounts `/win/c` and the files install to
  `/win/c/Windows/System32`.
- **Clean-room trail:** every file names its source pages in its header;
  every community-sourced offset is marked and has a test.

### Kernel prerequisites (generic, not Windows-specific)
These belong in the base kernel (kernel lane), not in the pack. Most are
needed by the Mac track too, so the coordinator should schedule them once,
as K8/K9, with the Mac session's list:
| # | What | Needed by | Why |
|---|---|---|---|
| KP1 | **User VM API**: reserve / commit / protect / free / query anonymous regions at a chosen or kernel-picked address, **64 KiB reservation granularity** (what Windows programs expect from GetSystemInfo); demand-zero pages; guard pages; RW↔RX changes allowed, never W+X (a `PAGE_EXECUTE_READWRITE` request is refused: a **known incompatibility** for ATL thunks, detours and some JITs); every protection change while other threads run does a broadcast TLB invalidate (today only exit invalidates the ASID), and RW→RX does the I-cache sync (the HVF lesson); **map a file image without reading it whole** (K6's exec reads programs into one 4 MiB heap block, and real DLLs are bigger) | W2 | VirtualAlloc, heaps, DLL mapping, thread stacks (1 MiB reserve, grows by guard page) |
| KP2 | **Threads in a process**: create/exit/join, thread ids, per-thread EL0 frame/x18/TPIDR, process exit ends every thread, exec with threads | W4 | CreateThread; every real program |
| KP3 | **Wait on a user address** (futex-like) with timeout | W4 | WaitOnAddress, critical sections, SRW locks |
| KP4 | **User exception delivery**: a `fault` hook in `struct personality` that may rewrite the frame instead of killing (it gets the ESR class, FAR and the BRK immediate); a "return from handler" path that **forces** the restored SPSR to EL0t with only NZCV taken from the program (no DAIF, DIT, SS, BTYPE or PAN control) and checks the pc is a user address; kill/terminate a process or thread from outside | W4 | SEH, guard pages, stack overflow, TerminateProcess |
| KP5 | **Exec and personality hooks**: `exec_setup` (map extra pages, set first registers); a post-map **fixup step** for relocations; `exec_image` beyond 8 segments; a personality-private pointer in `struct process` + `proc_exit` hook; `thread_start`; a personality start-up block through spawn (command line, environment, handle list); a 32-bit personality exit value (Windows exit codes like 0xC0000005, 1602, 3010) next to the 0-255 native one; fd mapping/dup for children (redirected std handles); TPIDRRO_EL0 = CPU number | W1 (most), W5 (spawn block, dup, exit value) | TEB/PEB/x18, two images and a relocated exe at exec, CreateProcess, MSI exit codes |
| KP6 | **VFS**: names up to 255 bytes, paths up to 4 KiB, case-insensitive mounts, times and attributes, rename, files over 64 MiB, free-space query | W3 | Windows file names, installers |
| KP7 | **Persistent disk + file system** (virtio-blk first) | W5, W6 | registry and installed programs survive a reboot |
| KP8 | **Pipes** (with KP5's fd mapping for children) | W5 | CreatePipe, capturing a child's output |
| KP9 | Optional: EL0 read of the virtual counter (`CNTKCTL_EL1.EL0VCTEN`, timers stay off) | W3 | fast QueryPerformanceCounter; changes decision 004 (open question 3) |
| KP10 | **Wall-clock time** (a PL031 RTC on QEMU virt, or time from the host) and console extras: raw tty mode, a Ctrl-C notification | W3 (time), W5 (console) | FILETIME (`GetSystemTimeAsFileTime`, CRT `time()`), file times; `ReadConsoleInput`, `SetConsoleCtrlHandler` |
Plus the **K7 module API** must export what `nt.o` calls: binfmt and
personality register/unregister, VFS open/read/stat, page mapping with
protections and I-cache sync, uaccess copies, kmalloc, wait queues, clock,
thread/process creation, and the hooks above. The module API version
covers all of it.

### Milestones
Sizes: **S** < 1k lines, **M** 1-3k, **L** 3-8k, **XL** more (our code,
tests excluded). Each milestone ends with the project's definition of done
(host tests, boot cases, Sonnet review, mutation checks, docs) and reports
what it adds to the pack and to RAM.

**W0: test kit and PE parser (no kernel dependency, can start right after approval). S**
- `tools/win/`: make rules for ARM64 PE on the box (clang + lld-link,
  import libs from `.def` with llvm-dlltool); `c2o-crt0.lib` (`_tls_used`,
  `.CRT$XL*`, `__chkstk`, `mainCRTStartup` → `main`).
- `pe.c`: a pure PE32+ parser (headers, sections, data directories,
  relocations, imports, exports, TLS, `.pdata` lookup), compiled into both
  the kernel module and ntdll, written from the PE page.
- Tests (host): every test binary parsed and checked against
  `llvm-readobj` output (an independent oracle); 300,000 mutated images
  under ASan/UBSan, every accepted image re-checked against the rules the
  mapper relies on (no overlapping sections, RVAs inside SizeOfImage,
  relocations inside the image).
- Probes for later milestones: does lld-link make `/machine:arm64x` and
  `/machine:arm64ec` images, and what do their headers say (settles the
  ARM64X/EC rules above)? Re-read every number the parser uses on the PE
  page itself.

**W1: an ARM64 console `.exe` runs through our ntdll. M**
- Kernel module: `binfmt_pe` (probe `MZ` + `e_lfanew`, the rest in
  `load`), the PE mapper with the post-map relocation fixup (exe + ntdll at
  exec), the NT personality with gate `svc #0x4E`/x8, the "SVC must come
  from ntdll's text" check and a first call table (write to a console
  handle, terminate process, close, query the ABI version),
  TEB/PEB/process parameters, the TLS array at TEB+0x58, the main stack
  from the PE header, x18 = TEB.
- ntdll: loader for the exe's imports from ntdll only, TLS callbacks for
  the exe, entry call, `NtWriteFile`/`NtTerminateProcess` stubs.
- Refusals: x64/ARM64EC machines, PE32 (not PE32+), images that don't fit,
  W+X sections, relocations or directories outside the image: `ENOEXEC`.
- Kernel hooks: K7 (pack + module loading), KP5 (exec part). Images stay
  under K6's 4 MiB exec limit until KP1.
- Boot cases: `win-hello` (prints, exit code 0..255 seen by the shell),
  `win-tls` (callback runs before the entry, `__declspec(thread)` values,
  TEB+0x58), `win-x18` (x18 = TEB across system calls and preemption,
  4 CPUs and 1), `win-reloc` (exe linked at a base that is taken or
  unaligned and moved), `win-gate` (an NT program doing `svc #0xC2`, a
  native one doing `svc #0x4E`, and an NT program doing `svc #0x4E` from
  its own code instead of ntdll are all killed; a bystander runs on),
  `win-stack` (a 512 KiB frame walked by `__chkstk`),
  `win-bad` (damaged images refused with no kernel fault), each checking
  every page comes back.

**W2: DLLs and the loader. M**
- Kernel: the private "map image" call (KP1 regions).
- ntdll: LoadLibrary/GetProcAddress/FreeLibrary/GetModuleHandle,
  search order (app folder, System32, PATH; KnownDLLs = our pack's DLLs),
  `LoadLibraryEx` flags (`LOAD_LIBRARY_SEARCH_*`), `AddDllDirectory`,
  `SetDefaultDllDirectories`, imports by name, hint and ordinal,
  forwarders, API set table,
  DllMain in dependency order with the loader lock, static TLS for
  start-up DLLs and dynamic TLS for later ones, PEB_LDR_DATA lists,
  missing DLL/entry → the Windows status codes and a message.
- Tests: DLL chains and diamonds, a dependency cycle, forwarders by name
  and ordinal, `#ord` imports, a missing import, DllMain order log,
  DLL TLS, delay-load through a test helper, unload refcounts.

**W3: kernel32/kernelbase, our CRT, files and console. L**
- Kernel: NT file calls as thin forwarders to the VFS, plus share modes
  and the case-insensitive mount (KP6); memory calls (KP1); wall-clock
  time (KP10). Path translation lives in ntdll.
- ntdll: heap (our allocator on the VM calls; HeapAlloc semantics:
  16-byte alignment, zeroing flag, NULL on failure), Rtl strings and
  UTF-16, NTSTATUS → Win32 error mapping.
- kernelbase/kernel32, `ucrtbase.dll` + `vcruntime140.dll` subsets
  sized by the import lists of the test programs.
- Tests: host fuzz of path translation against a model (drive letters,
  `\\?\`, `..`, case folding, reserved names CON/NUL...), UTF-16↔UTF-8 on
  every code point and lone surrogates; boot: file I/O programs, a
  console echo program, and **real programs built from open source with
  llvm-mingw** (e.g. a Lua interpreter or the sqlite3 shell), run against
  our CRT.

**W4: threads, synchronisation and exceptions. L**
- Kernel: KP2, KP3, KP4; NT events/mutants/semaphores and multi-object
  waits; exception delivery (CONTEXT and EXCEPTION_RECORD built below
  `sp - 16`). Fault mapping, each with a boot case: data/instruction abort
  → STATUS_ACCESS_VIOLATION (ExceptionInformation = read/write/execute
  flag and address), a touched guard page → STATUS_GUARD_PAGE_VIOLATION
  (or STATUS_STACK_OVERFLOW at the end of the stack reserve), alignment
  fault → STATUS_DATATYPE_MISALIGNMENT, undefined instruction →
  STATUS_ILLEGAL_INSTRUCTION, BRK `#0xF000` → STATUS_BREAKPOINT, `#0xF003`
  → fast fail (terminate, no handlers), any other BRK immediate →
  STATUS_BREAKPOINT until a program shows otherwise. No FP exception traps:
  the ABI requires the FPCR trap-enable bits to stay 0.
- ntdll: thread start (TEB per thread, DLL_THREAD_ATTACH, TLS slots), the
  `.pdata`/`.xdata` unwinder, RtlDispatchException-style dispatch,
  `__C_specific_handler`, vectored handlers, the unhandled exception
  filter, the Rtl unwind exports llvm-mingw programs use
  (`RtlLookupFunctionEntry`, `RtlVirtualUnwind`, `RtlUnwindEx`,
  `RtlCaptureContext`, `RtlRestoreContext`, `RtlAddFunctionTable`,
  `RaiseException`); `__CxxFrameHandler3` in our vcruntime (once open
  question 13 settles its source); stack growth through the
  guard page and STATUS_STACK_OVERFLOW.
- Tests: host: the unwinder on thousands of clang-generated functions.
  `llvm-readobj --unwind` only checks *decoding*; the semantic oracle is
  running each function under a test harness, stopping at every
  instruction (mid-prolog and mid-epilog included), unwinding one frame
  and comparing the recovered callee-saved registers, caller sp and lr
  with the values recorded at entry (and with a frame-pointer chain walk).
  Microsoft's worked examples 2 and 3 don't decode to their own comments,
  so they are not used as vectors. Boot: access
  violation caught by `__try`, nested handlers and `__finally`, C++ throw
  across DLLs, stack overflow, 8 threads on a critical section, SRW and
  WaitOnAddress stress on 4 CPUs and 1, WaitForMultipleObjects, thread
  exit codes.

**W5: registry, processes, resources. M-L**
- Kernel: CreateProcess through KP5's start-up block (command line,
  environment, inherited std handles with fd mapping; waiting on a process
  handle; 32-bit exit codes), pipes (KP8), named objects.
- Registry store per open question 2 (in the module, or a user-space
  server over pipes): keys, values, the documented limits, a size quota,
  persistence to `C2OREG1` files (write new, then rename) when KP7 exists.
- User: advapi32 Reg*, a `reg`-like tool with `.reg` import/export,
  `.rsrc` (version info, string tables, manifests read but ignored),
  default hives.
- Tests: host: the registry against a model under random operations
  (200,000) and the hive file under a 300,000-input fuzz; boot: registry
  programs, a parent starting children with redirected output, exit codes.

**W6: `.msi` install (console, no UI). L**
- Our `msiexec.exe` (an ARM64 PE): CFB reader ([MS-CFB]), MSI storage
  (from our own black-box spec), Summary Information ([MS-OLEPS]), tables,
  properties, conditions, formatted strings, Directory resolution, CAB with
  MSZIP (shares phase 7's inflate), the minimal standard actions,
  RegisterProduct/PublishProduct to the Uninstall key, uninstall; custom
  actions per open question 8 in a separate process.
- Tests: host: CFB, CAB and MSZIP parsers under 300,000-input fuzzes,
  CFB against hand-built files for every sector size; MSI tables read from
  packages with known `.idt` contents; boot: install, run and uninstall a
  test product (files, registry, Uninstall entry), a damaged package fails
  cleanly with nothing half-installed.

**W7: more installers. M**
- LZX for CAB (Cabinet SDK section; cross-checked with packages made by
  Microsoft's own tools), Quantum refused with a clear message. Inno Setup
  and NSIS after phase 5 (run the stub under the translator first).

**W8: GUI: user32/gdi32 over the C2O window server. XL (needs the window server)**
- MessageBoxW; a window with WM_PAINT and GDI text; dialogs from resources;
  timers; common controls (comctl32 v6 subset); OFL fonts.

**W9: x64 `.exe` via the shared translator (phase 5)**, with ARM64X-style
thunks so translated code calls our native DLLs. Outside this plan.

### Test programs (W0-W6)
All ours, built on the box, committed as source only:
`hello` (no CRT), `tls`, `x18`, `reloc`, `gate`, `dllchain/*`,
`fileio`, `echo`, `heap`, `threads`, `sync`, `seh`, `cxxeh`, `stackov`,
`reg`, `spawn`, `msi/*` (test products). Then real open-source programs
built with llvm-mingw (W3+), and downloaded third-party ARM64 builds only
as inputs, with Lao's yes for each download.

### Additions proposed for docs/CLEANROOM.md
(Owned by the coordinator; proposed here, not edited.)
- Allowed for Windows: learn.microsoft.com Win32/WDK/CRT/ABI pages, the
  [MS-*] Open Specifications, Microsoft devblogs (The Old New Thing),
  and, if Lao agrees, `microsoft/win32metadata` (MIT `.winmd`),
  `microsoft/STL` and LLVM's Microsoft C++ ABI docs (open question 13).
- Community references (Geoff Chappell, ntdoc.m417z.com): facts only,
  marked "community" in the file header, each such fact covered by a test.
- Not allowed: Wine, ReactOS, msitools, libmspack, 7-Zip, innoextract,
  the Rust `msi` crate, mingw-w64 runtime/header code in C2O's source
  (llvm-mingw may still *build* test programs); copying Windows SDK/WDK
  headers; disassembling Windows DLLs; shipping or fetching Microsoft
  DLLs or fonts.
- Formats Microsoft doesn't document (MSI storage) are derived from our
  own experiments, written up with each experiment as a C2O spec.

## Risks & unknowns
- **Size:** Win32 is enormous. Each milestone is scoped by what its test
  programs import, never "all of kernel32". Real apps will hit missing
  functions constantly; ntdll should log every unresolved import by name
  so the gap list comes from real programs.
- **Undocumented ABI corners** (TEB/PEB fields, KUSER_SHARED_DATA, CRT
  internals) rest on community sources; a test per field, and a Windows
  11 ARM VM as an oracle would turn guesses into observations (open
  question 5).
- **Kernel prerequisites** (KP1-KP10) are bigger than W1-W3 themselves and
  belong to the kernel lane; if they slip, the Windows track stalls after
  W1. They are shared with the Mac track, which halves the risk.
- **C++ apps:** MSVC-built C++ programs need `msvcp140` and the FH3/FH4
  exception tables, which Microsoft doesn't document (open question 13).
- **Known refusals** (each gives a clear message, not a silent hang):
  x64/ARM64EC images until phase 5, W+X memory (`PAGE_EXECUTE_READWRITE`),
  EL0 cycle-counter reads, inlined system calls, VBScript/JScript MSI
  actions, Quantum CABs, KUSER_SHARED_DATA reads until it is kept current.
- **RAM:** without shared image pages every process copies its DLLs
  (our DLLs are small at first). Sharing read-only image pages between
  processes is a later kernel improvement.
- **MSI storage** may hold corners our experiments miss (long string
  references, very large tables): fuzzing plus real packages as tests.
- **Persistence:** until KP7, installs and the registry live in RAM only.

## Open questions for Lao
1. **Gate:** the coordinator assigns it; the plan asks for `svc #0x4E`,
   number in x8, plus the "only from ntdll's text" check. Any objection?
2. **Registry:** in the NT kernel module, or a user-space registry server
   over pipes (the plan leans to the server once pipes exist)?
3. **Counter at EL0:** allow programs to read the virtual counter
   (`CNTKCTL_EL1.EL0VCTEN = 1`, timers still off)? It changes decision
   004; without it QueryPerformanceCounter is a system call.
4. **MSI storage:** derive it by black-box experiments on packages made
   by Microsoft's own tools (needs the Windows VM of question 5) and real
   vendor packages? `wixl` output alone can't be the oracle.
5. **Windows 11 ARM VM** in UTM as a test oracle (needs a Windows licence)?
6. **llvm-mingw** `20261117` on the box (a new external tool) to build
   real open-source programs for W3+?
7. **Third-party ARM64 binaries** (7-Zip, Git for Windows, Python...) as
   test inputs: downloaded with your yes, never committed. OK?
8. **MSI custom actions** that run code: run them in a separate process
   after asking the user, or refuse until C2O has users and permissions?
9. **ARM64X/ARM64EC:** the plan loads ARM64X DLLs as plain ARM64 and
   refuses machine 0x8664 (x64 and ARM64EC) until phase 5. Agree?
10. **Kernel prerequisites KP1-KP10:** have the coordinator plan them as
    K8/K9 together with the Mac track?
11. **Drives and layout:** `C:` = `/win/c` for the whole system, with a
    fixed layout for the folders programs and installers ask for
    (`C:\Windows\System32`, `C:\Program Files`, `C:\ProgramData`,
    `C:\Users\<name>\AppData\Local`, `...\Temp`); one user until C2O
    has users. OK?
12. **win32metadata** (Microsoft's MIT `.winmd`) as an allowed source of
    signatures and struct layouts?
13. **C++ runtime sources:** may we use Microsoft's public `microsoft/STL`
    repository (licence to check) and LLVM's public Microsoft C++ ABI /
    WinEH documentation for `msvcp140`/`vcruntime140` C++ exception tables,
    which Microsoft doesn't document? Without them, MSVC-built C++ apps
    stay out of reach.

## Next steps
- [x] Lao approved the plan (2026-12-01).
- [ ] The coordinator assigns the gate
      and updates CLEANROOM.md and the kernel lane (KP1-KP10).
- [ ] W0 can start at once (no kernel dependency): test kit, `pe.c`, host
      tests. Before code, re-read the exact numbers on each Microsoft page
      the milestone uses (the notes came through summarising fetches).
- [ ] W1 after K7 part 2 and KP5's exec hooks.
- [ ] Decision file (next free number) for the kernel/ntdll split, the
      gate and the private call table, written with W1.

## Sources (main ones; full tables in the EXTERNAL files)
| Source | URL | Date | Key takeaway |
|---|---|---|---|
| PE format | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | 2026-09-10 | headers, relocations, imports, exports, TLS, machines |
| ARM64 exception handling | https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling | 2026-10-14 | .pdata/.xdata, unwind codes |
| ARM64 ABI conventions | https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions | upd. 2025-11-05 | x18 = TEB, red zone, __chkstk x15, TPIDRRO_EL0 |
| ARM64EC ABI | https://learn.microsoft.com/en-us/windows/arm/arm64ec-abi | upd. 2025-11-05 | EC registers, 0xA641 object-only |
| Arm64X PE files | https://learn.microsoft.com/en-us/windows/arm/arm64x-pe | — | ARM64X loads as plain ARM64 |
| /DYNAMICBASE | https://learn.microsoft.com/en-us/cpp/build/reference/dynamicbase-use-address-space-layout-randomization | — | ASLR can't be off on ARM64 |
| DLL search order | https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order | — | 12-step order, name-only dependencies |
| DLL best practices | https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-best-practices | — | loader lock rules |
| API set loader operation | https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation | 2026-09-03 | contract resolution |
| NtCreateFile / ZwCreateFile | https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntcreatefile | upd. 2025-08-15 | native file API |
| Console handles | https://learn.microsoft.com/en-us/windows/console/console-handles | upd. 2026-11-09 | FILE_DEVICE_CONSOLE |
| Classic vs VT | https://learn.microsoft.com/en-us/windows/console/classic-vs-vt | upd. 2025-08-05 | VT recommended |
| UCRT deployment | https://learn.microsoft.com/en-us/cpp/windows/universal-crt-deployment | 2022-02-07 | UCRT is an OS component |
| Redistributing VC++ files | https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files | 2026-04-13 | only licensed VS users may redistribute |
| Registry element size limits | https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-element-size-limits | — | 255 / 16,383 / depth 512 |
| [MS-CFB] | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/ | 13.0, 2026-10-26 | compound files |
| Windows Installer | https://learn.microsoft.com/en-us/windows/win32/msi/ | upd. 2025 | tables, actions, custom actions |
| Template / Page Count summary | https://learn.microsoft.com/en-us/windows/win32/msi/template-summary | 2021-03-22 | `Arm64;lang`, PageCount ≥ 500 |
| Cabinet SDK (archived) | https://learn.microsoft.com/en-us/previous-versions/bb417343(v=msdn.10) | — | CAB layout, LZX |
| [MS-MCI] | https://learn.microsoft.com/en-us/openspecs/exchange_server_protocols/ms-mci/3048c471-f739-4d30-bcb3-a962cfe84a69 | upd. 2025-03-18 | MSZIP |
| Open Specifications Promise | https://learn.microsoft.com/en-us/openspecs/dev_center/ms-devcentlp/1c24c7c8-28b0-4ce1-a47d-95fe1ff504bc | — | patent promise, covered list |
| Google v. Oracle | https://www.supremecourt.gov/opinions/20pdf/18-956_d18f.pdf | 2021-04-05 | API reimplementation fair use |
| llvm-mingw releases | https://github.com/mstorsjo/llvm-mingw/releases | 2026-11-18 | 20261117, LLVM 23.1.6 |
| Own probe | [EXTERNAL-toolchain-probe.md](EXTERNAL-toolchain-probe.md) | 2026-12-01 | toolchain works; TEB+0x58; BRK codes |
