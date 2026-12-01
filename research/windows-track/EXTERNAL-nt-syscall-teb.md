# EXTERNAL notes: NT syscall entry, x18/TEB, TEB/PEB layout, KUSER_SHARED_DATA (Windows on ARM64)

Read 2026-12-01 by a Haiku research agent.

Scope: public Microsoft docs first, then community sources (labelled "community"). No Wine or ReactOS source was read. Every offset or number below is tied to a URL; anything I could not confirm is marked UNVERIFIED. Offsets I derived by arithmetic from a Microsoft struct syntax are labelled DERIVED.

---

## Q1. How ARM64 Windows enters the kernel from user mode

### Microsoft-confirmed (ABI level only)
- Integer args: x0-x7 are "Parameter/Result scratch registers"; further args go on the stack. Stage C rules 7 and 15 place integer args in x[NGRN] while NGRN < 8, then in memory. (MS ABI page)
- Integral return values are in x0. (MS ABI page, "Return values")
- x8 is listed as volatile "Parameter/Result scratch". Microsoft uses x8 for the result-address pointer of large aggregate returns. Microsoft does NOT say anything about x8 being a syscall-number register. (MS ABI page)
- Microsoft's ABI page never mentions system calls, ntdll, svc, or the syscall number. (MS ABI page, read in full)

### Syscall stub instruction sequence: community evidence, conflicting
- **Community, strongest:** NTSleuth (xaitax) states the ARM64 syscall instruction is SVC, and its example shows an ntdll ARM64 stub as raw bytes `01 18 00 d4 c0 03 5f d6`. My own decode of those bytes: `0xD4001801` = `svc #0xC0` (imm16 = 0x1801 >> 5 = 0xC0, the SVC encoding base is 0xD4000001), and `0xD65F03C0` = `ret`. The page labels that stub as NtCreateProcess with number 0xC0 (192). Its sample run is "Target OS: 10.0.26220.5770 (ARM64)". So in this example the number is in the SVC immediate, not in a register. (NTSleuth, date not shown, v1.0.0)
- **Community, 2018:** The gracefulbits post "System call dispatching for Windows on ARM64" (2018-07-26) shows the ntdll stub for NtDeviceIoControlFile as two instructions: `SVC 7` then `RET`. It says the kernel reads the immediate from the exception syndrome (ISS), and the dispatcher runs `AND X8, X16, #0xFFF ; X8 = syscall#`. (gracefulbits; author not named on the page I read)
- **Community, conflicting:** SysWhispers4 README lists the ARM64 target as `svc #0` with the SSN in `w8`. (SysWhispers4 README, date not shown.) A tutorial page (AICollection, last modified 2024-12-15, no source cited) shows `mov x8, #3` + `svc #0` for NtReadFile, and it has internal inconsistencies (it says numbers differ by build, and its stub passes 0 as "current process"). Treat the w8/x8 claims as the weaker side.
- **Verdict so far:** Two community reads (NTSleuth, gracefulbits) agree that the ARM64 Windows number sits in the SVC immediate. The `w8` claims come from a red-team tool README and an uncited tutorial. Neither is confirmed against a Microsoft source or a disassembly I ran. UNVERIFIED that every current build (Windows 11 24H2 / 26H1) uses the immediate form for every stub. Action: disassemble ntdll.dll from an ARM64 Windows build (e.g. with `llvm-objdump`) before designing the C2O stub.
- x64 for contrast (community, hammertux, 2024-09-24): number in EAX, then `syscall`. This is x64 only.

### What a C2O ntdll must do
- Our ntdll and our kernel agree on the convention, so we are free to pick one. The design point is that real program code never sees our numbers. This is a design note, not a fact about Windows.

---

## Q2. Syscall numbers change between builds; only ntdll/win32u should syscall

