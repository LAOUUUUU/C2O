# External research: K9 threads and signals (fact check)

**Date:** 2026-12-01
**Scope:** Official docs only (Microsoft Learn, Open Group POSIX, Apple developer docs, Arm). No OS source code was opened.

Legend: "Read" = the date I fetched the page. Page dates are the `updated_at` or `ms.date` metadata where shown.

---

## 1. Windows WaitOnAddress / WakeByAddressSingle / WakeByAddressAll

**Answer**
- AddressSize: "This parameter can be `1`, `2`, `4`, or `8`." Other sizes are not allowed.
- Alignment: the page does not state an alignment requirement for Address. Do not claim one from the docs. Treat natural alignment as the safe design rule, and flag it as unverified.
- Timeout: `dwMilliseconds`, in milliseconds. `INFINITE` waits forever. On timeout, GetLastError returns `ERROR_TIMEOUT`. Returns TRUE on success, FALSE on failure.
- Spurious wake: yes. The docs say "WaitOnAddress is guaranteed to return when the address is signaled, but it is also allowed to return for other reasons." Callers must compare the new value against the undesired value after return. Listed causes: low memory, a previous wake on the same address was abandoned, checked builds.
- Wake scope: only threads in the same process can be woken. WakeByAddressSingle wakes the first waiter. WakeByAddressAll wakes all.
- The docs' example is a loop: `while (CapturedValue == UndesiredValue) { WaitOnAddress(...); CapturedValue = g_TargetValue; }`.

**Sources**
- https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitonaddress (read 2026-12-01; updated_at 2024-02-22)
- https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-wakebyaddresssingle (read 2026-12-01; updated_at 2025-08-27)
- https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-wakebyaddressall (read 2026-12-01; updated_at 2025-08-27)

---

## 2. POSIX signal numbers (fixed values?)

**Answer**
- No. POSIX does not fix numeric values for any signal. The standard says the signal macros "shall expand to positive integer constant expressions with type int and distinct values," and each value must be less than {NSIG_MAX}. The value 0 is reserved for the null signal.
- So SIGHUP 1, SIGINT 2, SIGQUIT 3, SIGABRT 6, SIGKILL 9, SIGALRM 14, SIGTERM 15 are not required by the standard. They are Linux/common values, not POSIX requirements. Code must use the names, never the numbers.
- The `kill()` page says sig "is either one from the list given in <signal.h> or 0." An invalid sig gives EINVAL.
- The signal.h page lists these as supported on all implementations (names only): SIGABRT, SIGALRM, SIGBUS, SIGCHLD, SIGCONT, SIGFPE, SIGHUP, SIGILL, SIGINT, SIGKILL, SIGPIPE, SIGQUIT, SIGSEGV, SIGSTOP, SIGTERM, SIGTSTP, SIGTTIN, SIGTTOU, SIGUSR1, SIGUSR2, SIGURG, SIGWINCH. The XSI extensions are SIGSYS, SIGTRAP, SIGVTALRM. Also SIGXCPU and SIGXFSZ appear in the list.
- The ISO C standard only requires SIGABRT, SIGFPE, SIGILL, SIGINT, SIGSEGV, SIGTERM to be defined.
- SIGRTMIN and SIGRTMAX are ranges, not fixed values.

**Sources**
- https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/signal.h.html (read 2026-12-01; no date in fetched text; Issue 8 per URL)
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/kill.html (read 2026-12-01; no date in fetched text)

---

## 3. POSIX pipes: PIPE_BUF and write() atomicity

**Answer**
- PIPE_BUF: the minimum acceptable value is `_POSIX_PIPE_BUF`, which is 512 bytes. A real system may report a larger value, so query it at runtime (pathconf on the pipe fd).
- Atomicity: "Write requests of {PIPE_BUF} bytes or less shall not be interleaved with data from other threads." Writes larger than PIPE_BUF may interleave at arbitrary boundaries. The rationale calls this "writes of {PIPE_BUF} or fewer bytes shall be atomic."
- No reader: writing to a pipe or FIFO "that is not open for reading by any process, or that only has one end open" fails with EPIPE. "A SIGPIPE signal shall also be sent to the thread." The write() page does not state a return value for this case beyond the error.

**Sources**
- https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/limits.h.html (read 2026-12-01; no date in fetched text)
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/write.html (read 2026-12-01; no date in fetched text)

---

## 4. POSIX exec in a multi-threaded process

