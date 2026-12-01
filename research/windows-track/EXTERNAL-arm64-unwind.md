# C2O: ARM64 Windows unwind and SEH, raw research notes

Read 2026-12-01 by a Haiku research agent.

Grading: [MS] = learn.microsoft.com or Microsoft-published blog. [MS-gen] = Microsoft-generated Rust bindings (windows-docs-rs). [COMM] = community or third-party. [UNV] = could not confirm from a page I read. Every number below cites a page in the Sources table. Wine and ReactOS source were not read.

## 1. .pdata records [MS]

- Each ARM64 `.pdata` record is 8 bytes. Word 0 = 32-bit Function Start RVA. Word 1 = Flag in bits 0-1, plus payload. (https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling)
- Flag 0 (`00`): word 1 = RVA of `.xdata` (4-byte aligned, low 2 bits implicit 0).
- Flag 1 (`01`): packed unwind data, one prolog at the start and one epilog at the end of the scope.
- Flag 2 (`10`): packed unwind data, no prolog or epilog (separated function fragment).
- Flag 3 (`11`): link record to a parent `.pdata` record (upper 30 bits = parent RVA). Used for jump islands; the unwinder treats the island as part of the parent's body.
- Leaf functions that do not touch the stack and save no non-volatiles need no record (lr holds the return address). Same MS page.

## 2. Packed unwind data (Flag 1 or 2) [MS]

Bit layout of word 1 (MS field order: Flag, FunctionLength, RegF, RegI, H, CR, FrameSize):

| Bits | Field | Meaning |
|---|---|---|
| 0-1 | Flag | 1 or 2 for packed |
| 2-12 | FunctionLength | 11 bits, function length / 4. Over 8K needs full `.xdata` |
| 13-15 | RegF | FP saves: 0 = none, n>0 = n+1 regs (d8..). Cannot be used if only one FP reg is saved |
| 16-19 | RegI | number of saved x19.. regs |
| 20 | H | 1 = x0-x7 homed at function start |
| 21-22 | CR | 00 unchained, no fp/lr pair; 01 unchained, lr saved; 10 chained with pacibsp; 11 chained with stp/ldp fp,lr |
| 23-31 | FrameSize | 9 bits, bytes / 16. Over 8K-16 needs full `.xdata` |

Layout check: the MS Example 1 word `0x416101ed` decodes to FunctionLength 492, RegF 0, RegI 1, H 0, CR 3, FrameSize 2080. These match the MS comment in the same example. (https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling)

Canonical packed prolog (MS steps, in execution order):
1. `pacibsp` if CR=10 (`pac_sign_lr`).
2. `stp` x19/x20... pairs, pre-indexed on the first (`save_regp_x`), then `save_regp`.
3. If CR=01 and odd RegI: `str lr` merged into last save.
4. FP saves `stp d8,d9` ... (`save_fregp`/`save_freg`).
5. If H=1: four `stp x0..x7` home pairs (encoded as four `nop`).
6. Allocate rest: 6a (CR 10/11, locsz<=512) `save_fplr_x` + `set_fp`; 6b (512<locsz<=4080) `alloc_m`, `save_fplr`, `set_fp`; 6c (>4080) two allocs; 6d/6e (CR 00/01) `alloc_s`/`alloc_m` only.
- Packed form cannot represent a prolog where sp is restored from x29 in the epilog.
- Epilog is the reverse; `set_fp` is omitted; H has no effect.

## 3. .xdata layout [MS]

Header word 0 (bit numbers from the MS text plus the MS `ComputeXdataSize` snippet, which tests bits 20, 21, 22-26, 27-31):