### Numbers change between builds
- Community, evilsocket (Simone Margaritelli, 2014-02-11): "on every Windows version, and among each service pack too syscall numbers may vary." He also notes there is no official Microsoft API to retrieve the numbers, so they must be read from ntdll at runtime or from the file on disk. (evilsocket)
- Community, hfiref0x SyscallTables (GitHub README, copyright 2018-2026): publishes separate ARM64 ntoskrnl and win32k tables per build (ntoskrnl: 16299, 17134, 19041, 22631, 26100, 28000; win32k: 22000, 22631, 26100, 28000). Per-build tables are only needed if numbers change. The README does not state this explicitly. (github.com/hfiref0x/SyscallTables)
- Community, NTSleuth sample ARM64 number 0xC0 for NtCreateProcess is tied to build 10.0.26220.5770. A single example; not proof of a diff.
- Microsoft: no public statement found. UNVERIFIED that Microsoft documents numbers as unstable. (Microsoft docs searched; none found.)

### Only ntdll/win32u should syscall
- Not confirmed from Microsoft. The MS ABI page does not say it. UNVERIFIED.
- Community, NTSleuth: enumerates syscall stubs in ntdll.dll, win32u.dll, and WOW64 variants. That describes where stubs live, not a rule.
- Community, evilsocket: describes sysenter being "called directly by the NT API" and says raw syscalls are "unusual and unnecessarily uncomfortable". Not a rule.
- Community, Chappell (TEB/PEB pages): well-written higher-level code should call API functions instead of reading structures directly. That is about structs, not syscalls.

---

## Q3. x18, TPIDR registers, NtCurrentTeb, intrinsics

### Microsoft (MS ABI page, ms.date 2025-04-08, updated 2025-11-05)
- x18: "Reserved platform register: in kernel mode, points to KPCR for the current processor; In user mode, points to TEB". Volatility column is "N/A".
- System registers (MS ABI page table):
  - TPIDR_EL0: "Reserved."
  - TPIDRRO_EL0: "Contains CPU number for current processor."
  - TPIDR_EL1: "Points to KPCR structure for current processor."
- So per Microsoft, TPIDRRO_EL0 is the user-readable CPU number and TPIDR_EL0 is reserved. Microsoft does NOT say TPIDR_EL0 holds the TEB. UNVERIFIED whether Windows ARM64 stores the TEB in TPIDR_EL0 at all. Do not rely on it for C2O; use x18 as the ABI says.
- The MS exception handling page (ms.date 2026-10-14) was read in full; it does not mention x18 or the TEB.

### NtCurrentTeb and intrinsics
- Community, Old New Thing (Microsoft devblogs, 2022-09-19): the ARM64 NtCurrentTeb is `return (struct _TEB *)__getReg(18); // register x18`. The post's table shows the ARM64 TEB-relative form as `ldr x0, [x18, #n]`. (devblogs.microsoft.com/oldnewthing/20220919-00/?p=107195)
- Microsoft intrinsics list (ms.date 2019-11-14, updated 2025-11-05): `__getReg(int)` returns `unsigned __int64`. `__setReg`, `__getCallerReg`, `__setCallerReg`, `__readx18byte/word/dword/qword(unsigned long)`, `__writex18*`, `__addx18*`, `__incx18*` are all listed. `_ReadStatusReg(int)` maps to MRS and `_WriteStatusReg` to MSR. The page does not describe x18 semantics; the names show the intent. (learn.microsoft.com/en-us/cpp/intrinsics/arm64-intrinsics)
- So C2O's user-side ntdll should read the TEB as `x18`, and our own pointer offsets must not assume Microsoft's constants without checking.

---

## Q4. TEB layout (64-bit)

### Microsoft: winternl.h TEB syntax (ms.date 2018-12-05, updated 2024-05-29)
- Syntax: `PVOID Reserved1[12]; PPEB ProcessEnvironmentBlock; PVOID Reserved2[399]; BYTE Reserved3[1952]; PVOID TlsSlots[64]; BYTE Reserved4[8]; PVOID Reserved5[26]; PVOID ReservedForOle; PVOID Reserved6[4]; PVOID TlsExpansionSlots;`
- Page says: "This structure may be altered in future versions of Windows. Do not assume a maximum size." Only ProcessEnvironmentBlock, TlsSlots, TlsExpansionSlots and ReservedForOle are named; the rest are "Reserved". No offsets are given. Min client Windows XP (desktop apps only).
- Microsoft says: "You should not directly access this structure." Use TlsGetValue for TlsSlots and TlsExpansionSlots, and CoGetContextToken for ReservedForOle.