**Answer**
- Other threads: "A call to any exec function from a process with more than one thread shall result in all threads being terminated." "No destructor functions or cleanup handlers shall be called."
- Caught signals: set to the default action in the new image.
- Ignored (SIG_IGN): stay ignored in the new image. Exception: SIGCHLD, whose disposition when ignored is unspecified.
- Default: stays default.
- Signal mask: the Rationale says the new image "inherits the signal mask of the thread that called exec." The exec page also says the initial thread of the new process inherits the calling thread's signal mask and pending signals.

**Sources**
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/exec.html (read 2026-12-01; no date in fetched text)

---

## 5. Arm: ESR_ELx values (BRK, alignment faults)

**Answer**
- BRK from AArch64 (EC 0x3C, 0b111100): confirmed. The immediate is captured in ISS, and the comment field is ISS[15:0] ("Comment, bits [15:0]", zero-extended). ISS[24:16] is RES0. The imm16 range is 0 to 65535.
- Data abort DFSC 0b100001 = 0x21: "Alignment fault." Confirmed.
- PC alignment fault (EC 0x22, 0b100010): confirmed as "PC alignment fault exception."
- SP alignment fault (EC 0x26, 0b100110): confirmed as "SP alignment fault exception." Its ISS uses the same encoding as 0x22.
- **Caveat:** the official Arm register pages (developer.arm.com / support.arm.com) returned only a title to my fetch tool, so these values come from third-party mirrors of Arm's material. Check them against the official Arm ARM (DDI 0487) before relying on them in code.