| Bits | Field |
|---|---|
| 0-17 | Function Length (bytes / 4). One record covers at most ~1 MB; split larger functions into fragments |
| 18-19 | Vers. Must be 0 (1-3 not permitted) |
| 20 | X: exception handler data present |
| 21 | E: one epilog packed into header |
| 22-26 | Epilog Count (E=0: number of scopes; E=1: index of the single epilog's first unwind code) |
| 27-31 | Code Words: 32-bit words of unwind codes (0 = use extension word) |

- If Epilog Count and Code Words are both 0, word 1 is an extension word: bits 0-15 Extended Epilog Count, bits 16-23 Extended Code Words (per the MS snippet `Xdata[1] & 0xffff`, `(Xdata[1] >> 16) & 0xff`).
- Epilog scope words (E=0), one per epilog, in increasing start offset: bits 0-17 Epilog Start Offset (bytes / 4, from function start); bits 18-21 Res (must be 0); bits 22-31 Epilog Start Index (byte index into unwind codes). Field widths from MS text; bit positions derived from field order.
- Unwind code bytes follow, padded to a word. Codes are written starting with the one nearest the body and go outward. Multi-byte codes are big-endian (the first byte identifies the op and its length).
- Prolog and all epilogs share one code pool. The prolog's codes must come first.
- After the codes, if X=1: 4-byte Exception Handler RVA, then language-specific data (format owned by the handler).
- Record size can be computed from the first 8 bytes (MS snippet `ComputeXdataSize`): size = 4 or 8 (ext word), + 4*scopes (if E=0), + 4*codeWords, + 4 if X=1.

## 4. Unwind codes [MS table; byte semantics cross-checked with COMM]

Each code is one instruction in the prolog or epilog (1:1). Counting codes gives prolog/epilog length.

| Code | Bit pattern (MS) | Operation (MS; COMM where noted) |
|---|---|---|
| alloc_s | `000xxxxx` | sp -= x*16 (size < 512) |
| save_r19r20_x | `001zzzzz` | stp x19,x20,[sp,-Z*8]! (Z*8 up to 248) |
| save_fplr | `01zzzzzz` | stp x29,lr,[sp+Z*8] (offset <= 504) |
| save_fplr_x | `10zzzzzz` | stp x29,lr,[sp-(Z+1)*8]! (>= -512) |
| alloc_m | `11000xxx xxxxxxxx` | sp -= x*16 (11-bit, size < 32K) |
| save_regp | `110010xx xxzzzzzz` | stp x(19+X),x(20+X),[sp+Z*8]; X = 4 bits; offset <= 504 |
| save_regp_x | `110011xx xxzzzzzz` | same, pre-indexed -(Z+1)*8, >= -512 |
| save_reg | `110100xx xxzzzzzz` | str x(19+X),[sp+Z*8] (<= 504) |
| save_reg_x | `1101010x xxxzzzzz` | str x(19+X),[sp-(Z+1)*8]! (>= -256); X 4 bits |
| save_lrpair | `1101011x xxzzzzzz` | stp x(19+2X),lr,[sp+Z*8]; X 3 bits |
| save_fregp | `1101100x xxzzzzzz` | stp d(8+X),d(9+X),[sp+Z*8] (<= 504); X 3 bits |
| save_fregp_x | `1101101x xxzzzzzz` | same, pre-indexed (>= -512) |
| save_freg | `1101110x xxzzzzzz` | str d(8+X),[sp+Z*8] (<= 504) |
| save_freg_x | `11011110 xxxzzzzz` | str d(8+X),[sp-(Z+1)*8]! (>= -256) |
| alloc_z | `11011111 zzzzzzzz` | SVE: sp -= z * SVE-VL (MS table only) |
| alloc_l | `11100000 + 3 bytes` | sp -= x*16 (24-bit, < 256M) |
| set_fp | `11100001` | mov x29,sp |
| add_fp | `11100010 xxxxxxxx` | add x29,sp,#x*8 |
| nop | `11100011` | no unwind effect (padding / home slots) |
| end | `11100100` | end of codes; implies ret/tail-jump in epilog |
| end_c | `11100101` | end of codes in current chained scope; next codes are parent's prolog ("phantom" prolog) |
| save_next | `11100110` | next pair save loads 4 regs (stackable); only before a pair save |
| save_any_xreg | `11100111 0pxrrrrr 00oooooo` | MS: Windows >= 11. p=pair, x=negative pre-index, o*16 if x or p else o*8 (COMM: u-variants table) |
| save_any_dreg | `11100111 0pxrrrrr 01oooooo` | same for d regs |
| save_any_qreg | `11100111 0pxrrrrr 10oooooo` | same for q regs, always o*16 |
| save_zreg / save_preg / save_vg_sm | `11100111 0oo0rrrr 11oooooo` etc. | SVE/SME codes (MS table only) |
| custom stacks | `11101000`..`11101100` | MSFT_OP_TRAP_FRAME, MSFT_OP_MACHINE_FRAME, MSFT_OP_CONTEXT, MSFT_OP_EC_CONTEXT, MSFT_OP_CLEAR_UNWOUND_TO_CALL (names only in MS table; semantics [UNV]) |
| pac_sign_lr | `11111100` | pacibsp; unwinder must authenticate/strip lr (COMM: emulates autibsp or xpaclri) |
| reserved | `11101101`-`11111111` and `11111000`-`11111011` variable forms | reserved; unwind fails per COMM |

COMM notes (corsix, 2023-09-15): save_any_reg payload is `rpxnnnnn mmiiiiii` where `mm` selects x/d/q; `1xxxxxxx` in the first payload byte and `11` in mm are reserved and fail the unwind. save_next only follows save_regp, save_regp_x, save_r19r20_x, save_fregp, save_fregp_x, or another save_next (MS, same rule for the any_reg pair form).

Partial prolog/epilog rules [MS]:
- Body: execute codes from index 0 until `end`.
- Inside epilog at instruction n: skip the first n codes of the epilog's sequence (epilog start index points into the shared pool), then execute the rest.
- Inside prolog at instruction n: execute only the last n codes of the prolog sequence (codes are stored reverse order).
- Worked example in MS: prolog `stp x29,lr,[sp,#-256]!; stp d8,d9; stp x19,x20; mov x29,sp` maps to codes `set_fp, save_regp 0,240, save_fregp 0,224, save_fplr_x 256, end`.
- Fragments: an "epilog-only" region starts with `end_c` (zero-length prolog); a "prolog-only" region has no epilog. Shrink-wrapping uses save_regp inside region 2 and an end_c-bracketed phantom prolog. (MS, same page.)

## 5. Language-specific handler and scope tables

- Handler is called with the MS prototype `EXCEPTION_DISPOSITION (*)(EXCEPTION_RECORD*, ULONG64 EstablisherFrame, CONTEXT*, DISPATCHER_CONTEXT*)` [MS x64 page; ARM64 page does not restate it].
- DISPATCHER_CONTEXT fields (per MS x64 page): ControlPc, ImageBase, FunctionEntry, EstablisherFrame, TargetIp, ContextRecord, LanguageHandler, HandlerData. ARM64 layout of this struct [UNV].
- `__C_specific_handler` (MS devnotes, ms.date 2018-05-31): exported from ntoskrnl/NtDll; same four-argument signature. Scope table format is not on this page. [UNV for semantics]
- ARM64 scope table as declared by MS-generated bindings (windows-docs-rs, crate 0.62.2): `SCOPE_TABLE_ARM64 { u32 Count; SCOPE_TABLE_ARM64_0 ScopeRecord[1]; }` with `SCOPE_TABLE_ARM64_0 { u32 BeginAddress; u32 EndAddress; u32 HandlerAddress; u32 JumpTarget; }`. All image-relative. Meaning of HandlerAddress (filter vs finally) and JumpTarget (continuation): [UNV], not on any page I read. Assume the x64 convention until checked.
- x64 __C_specific_handler scope-table layout: not found on any page read. [UNV]
- FH4 (`__CxxFrameHandler4`): MS C++ blog 2019-03-07: replaces `__CxxFrameHandler3`, ships in `vcruntime140_1.dll`, variable-length integer encoding in the metadata, "currently only enabled for x64 binaries", and the techniques are "extensible to ARM32/ARM64" (future tense). ARM64 FH3/FH4 metadata layout: [UNV].
- MS C++ x64 page: language-specific data format "is unspecified and completely determined by the specific exception handler in use".

## 6. Runtime and dispatch APIs [MS unless noted]

- `RtlLookupFunctionEntry(ControlPc, PDWORD64 ImageBase, PUNWIND_HISTORY_TABLE HistoryTable)` returns PRUNTIME_FUNCTION or NULL. The page says the HistoryTable parameter is declared differently on x64 and ARM (ARM: module global pointer). (ms.date 2024-02-02)
- `RtlVirtualUnwind(HandlerType, ImageBase, ControlPc, FunctionEntry, ContextRecord, HandlerData*, EstablisherFrame*, ContextPointers*)` returns PEXCEPTION_ROUTINE. The page is mixed x64/ARM: HandlerType is "only present on x64" but still in the signature, and HandlerData is described with ARM text (0 = prolog/epilog/null frame, 1 = body). Treat the ARM64 signature as ambiguous. (ms.date 2024-02-02)
- `RtlVirtualUnwind2` (ms.date 2025-02-20; Minimum client Windows 11, minimum server Windows Server 2022, per the page's Requirements table; exported by Ntdll; no import lib, use GetProcAddress): `NTSTATUS RtlVirtualUnwind2(HandlerType, ImageBase, ControlPc, FunctionEntry, ContextRecord, MachineFrameUnwound*, HandlerData*, EstablisherFrame*, ContextPointers*, LowLimit*, HighLimit*, HandlerRoutine*, UnwindFlags)`. FunctionEntry NULL = leaf, trivial unwind. On Arm64, EstablisherFrame = SP at function entry (constant across prolog and epilog). LowLimit/HighLimit failure = STATUS_BAD_STACK. UnwindFlags bit 0x1 = RTL_VIRTUAL_UNWIND2_VALIDATE_PAC (Arm64 only; without it PAC is stripped unverified).
- `RtlUnwindEx(TargetFrame, TargetIp, ExceptionRecord, ReturnValue, ContextRecord, HistoryTable)`, no return value. TargetFrame NULL = exit unwind. (ms.date 2024-02-02)
- `RtlAddFunctionTable(PRUNTIME_FUNCTION, DWORD EntryCount, DWORD64 BaseAddress)` returns BOOLEAN. For template-generated or once-only dynamic code. (ms.date 2018-12-05)
- `RtlInstallFunctionTableCallback(TableIdentifier, BaseAddress, Length, Callback, Context, OutOfProcessCallbackDll)` returns BOOLEAN. TableIdentifier low two bits must be set (`BaseAddress | 0x3`). Callback returns the RUNTIME_FUNCTION for a control PC; avoid deadlock with the code generator. (ms.date 2018-12-05; updated 2025-07-01)
- MS ARM64 ABI: JIT/dynamic code must be described with `RtlAddFunctionTable` or related so it participates in EH. MS x64 page: failure gives "unreliable exception handling and debugging".
- `RtlDispatchException`: no Microsoft page found. Signature [UNV].
- `AddVectoredExceptionHandler(ULONG First, PVECTORED_EXCEPTION_HANDLER)` returns handle or NULL. First != 0 makes it the first handler; RemoveVectoredExceptionHandler unregisters. Return-value constants for VEH were not read (VEH page not opened). (ms.date 2018-12-05)
- `SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER)` returns previous filter. Filter returns: EXCEPTION_EXECUTE_HANDLER = 0x1, EXCEPTION_CONTINUE_EXECUTION = 0xFFFFFFFF, EXCEPTION_CONTINUE_SEARCH = 0x0. Called from UnhandledExceptionFilter only when process not being debugged; runs on the faulting thread, so it may not work with a broken stack. (ms.date 2024-02-02)
- Language-handler dispositions: enum EXCEPTION_DISPOSITION values ExceptionContinueExecution=0, ExceptionContinueSearch=1, ExceptionNestedException=2, ExceptionCollidedUnwind=3 (from a vendored Rust winapi crate, COMM). Not on an MS page: [UNV for MS authority].

## 7. Kernel-to-user delivery and structures

- MS: ARM64 uses the same SEH mechanism for hardware-async and software-sync exceptions. (ARM64 exception page)
- KiUserExceptionDispatcher / how the kernel builds the user-mode frame on ARM64: no MS page read. [UNV]
- CONTEXT for ARM64 = `ARM64_NT_CONTEXT` (MS page; ms.date 2018-12-05; updated 2025-12-18), in winnt.h. Fields in order: `DWORD ContextFlags; DWORD Cpsr; union { DWORD64 X[31] (X0..X28, Fp, Lr); }; DWORD64 Sp; DWORD64 Pc; ARM64_NT_NEON128 V[32]; DWORD Fpcr; DWORD Fpsr; DWORD Bcr[ARM64_MAX_BREAKPOINTS]; DWORD64 Bvr[ARM64_MAX_BREAKPOINTS]; DWORD Wcr[ARM64_MAX_WATCHPOINTS]; DWORD64 Wvr[ARM64_MAX_WATCHPOINTS];`
- Array sizes from MS-generated bindings (windows-docs-rs 0.62.2): Bcr/Bvr = 8, Wcr/Wvr = 2, so ARM64_MAX_BREAKPOINTS = 8 and ARM64_MAX_WATCHPOINTS = 2 [MS-gen; not seen in a C header].
- Size is 912 bytes by arithmetic over those fields (Go runtime layout, COMM; the arithmetic I did matches). Alignment: [UNV].
- ContextFlags constants: CONTEXT_ARM64 = 0x00400000 and CONTEXT_CONTROL = 0x00400001 per a Go runtime comment, which also says CONTEXT_INTEGER = 0x00400002 (COMM). Go uses 0x400003 for CONTEXT_CONTROL with the integer bit added. Floating-point, debug-register and X18 flag values: [UNV]. Verify against the installed SDK winnt.h before coding.
- EXCEPTION_RECORD (MS, ms.date 2018-12-05; updated 2024-02-22): `DWORD ExceptionCode; DWORD ExceptionFlags; EXCEPTION_RECORD* ExceptionRecord; PVOID ExceptionAddress; DWORD NumberParameters; ULONG_PTR ExceptionInformation[EXCEPTION_MAXIMUM_PARAMETERS];`. 64-bit explicit form EXCEPTION_RECORD64: same order, 8-byte pointers, `DWORD __unusedAlignment` before the array. EXCEPTION_MAXIMUM_PARAMETERS value: [UNV] (not in fetched text).
- ExceptionFlags names (VS6 archived doc, Microsoft-published but archived): EXCEPTION_NONCONTINUABLE, EXCEPTION_EXIT_UNWIND, EXCEPTION_UNWINDING, EXCEPTION_NESTED_CALL, EXCEPTION_STACK_INVALID, EXCEPTION_TARGET_UNWIND, EXCEPTION_COLLIDED_UNWIND. Hex values for these: [UNV] on a read page (the search snippet gave 0x1/0x2/0x4/0x8 from non-MS sources).
- ACCESS_VIOLATION: ExceptionInformation[0] = 0 read, 1 write, 8 user DEP; [1] = faulting address. IN_PAGE_ERROR adds [2] = NTSTATUS. (MS EXCEPTION_RECORD page)
- EXCEPTION_POINTERS = { PEXCEPTION_RECORD ExceptionRecord; PCONTEXT ContextRecord; } (MS, ms.date 2018-12-05).
- Exception address semantics (VS6 archived doc): for hardware exceptions, the faulting instruction; for software exceptions raised by a library call, the address of the call that raised it.

## 8. Exception codes (NTSTATUS) [MS-ERREF table]

| Name | Value |
|---|---|
| STATUS_ACCESS_VIOLATION | 0xC0000005 |
| STATUS_BREAKPOINT | 0x80000003 |
| STATUS_SINGLE_STEP | 0x80000004 |
| STATUS_ILLEGAL_INSTRUCTION | 0xC000001D |
| STATUS_INTEGER_DIVIDE_BY_ZERO | 0xC0000094 |
| STATUS_STACK_OVERFLOW | 0xC00000FD |
| STATUS_GUARD_PAGE_VIOLATION | 0x80000001 |
| STATUS_INVALID_DISPOSITION | 0xC0000026 |
| STATUS_NONCONTINUABLE_EXCEPTION | 0xC0000025 |
| STATUS_BAD_STACK | 0xC0000028 |

- Divide by zero does not trap on AArch64. SDIV/UDIV return 0 for a zero divisor. "If you try to divide by zero, there is no exception. The result is just zero." Any STATUS_INTEGER_DIVIDE_BY_ZERO must come from an explicit check in your code. (Raymond Chen, MS devblog, 2022-08-01.)
- Stack guard: the ARM64 ABI requires that any function allocating 4K or more touches each page in order (`__chkstk`, size/16 in x15) so no code leaps the guard pages. Stack alignment faults are enabled (SP must be 16-byte aligned for SP-relative access). The 16 bytes below SP are preserved across exceptions in user and kernel mode. (MS ARM64 ABI page, updated 2025-11-05)
- Named in the MS debugger list (no hex on that page): STATUS_ASSERTION_FAILURE, STATUS_DATATYPE_MISALIGNMENT, STATUS_IN_PAGE_ERROR, STATUS_INVALID_HANDLE, STATUS_STACK_BUFFER_OVERRUN, STATUS_SINGLE_STEP, and others. C++ throw code 0xE06D7363 (MS specific-exceptions page, 2017-11-28).
- FP exceptions: "On ARM64, Windows delivers exceptions for processors that support hardware floating-point exceptions", but FPCR is reset to defaults when an FP exception is about to be raised. Treat FP traps as not reliably delivered. (MS ARM64 ABI page)
- x18: user mode = TEB pointer; kernel mode = KPCR. x29 must point at the previous {x29, lr} pair (ETW fast walks). (MS ARM64 ABI page)

## 9. Compiler support

- clang (MS-compatibility page, undated): SEH `__try`/`__except`/`__finally` status "Partial", "mostly work on x86 and x64". C++ EH "Mostly complete" for x86/x64. No ARM64 entry. Known gap: "impossible to catch an asynchronous exception generated in the same frame as the catching `__try`". (https://clang.llvm.org/docs/MSVCCompatibility.html)
- LLVM PR 184953, "[ARM] Add support for Windows SEH" (mailing-list notice dated 2026-03-06): reviewer says the commit covers `__try`/`__except` only; C++ code must pass `/EHs-`. Merge status and LLVM release: [UNV]. Only the review message was read; the PR itself was not.
- aarch64-pc-windows-msvc `__try` on ARM64 and C++ EH on ARM64 clang: [UNV] beyond the above.
- MSVC C++ EH on ARM64 (__CxxFrameHandler3/4 for ARM64): [UNV] (see section 5).

## 10. Real-world implementations (for cross-checking)

- LLVM llvm-readobj (`ARMWinEHPrinter.cpp` / `ARMWinEH.h`): decoder. Accessors give RuntimeFunctionARM64 masks: Flag 0x3, FunctionLength 0x1ffc (<<2), RegF 0xe000, RegI 0xf0000, H 0x100000, CR 0x600000, FrameSize 0xff800000. Matches section 2. (LLVM doxygen, undated; "LLVM 24.0.0git")
- Cranelift (wasmtime) `isa/unwind/winarm64.rs`: encoder. Codes emitted in reverse order, big-endian. Patterns: SaveReg non-pair `0b11010100_00000000 | reg<<5 | off`, pair `0b11001100_00000000 | reg<<6 | off`; SaveFReg non-pair `0b11011110_..`, pair `0b11011010_..`; SaveFpLr `0b01000000` (offset 0) or `0b10000000 | off`; AllocS = size/16; AllocM 2 bytes `0b11000<<11 | size/16`; AllocL 4 bytes; PacSignLr `0b11111100`; SetFp `0b11100001`; AddFp `0b11100010 | offset/8`. Header (function length, E/X bits) not in this file. Version not shown.
- Rust backtrace-rs `src/backtrace/win64.rs` (zlib-rs branch): RtlCaptureContext, then loop of RtlLookupFunctionEntry + RtlVirtualUnwind(0, base, ip, entry, ctx, &handler_data, &est_frame, NULL). ARM64 ends the walk when IP and SP are unchanged (x64 uses IP 0). Uses Pc/Sp fields. Shows the handler-type argument passed as 0.
- Go runtime `defs_windows_arm64.go` (copyright 2025): CONTEXT struct and flag constants (see section 7). Community; an implementation, not a spec.
- corsix.org (2023-09-15, community reverse-engineering, not MS): full unwind opcode table with save_any_reg variants and reserved patterns; region limits. Limits as stated there: at most 2^18-1 instructions per region, at most one non-trivial prolog (at the start), at most 2^16-1 non-trivial epilogs, body unwind codes at most 1020 bytes, one handler. [COMM, not checked against MS].

## 11. Gotchas and surprises

1. MS Example 2 (`Bar`, `.xdata` word `0x1040003d`, comment "Function Length[6660]") does not decode to its own comment. Low 18 bits of that word = 0x3D (61). Its scope start index also disagrees with the comment.
2. MS Example 3 (`Delegate`, scope word `0x0200000F`, comment "Epilog Start Index[4]") decodes to index 8 with bits 22-31. The unwind bytes do line up with index 4 (`save_lrpair` starts there). Likely a typo in the example's scope word. Treat examples 2 and 3 as non-authoritative test vectors; Example 1 is clean.
3. MS text says the largest unwind index is 255 (limit on total codes), but also says Epilog Start Index is a 10-bit field. Use 255 as the safe limit.
4. RtlVirtualUnwind doc mixes x64 and ARM text; the signature includes HandlerType even though the page says it is x64-only. Check ARM64 `winnt.h` before coding.
5. save_any_reg requires Windows 11 (MS). Do not emit it for earlier targets.
6. RtlVirtualUnwind2 requires Windows 11 / Server 2022 (MS Requirements table). Plan a fallback to RtlVirtualUnwind for older targets.
7. Divide by zero never traps on AArch64. Do not expect STATUS_INTEGER_DIVIDE_BY_ZERO from hardware.
8. FP exceptions: FPCR is reset rather than raising an unmasked exception (MS). Do not rely on FP trap delivery.
9. Dynamic code without a function table breaks debugging and EH (MS x64/ARM64 pages). Register JIT regions via RtlAddFunctionTable or RtlInstallFunctionTableCallback.
10. `__C_specific_handler` / FH4 / scope-table semantics are not on any MS page read. Build from disassembly of real MSVC output or from the MS-published ARM64 documentation once found.
11. Only one MS source for ARM64 unwinding (learn.microsoft.com/cpp/build/arm64-exception-handling, ms.date 2026-10-14). Good, but it omits the handler, scope-table, and dispatch details.

## 12. UNVERIFIED (could not confirm from a page I read)

- KiUserExceptionDispatcher and how the kernel builds the ARM64 user frame.
- RtlDispatchException signature and behaviour on ARM64.
- Full ARM64 __C_specific_handler scope-table semantics (HandlerAddress / JumpTarget meanings) and the x64 layout.
- ARM64 CONTEXT_* flag values beyond CONTEXT_ARM64 / CONTROL / INTEGER (FP, debug, X18), and the ARM64 CONTEXT alignment.
- EXCEPTION_MAXIMUM_PARAMETERS value and EXCEPTION_* flag hex values from an MS page.
- ARM64 FH3/FH4 handler data layout; whether MSVC ARM64 uses FH4.
- Encoding of the epilog start offset when E=1 (single epilog packed into the header).
- Semantics of MSFT_OP_TRAP_FRAME / MACHINE_FRAME / CONTEXT / EC_CONTEXT / CLEAR_UNWOUND_TO_CALL custom stacks.
- clang merge status of PR 184953 and any ARM64 C++ EH support.
- EXCEPTION_DISPOSITION numeric values as authoritative (only from a vendored Rust crate).
- NTSTATUS hex values in section 8 were read from the MS-ERREF table; confirm against the current SDK ntstatus.h before hard-coding.

## Sources

| Title | URL | Page date | What it gave |
|---|---|---|---|
| Arm64 exception handling [MS] | https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling | ms.date 2026-10-14 (updated 2026-10-15) | .pdata flags, .xdata header, scope words, all unwind codes, packed-unwind steps, partial prolog/epilog rules, fragments, examples 1-3 |
| Overview of ARM64 ABI conventions [MS] | https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions | ms.date 2025-04-08 (updated 2025-11-05) | x18 role, x29 frame chain, stack alignment, guard pages and __chkstk, red zone, FP exception behaviour, dynamic function tables |
| x64 exception handling [MS] | https://learn.microsoft.com/en-us/cpp/build/exception-handling-x64 | ms.date 2019-10-14 (updated 2026-05-21) | x64 UNWIND_INFO, RUNTIME_FUNCTION, DISPATCHER_CONTEXT, PEXCEPTION_ROUTINE prototype, unwind procedure. x64 only |
| __C_specific_handler [MS devnotes] | https://learn.microsoft.com/windows/win32/devnotes/--c-specific-handler2 | ms.date 2018-05-31 (updated 2022-12-13) | prototype, DLL exports |
| ARM64_NT_CONTEXT [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-arm64_nt_context | ms.date 2018-12-05 (updated 2025-12-18) | ARM64 CONTEXT field list |
| CONTEXT (x64 page; links to ARM64) [MS] | https://learn.microsoft.com/windows/win32/api/winnt/ns-winnt-context | ms.date 2018-12-05 | confirms the ARM64 struct is a separate page |
| EXCEPTION_RECORD [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-exception_record | ms.date 2018-12-05 (updated 2024-02-22) | field list, 64-bit form, access-violation parameters, exception code table |
| EXCEPTION_POINTERS [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-exception_pointers | ms.date 2018-12-05 | two-field struct |
| RtlVirtualUnwind [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtlvirtualunwind | ms.date 2024-02-02 (updated 2025-07-01) | signature, handler type flags, ambiguous ARM text |
| RtlVirtualUnwind2 [MS] | https://learn.microsoft.com/en-us/windows/win32/devnotes/rtlvirtualunwind2 | ms.date 2025-02-20 | Arm64 signature, EstablisherFrame rule, LowLimit/HighLimit, PAC validate flag, Windows 11 / Server 2022 minimum |
| RtlUnwindEx [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtlunwindex | ms.date 2024-02-02 | parameters; exit-unwind rule |
| RtlLookupFunctionEntry [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtllookupfunctionentry | ms.date 2024-02-02 | signature; x64/ARM note |
| RtlAddFunctionTable [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtladdfunctiontable | ms.date 2018-12-05 | signature; dynamic code use |
| RtlInstallFunctionTableCallback [MS] | https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtlinstallfunctiontablecallback | ms.date 2018-12-05 (updated 2025-07-01) | signature; TableIdentifier low-bits 0x3 rule; callback rule |
| AddVectoredExceptionHandler [MS] | https://learn.microsoft.com/en-us/windows/win32/api/errhandlingapi/nf-errhandlingapi-addvectoredexceptionhandler | ms.date 2018-12-05 (updated 2024-02-22) | signature; First semantics |
| SetUnhandledExceptionFilter [MS] | https://learn.microsoft.com/en-us/windows/win32/api/errhandlingapi/nf-errhandlingapi-setunhandledexceptionfilter | ms.date 2024-02-02 | filter return values 0x1 / 0xFFFFFFFF / 0x0; scope |
| Specific Exceptions [MS, drivers] | https://learn.microsoft.com/windows-hardware/drivers/debugger/specific-exceptions | ms.date 2017-11-28 (updated 2023-11-14) | list of exception names; C++ 0xE06D7363 |
| [MS-ERREF] NTSTATUS Values table | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55 | not shown (table read to 100000 chars) | NTSTATUS hex codes in section 8 |
| [MS-ERREF] 2.3 NTSTATUS layout | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/87fba13e-bf06-450e-83b1-9241dc81e781 | updated 2024-10-30 | Sev/C/N/Facility/Code layout (not used for values) |
| Raymond Chen, AArch64 integer divide [MS devblog] | https://devblogs.microsoft.com/oldnewthing/20220801-00/?p=106922 | 2022-08-01 | divide by zero yields 0, no exception |
| Making C++ EH smaller on x64 [MS C++ devblog] | https://devblogs.microsoft.com/cppblog/making-cpp-exception-handling-smaller-x64/ | 2019-03-07 | FH4 facts; x64-only at the time; vcruntime140_1.dll |
| MSVC compatibility (clang) [LLVM docs] | https://clang.llvm.org/docs/MSVCCompatibility.html | undated | SEH/C++ EH status for x86/x64; async-exception gap |
| [ARM] Add support for Windows SEH, PR 184953 review [LLVM list] | https://lists.llvm.org/pipermail/cfe-commits/Week-of-Mon-20260302/817481.html | 2026-03-06 | scope: __try/__except; C++ needs /EHs- |
| ARMWinEH.h doxygen [LLVM] | https://llvm.org/doxygen/ARMWinEH_8h_source.html | "LLVM 24.0.0git", undated | RuntimeFunctionARM64 bit masks |
| Windows ARM64 Frame Unwind Code Details [COMM, corsix] | https://corsix.org/content/windows-arm64-unwind-codes | 2023-09-15 | full opcode table, save_any_reg variants, save_next, end_c, reserved patterns, region limits |
| Cranelift winarm64.rs [real-world encoder] | https://docs.wasmtime.dev/api/src/cranelift_codegen/isa/unwind/winarm64.rs.html | undated | byte patterns for encoders |
| backtrace-rs win64.rs [real-world walker] | https://rust.googlesource.com/backtrace-rs/+/refs/heads/zlib-rs/src/backtrace/win64.rs | undated (blob) | RtlLookupFunctionEntry + RtlVirtualUnwind loop; ARM64 end-of-stack |
| Go runtime defs_windows_arm64.go [real-world] | https://golang.google.cn/src/internal/runtime/syscall/windows/defs_windows_arm64.go?m=text | copyright 2025 | CONTEXT struct layout and CONTEXT_CONTROL comment |
| winapi excpt.rs (vendored Rust crate) [COMM] | https://fuchsia.googlesource.com/fuchsia/+/0c00fd3/third_party/rust_crates/vendor/winapi/src/excpt.rs | undated | EXCEPTION_DISPOSITION numeric values |
| VS 6.0 Exception Records (archived) [MS archive] | https://learn.microsoft.com/en-us/previous-versions/visualstudio/visual-studio-6.0/aa260334(v=vs.60) | archived, metadata 2006-07-11 | ExceptionFlags names and meanings; obsolete 80-byte longword layout (do not use) |
| windows-docs-rs SCOPE_TABLE_ARM64 [MS-gen] | https://microsoft.github.io/windows-docs-rs/doc/windows/Win32/System/SystemServices/struct.SCOPE_TABLE_ARM64.html | crate 0.62.2 | Count + ScopeRecord[] |
| windows-docs-rs SCOPE_TABLE_ARM64_0 [MS-gen] | https://microsoft.github.io/windows-docs-rs/doc/windows/Win32/System/SystemServices/struct.SCOPE_TABLE_ARM64_0.html | crate 0.62.2 | BeginAddress, EndAddress, HandlerAddress, JumpTarget (u32) |
| windows-docs-rs ARM64_NT_CONTEXT [MS-gen] | https://microsoft.github.io/windows-docs-rs/doc/windows/Win32/System/Diagnostics/Debug/struct.ARM64_NT_CONTEXT.html | crate 0.62.2 | field order; Bcr/Bvr=8, Wcr/Wvr=2 |