### Community: Geoff Chappell TEB page (x64 columns; date not shown)
Offsets as printed on the page (x64):

| Field | Offset |
|---|---|
| NtTib (NT_TIB) | 0x00 |
| ClientId | 0x40 |
| ThreadLocalStoragePointer | 0x58 |
| ProcessEnvironmentBlock | 0x60 |
| LastErrorValue | 0x68 |
| CountOfOwnedCriticalSections | 0x6C |
| CsrClientThread | 0x70 |
| Win32ThreadInfo | 0x78 |
| CurrentLocale | 0x108 |
| FpSoftwareStatusRegister | 0x10C |
| ReservedForDebuggerInstrumentation[0x10] | 0x110 |
| ActivationContextStackPointer | 0x2C8 |
| GdiTebBatch | 0x2F0 |
| LastStatusValue | 0x1250 |
| StaticUnicodeString | 0x1258 |
| StaticUnicodeBuffer | 0x1268 |
| DeallocationStack | 0x1478 |
| TlsSlots[0x40] | 0x1480 |
| TlsLinks | 0x1680 |
| Vdm | 0x1690 |
| ReservedForNtRpc | 0x1698 |
| ActivityId (GUID) | 0x1710 |
| ReservedForPerf | 0x1750 |
| ReservedForOle | 0x1758 |
| WaitingOnLoaderLock | 0x1760 |
| NlsCache | 0x17A0 |
| ActiveFrame | 0x17C0 |
| FlsData | 0x17C8 |
| TlsExpansionSlots | 0x1780 |

Chappell's TEB page notes its x64 TEB size is 0x1838 for "10.0 to 2004". It does not mention ARM64.

### Cross-check (DERIVED, my arithmetic on the MS syntax with 8-byte pointers)
- ProcessEnvironmentBlock = 12 pointers * 8 = 0x60. Matches Chappell.
- TlsSlots = 0x60 + 8 + 399*8 + 1952 = 0x1480. Matches Chappell.
- TlsExpansionSlots = 0x1480 + 64*8 + 8 + 26*8 + 8 + 4*8 = 0x1780. Matches Chappell.
- So the 64-bit offsets in the MS syntax agree with Chappell's table. This is an x64 layout check only.