**Sources**
- https://df.lth.se/~getz/ARM/SysReg/AArch64-esr_el1.html (third-party mirror of the Arm ESR_EL1 page; read 2026-12-01; no date shown)
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/ISA_A64_xml_A_profile_2026-03_96-2026-03_rel/brk.xml (third-party mirror of Arm's A64 ISA XML, release tag 2026-03; read 2026-12-01). Confirms BRK imm16 is captured in ESR_ELx.ISS.
- https://developer.arm.com/documentation/ddi0601/latest/AArch64-Registers/ESR-EL1--Exception-Syndrome-Register--EL1- (official, redirects to support.arm.com; body not rendered to my tool, read 2026-12-01)

---

## 6. Arm: SPSR_EL1 fields (AArch64 format)

**Answer** (from the mirror table; official page body not rendered)
- Bits 63:36 RES0 (bits 35 PACM, 34 EXLOCK, 33 PPEND, 32 PM are FEAT-gated)
- 31 N, 30 Z, 29 C, 28 V (NZCV)
- 27:26 RES0
- 25 TCO (FEAT_MTE), 24 DIT (FEAT_DIT), 23 UAO (FEAT_UAO), 22 PAN (FEAT_PAN)
- 21 SS (software step), 20 IL (illegal execution state)
- 19:14 RES0; 13 ALLINT (FEAT_NMI); 12 SSBS (FEAT_SSBS); 11:10 BTYPE (FEAT_BTI)
- 9 D, 8 A, 7 I, 6 F (debug, SError, IRQ, FIQ masks)
- 5 RES0
- 4 M[4]: execution state; 0 = AArch64
- 3:0 M[3:0]: exception level and SP select. 0b0000 = EL0t. 0b0100 = EL1t, 0b0101 = EL1h. Bit M[1] is 0.
- The IT bits exist only in the AArch32 layout.

**Design note (not from the docs):** to build a safe value for ERET to EL0 from user-supplied flags, start from zero, copy only N/Z/C/V from the user value, and set M[4]=0 and M[3:0]=0b0000 by the kernel. Set D/A/I/F from kernel policy (not from user input), and keep all RES0 bits at 0. Clear SS and IL, and set PAN/UAO/DIT/TCO/BTYPE to kernel-chosen values. Verify the mask policy against the official ARM before coding.

**Sources**
- https://df.lth.se/~getz/ARM/SysReg/AArch64-spsr_el1.html (third-party mirror; read 2026-12-01; no date shown)
- https://developer.arm.com/documentation/ddi0601/latest/AArch64-Registers/SPSR-EL1--Saved-Program-Status-Register--EL1- (official, redirects to support.arm.com; body not rendered to my tool, read 2026-12-01)

---

## 7. Windows NTSTATUS exception codes

**Answer** (from the MS-ERREF NTSTATUS page; these are the same on ARM64 and x64)
- STATUS_GUARD_PAGE_VIOLATION = 0x80000001
- STATUS_DATATYPE_MISALIGNMENT = 0x80000002 (described as "Alignment Fault")
- STATUS_BREAKPOINT = 0x80000003
- STATUS_ACCESS_VIOLATION = 0xC0000005
- STATUS_ILLEGAL_INSTRUCTION = 0xC000001D
- STATUS_STACK_OVERFLOW = 0xC00000FD ("A new guard page for the stack cannot be created.")
- **Gotcha:** the Win32 WinError pages (system error codes) list different numbers. ERROR_STACK_OVERFLOW = 1001 (0x3E9), and ERROR_STACK_BUFFER_OVERRUN = 1282. Do not mix them with the NTSTATUS values.

**Sources**
- https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55 (MS-ERREF NTSTATUS values; read 2026-12-01; updated_at 2024-11-20). The page is the NTSTATUS list; the Learn "System Error Codes" pages are Win32 codes.
- https://learn.microsoft.com/en-us/windows/win32/debug/system-error-codes--1000-1299- (Win32 codes; read 2026-12-01; ms.date 2025-07-14), for the contrast noted above.

---

## 8. Apple Darwin arm64 red zone

**Answer**
- Yes. "The ARM64 red zone consists of the 128 bytes immediately below the stack pointer. Apple platforms don't modify these bytes during exceptions. User-mode programs can rely on the bytes below the stack pointer to not change unexpectedly, and can potentially make use of the space for local variables."
- Note: "If a function calls itself, the caller must assume that the callee modifies the contents of its red zone. The caller must therefore create a proper stack frame."
- Also: SP must be 16-byte aligned. Register x18 is reserved on Apple platforms. Frame pointer x29 must address a valid frame record.
- **Kernel implication:** the kernel must not treat the 128 bytes below user SP as free, and the signal frame must be placed below the red zone (or on an alternate stack). This is a design consequence, not something the page states.

**Sources**
- https://developer.apple.com/documentation/xcode/writing-arm64-code-for-apple-platforms (read 2026-12-01; body not rendered to my tool)
- https://developer.apple.com/tutorials/data/documentation/xcode/writing-arm64-code-for-apple-platforms.md (same Apple article, full text; read 2026-12-01; copyright 2026)

---

## Unverified
- Q1: alignment requirement for the Address parameter of WaitOnAddress. The page does not state one.
- Q2: the Issue 8 edition label comes from the URL path. The fetched page has no date.
- Q5: all ESR/ISS values come from third-party mirrors of Arm's material. The official Arm pages did not render for me. The DFSC 0x21 and EC values match the mirror. Re-check against DDI 0487 before coding.
- Q6: the SPSR_EL1 field list is from a third-party mirror. Re-check against DDI 0487.
- Q6 design note on the kernel mask policy is my design suggestion, not sourced.
- Q7: the MS-ERREF page does not say which values are ARM64-specific. The values are NTSTATUS and architecture-neutral.

## Sources
- https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitonaddress: WaitOnAddress syntax, AddressSize, timeout, spurious-return note (updated 2024-02-22; read 2026-12-01)
- https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-wakebyaddresssingle: wake one waiter, same process only (updated 2025-08-27; read 2026-12-01)
- https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-wakebyaddressall: wake all, same process only (updated 2025-08-27; read 2026-12-01)
- https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/signal.h.html: signal names, distinct positive int values (no date; read 2026-12-01)
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/kill.html: sig from signal.h or 0 (no date; read 2026-12-01)
- https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/limits.h.html: _POSIX_PIPE_BUF = 512 (no date; read 2026-12-01)
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/write.html: pipe atomicity, EPIPE, SIGPIPE (no date; read 2026-12-01)
- https://pubs.opengroup.org/onlinepubs/9799919799/functions/exec.html: exec with multiple threads, dispositions, mask (no date; read 2026-12-01)
- https://df.lth.se/~getz/ARM/SysReg/AArch64-esr_el1.html: third-party mirror of Arm ESR_EL1 (no date; read 2026-12-01)
- https://df.lth.se/~getz/ARM/SysReg/AArch64-spsr_el1.html: third-party mirror of Arm SPSR_EL1 (no date; read 2026-12-01)
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/ISA_A64_xml_A_profile_2026-03_96-2026-03_rel/brk.xml: third-party mirror of Arm A64 ISA XML, tag 2026-03 (read 2026-12-01)
- https://support.arm.com/documentation/ddi0601/latest/AArch64-Registers/ESR-EL1--Exception-Syndrome-Register--EL1-: official Arm page, body not rendered (read 2026-12-01)
- https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55: NTSTATUS values (updated 2024-11-20; read 2026-12-01)
- https://learn.microsoft.com/en-us/windows/win32/debug/system-error-codes--1000-1299-: Win32 codes, contrast only (ms.date 2025-07-14; read 2026-12-01)
- https://developer.apple.com/tutorials/data/documentation/xcode/writing-arm64-code-for-apple-platforms.md: Apple ARM64 ABI red zone, full text (copyright 2026; read 2026-12-01)