### NT_TIB (first part of TEB)
- Field order (windows-docs-rs NT_TIB64, crate windows 0.62.2): ExceptionList, StackBase, StackLimit, SubSystemTib, Anonymous (union: FiberData/Version), ArbitraryUserPointer, Self_. The page gives no offsets, only u64 types. (https://microsoft.github.io/windows-docs-rs/doc/windows/Win32/System/SystemServices/struct.NT_TIB64.html)
- Chappell says NtTib is at 0x00 of the TEB.
- DERIVED from field order with 8-byte fields: ExceptionList 0x00, StackBase 0x08, StackLimit 0x10, SubSystemTib 0x18, union 0x20, ArbitraryUserPointer 0x28, Self 0x30. This matches the offsets in the request, but I did not read a page that prints them. Mark as derived.
- The Chappell NT_TIB URL I tried returned 404; Chappell's TEB page is the source I could open. The Microsoft NT_TIB Learn URL I tried also returned 404.

### Items I could not confirm
- EnvironmentPointer: not on Chappell's TEB list I read. UNVERIFIED (the request says it is at 0x38; I could not confirm from a page I read).
- ActiveRpcHandle: not in any page I read. UNVERIFIED offset.
- ARM64 TEB offsets (same as x64?): no source I read gives ARM64 TEB offsets. The MS ABI and the Old New Thing post show x18 is the TEB base, nothing about offsets. UNVERIFIED that ARM64 uses the same layout.

---

## Q5. PEB and RTL_USER_PROCESS_PARAMETERS

### PEB, Microsoft (ms.date 2018-12-05)
- MS "Remarks" gives the 64-bit syntax: `BYTE Reserved1[2]; BYTE BeingDebugged; BYTE Reserved2[21]; PPEB_LDR_DATA LoaderData; PRTL_USER_PROCESS_PARAMETERS ProcessParameters; BYTE Reserved3[520]; PPS_POST_PROCESS_INIT_ROUTINE PostProcessInitRoutine; BYTE Reserved4[136]; ULONG SessionId;`
- Official names in MS: BeingDebugged, Ldr (named LoaderData in the 64-bit remarks), ProcessParameters, PostProcessInitRoutine ("Not supported"), SessionId. Doc says the layout "may change in the future", and to use CheckRemoteDebuggerPresent instead of BeingDebugged.
- DERIVED from MS 64-bit syntax: BeingDebugged 0x02; LoaderData 0x18; ProcessParameters 0x20; PostProcessInitRoutine 0x230; SessionId 0x2C0. The SessionId value matches Chappell.

### PEB, Chappell (x64 offsets as printed)
- BeingDebugged 0x02; ImageBaseAddress 0x10; Ldr 0x18; ProcessParameters 0x20; ProcessHeap 0x30; TlsBitmap 0x78; NumberOfProcessors 0xB8; NtGlobalFlag 0xBC; OSMajorVersion 0x118; OSMinorVersion 0x11C; OSBuildNumber 0x120; SessionId 0x2C0.
- ImageBaseAddress, ProcessHeap, TlsBitmap, NumberOfProcessors, NtGlobalFlag and OS version fields are NOT in the MS syntax. They come only from Chappell (community). UNVERIFIED against a second source.

### RTL_USER_PROCESS_PARAMETERS
- Microsoft (ms.date 2018-12-05, updated 2024-02-22) documents only: `BYTE Reserved1[16]; PVOID Reserved2[10]; UNICODE_STRING ImagePathName; UNICODE_STRING CommandLine;`. Only ImagePathName and CommandLine are named, and the page says the structure "may be altered in future versions".
- DERIVED from MS syntax (16 bytes + 10 pointers = 96 = 0x60): ImagePathName 0x60, CommandLine 0x70 on x64. Matches Chappell.
- Chappell (community, page created 2022-08-04; x64 offsets as printed): MaximumLength 0x00, Length 0x04, Flags 0x08, DebugFlags 0x0C, ConsoleHandle 0x10, ConsoleFlags 0x18, StandardInput 0x20, StandardOutput 0x28, StandardError 0x30, CurrentDirectory 0x38, DllPath 0x50, ImagePathName 0x60, CommandLine 0x70, Environment 0x80, StartingX 0x88, StartingY 0x8C, CountX 0x90, CountY 0x94, CountCharsX 0x98, CountCharsY 0x9C, FillAttribute 0xA0, WindowFlags 0xA4, ShowWindowFlags 0xA8, WindowTitle 0xB0, DesktopInfo 0xC0, ShellInfo 0xD0, RuntimeData 0xE0, CurrentDirectories 0xF0, EnvironmentSize 0x3F0, EnvironmentVersion 0x3F8, PackageDependencyData 0x400, ProcessGroupId 0x408, LoaderThreads 0x40C, RedirectionDllName 0x410, HeapPartitionName 0x420, DefaultThreadpoolCpuSetMasks 0x430, DefaultThreadpoolCpuSetMaskCount 0x438, DefaultThreadpoolThreadMaximum 0x43C.
- Official vs community: only ImagePathName and CommandLine are in winternl.h. Everything else is community and version-dependent per Chappell's version tags.
- ConsoleHandle, StandardInput/Output/Error, CurrentDirectory, DllPath, Environment: community only (Chappell). UNVERIFIED on ARM64.

---

## Q6. KUSER_SHARED_DATA at 0x7FFE0000

### Address
- MSRC blog (Rohit Mothe, 2022-04-05): KUSER_SHARED_DATA "is mapped at a fixed, hardcoded address in both kernel and user side of VAS." On 64-bit Windows, kernel 0xFFFFF78000000000 and user 0x7FFE0000. The user-mode mapping is read-only; MSRC describes a randomized writable alias for NTOS only. (microsoft.com/en-us/msrc/blog/2022/04/randomizing-the-kuser_shared_data-structure-on-windows)
- Chappell (page created 2016-05-02, modified 2023-03-02): the read-only user-mode address is 0x7FFE0000 "both in 32-bit and 64-bit Windows". He says formal definitions in the WDK/SDK are in KS386.INC and KSAMD64.INC, and that NTARM.H defines the user-mode address for ARM processors. He says formal support "is published only for the ARM processors". ARM64 is not discussed as its own case.
- ntdoc (community, "as verified on 2025-09"): "in all but the Minimal processes at 0x7FFE'0000". ImageNumberLow/High = 0x8664 for x64, 0xAA64 for ARM64. So the structure exists on ARM64. (ntdoc.m417z.com/kuser_shared_data)

### Documented?
- Microsoft Learn: the only Microsoft page I read is `!kuser (WinDbg)` (ms.date 2017-05-23, updated 2024-04-03). It shows the output `_KUSER_SHARED_DATA at 7ffe0000` and calls the structure "the shared user-mode page". It does not list fields. (learn.microsoft.com/en-us/windows-hardware/drivers/debugger/-kuser)
- ntdoc (community): "partially documented in Windows Driver Kit" and "almost all Microsoft documentation for this structure is either outdated, useless, or downright incorrect" (verified 2025-09).
- Chappell: the structure "is documented, but only as a very recent development" (Microsoft date 2019-08-19), and a C definition has been in NTDDK.H since the Windows 2000 DDK. Chappell says Microsoft's header changes across versions are not tracked.
- windows-docs-rs (generated bindings, crate windows 0.62.2) lists `InterruptTime: KSYSTEM_TIME`, `SystemTime: KSYSTEM_TIME`, `NtMajorVersion: u32`, `ProcessorFeatures: [bool; 64]`, plus `TickCountLowDeprecated: u32`, `TickCountMultiplier: u32`. There is no field named `TickCount` in the bindings. (microsoft.github.io/windows-docs-rs/.../struct.KUSER_SHARED_DATA.html)

### Fields user-mode code reads
- Time: TickCount/InterruptTime/SystemTime. ntdoc: GetTickCount = `(TickCountMultiplier × TickCountQuad) >> 0x18`; TickCountQuad increments every 15.625 ms on virtually all systems. InterruptTime is "Number of centums (100 ns units) since system start." SystemTime is "UTC System Time. Number of centums since 1601-01-01." (ntdoc)
- NtMajorVersion: ntdoc says hardcoded to 10.0 since Win10, "stays as such in win11". Chappell lists ImageNumberLow/High checked by CreateProcess in 3.51-5.2.
- ProcessorFeatures: ntdoc says it is used by `kernelbase!IsProcessorFeaturePresent`. Chappell says read through IsProcessorFeaturePresent and related exports.
- Chappell: TimeZoneBias is read by GetSystemTimeAsFileTime and timeGetTime paths. Community.
- Offsets: a search snippet gave InterruptTime/SystemTime at 0x008/0x014 and TickCount at 0x320 with TickCountMultiplier at 0x4. I did not read a page that prints these, so they are UNVERIFIED. Do not hard-code them.
- ARM64-specific: ntdoc says ARM64 `TestRetInstruction` is 0 (x64 is 0xC3). "Since win11 24H2, ARM64 oskernel tries to ignore this field" (XState). UNVERIFIED for the other fields on ARM64.

---

## Key gotchas for C2O
- Community sources disagree on where the ARM64 syscall number sits (SVC immediate vs w8). Verify with a disassembly of an ARM64 ntdll on the target build before designing our stub.
- Microsoft's public docs give only the ABI, TEB/PEB reserved syntax, and the x18 rule. Real offsets come from community (Chappell) and are x64-only as far as I could read.
- The MS TEB/PEB pages say the structures may change and to not assume sizes. We should use our own clean layout and not claim compatibility with Microsoft's reserved fields beyond what programs read.
- TPIDRRO_EL0 is documented by Microsoft as the CPU number, not the TEB. Do not design C2O around TPIDR_EL0 holding the TEB.
- Chappell's TEB/PEB/RTL pages mark many fields by version. For C2O, pick a single Windows build target before copying offsets.

## Unverified
- Syscall number in SVC immediate on all current ARM64 Windows builds (only two community sources, one of which is 2018).
- That Windows ARM64 user mode uses only x18 (not TPIDR_EL0) for the TEB.
- ARM64 TEB offsets are the same as x64 (no source read).
- EnvironmentPointer and ActiveRpcHandle offsets.
- PEB ImageBaseAddress/ProcessHeap/TlsBitmap/NumberOfProcessors/NtGlobalFlag/OS version offsets (Chappell only, x64).
- RTL_USER_PROCESS_PARAMETERS beyond ImagePathName/CommandLine (Chappell only, version-tagged).
- KUSER_SHARED_DATA TickCount offset 0x320 and InterruptTime/SystemTime 0x08/0x14 (search snippet only).
- "Only ntdll/win32u should make syscalls" (no Microsoft statement found).
- Microsoft statement that syscall numbers change between builds (only community sources found).
- j00ru syscall tables: search snippets suggested x86/x64 only; I did not open them and do not cite them.
- Microsoft NT_TIB Learn page URL returned 404; no Microsoft NT_TIB offsets confirmed.

## Sources

| Title | URL | Page date (as shown) | What it gave |
|---|---|---|---|
| Overview of ARM64 ABI conventions (MS) | https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions | ms.date 2025-04-08, updated 2025-11-05 | x0-x7 args, x0 return, x18 = KPCR/TEB, TPIDR_EL0 reserved, TPIDRRO_EL0 = CPU number, no syscall text |
| TEB structure (winternl.h) (MS) | https://learn.microsoft.com/en-us/windows/win32/api/winternl/ns-winternl-teb | 2018-12-05, updated 2024-05-29 | TEB syntax with reserved arrays, ProcessEnvironmentBlock, TlsSlots, TlsExpansionSlots; "may change" |
| PEB structure (winternl.h) (MS) | https://learn.microsoft.com/en-us/windows/win32/api/winternl/ns-winternl-peb | 2018-12-05, updated 2024-05-29 | PEB 32-bit and 64-bit remarks syntax; BeingDebugged, LoaderData, ProcessParameters, SessionId |
| RTL_USER_PROCESS_PARAMETERS (winternl.h) (MS) | https://learn.microsoft.com/en-us/windows/desktop/api/Winternl/ns-winternl-rtl_user_process_parameters | 2018-12-05, updated 2024-02-22 | Only Reserved1[16], Reserved2[10], ImagePathName, CommandLine |
| ARM64 intrinsics (MS) | https://learn.microsoft.com/en-us/cpp/intrinsics/arm64-intrinsics | ms.date 2019-11-14, updated 2025-11-05 | __getReg, __readx18*, __writex18*, _ReadStatusReg/_WriteStatusReg; no x18 semantics |
| Arm64 exception handling (MS) | https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling | ms.date 2026-10-14 | Unwind/pdata rules; no x18, TEB or syscall text (checked) |
| !kuser (WinDbg) (MS) | https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/-kuser | 2017-05-23, updated 2024-04-03 | "_KUSER_SHARED_DATA at 7ffe0000"; no field list |
| Randomizing the KUSER_SHARED_DATA structure (MSRC blog) | https://www.microsoft.com/en-us/msrc/blog/2022/04/randomizing-the-kuser_shared_data-structure-on-windows | 2022-04-05 | Fixed user address 0x7FFE0000, read-only user mapping, fixed field offsets claim |
| System call dispatching for Windows on ARM64 (community, gracefulbits) | https://gracefulbits.wordpress.com/2018/07/26/system-call-dispatching-for-windows-on-arm64/ | 2018-07-26 (updated 2018-07-31) | ntdll stub `SVC 7; RET`; ISS holds immediate; kernel `AND X8, X16, #0xFFF` |
| On Windows syscall mechanism and syscall numbers extraction methods (community, evilsocket) | https://evilsocket.net/2014/02/11/On-Windows-syscall-mechanism-and-syscall-numbers-extraction-methods | 2014-02-11 | Numbers "may vary" per version/SP; no official API |
| Old New Thing: NtCurrentTeb on ARM64 (MS devblogs) | https://devblogs.microsoft.com/oldnewthing/20220919-00/?p=107195 | 2022-09-19 | `__getReg(18)` for NtCurrentTeb; `ldr x0, [x18, #n]` |
| Geoff Chappell: TEB (community) | https://geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/pebteb/teb/index.htm | not shown | x64 TEB offsets table (NtTib 0x00, ClientId 0x40, ... TlsSlots 0x1480, TlsExpansionSlots 0x1780) |
| Geoff Chappell: PEB (community) | https://geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/pebteb/peb/index.htm | not shown | x64 PEB offsets (BeingDebugged 0x02 ... SessionId 0x2C0) |
| Geoff Chappell: RTL_USER_PROCESS_PARAMETERS (community) | https://geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/pebteb/rtl_user_process_parameters.htm | created 2022-08-04 | x64 RTL_USER_PROCESS_PARAMETERS offsets; no ARM64 |
| Geoff Chappell: KUSER_SHARED_DATA (community) | https://geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/ntexapi_x/kuser_shared_data/index.htm | created 2016-05-02, modified 2023-03-02 | 0x7FFE0000 for 32/64-bit, WDK asm headers, NTARM.H, user-mode fields list |
| KUSER_SHARED_DATA (ntdoc, community) | https://ntdoc.m417z.com/kuser_shared_data | "verified 2025-09" | Address, TickCount formula, InterruptTime/SystemTime, ImageNumber 0xAA64 ARM64, partially in WDK |
| windows crate: KUSER_SHARED_DATA (community bindings) | https://microsoft.github.io/windows-docs-rs/doc/windows/Wdk/System/SystemServices/struct.KUSER_SHARED_DATA.html | crate windows 0.62.2 | Field names/types: InterruptTime, SystemTime, NtMajorVersion, ProcessorFeatures, TickCountMultiplier |
| windows crate: NT_TIB64 (community bindings) | https://microsoft.github.io/windows-docs-rs/doc/windows/Win32/System/SystemServices/struct.NT_TIB64.html | crate windows 0.62.2 | NT_TIB64 field order, no offsets |
| NTSleuth (community, GitHub) | https://github.com/xaitax/NTSleuth | not shown (v1.0.0; sample build 10.0.26220.5770) | ARM64 stub bytes `01 18 00 d4 c0 03 5f d6` (svc #0xC0, ret) for NtCreateProcess |
| SysWhispers4 (community, GitHub) | https://github.com/JoasASantos/SysWhispers4 | not shown | Architecture table: ARM64 `svc #0`, SSN in `w8` (conflicts with NTSleuth); no stub code |
| AICollection: Windows ARM64 syscalls (community tutorial) | https://codedeviate.github.io/aicollection/os-windows-arm64-syscalls.html | last modified 2024-12-15 | `mov x8, #3` + `svc #0` examples; no source; internally inconsistent |
| Syscalls on Windows 11 (community, hammertux) | https://hammertux.github.io/win-syscall-re | 2024-09-24 | x64 only: number in EAX, `syscall` (read; not ARM64) |
| hfiref0x SyscallTables (community, GitHub) | https://github.com/hfiref0x/SyscallTables | copyright 2018-2026 | ARM64 per-build ntoskrnl/win32k tables listed in README; BSD-2-Clause |
