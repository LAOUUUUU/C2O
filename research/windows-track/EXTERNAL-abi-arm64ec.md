# Windows on ARM64 ABI, ARM64EC, ARM64X, prevalence and Prism: raw notes

Read 2026-12-01 by a Haiku research agent. Raw notes for C2O. Wine and ReactOS source was not read. Every claim below is tied to a page I opened, or marked UNVERIFIED. Page dates are the `ms.date` / `updated_at` shown in each page's metadata.

## Q1. Windows ARM64 ABI vs plain AAPCS64

Source: Overview of ARM64 ABI conventions (https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions), ms.date 2025-04-08, updated 2025-11-05.

Statements from that page: "The basic application binary interface (ABI) for Windows when compiled and run on ARM processors in 64-bit mode ... usually follows ARM's standard AArch64 EABI. This article highlights some of the key assumptions and changes." For non-variadic functions it says the Windows ABI "follows the rules specified by ARM for parameter passing." I did not read the AAPCS64 spec itself, so the "plain AAPCS64" side of each comparison is UNVERIFIED unless noted.

- **x18 (platform register):** table row reads "Reserved platform register: in kernel mode, points to KPCR for the current processor; In user mode, points to TEB." Kernel-side system register: TPIDR_EL1 "Points to KPCR structure for current processor." User-mode TPIDR_EL0 is listed as "Reserved." The page does not explicitly say user code may or may not write x18. Inference: treat it as read-only fixed TEB pointer. ARM64EC page calls it `fixed(TEB)` (see Q2).
- **x16/x17:** "Intra-procedure-call scratch registers," volatile. Use as veneer/linker scratch is UNVERIFIED on this page. (ARM64EC names them xip0 and xip1, see Q2.)
- **x29 frame pointer:** "The frame pointer (x29) is required for compatibility with fast stack walking used by ETW and other services. It must point to the previous {x29, x30} pair on the stack." Stack walking section: "Code within Windows is compiled with frame pointers enabled (/Oy-)... x29 (fp) points to the next link in the chain, which is an {fp, lr} pair." Third-party code is "encouraged" to enable frame pointers.
- **Red zone:** "The 16-byte area immediately below the current stack pointer is reserved for use by analysis and dynamic patching scenarios... The Windows kernel guarantees that those 16 bytes aren't overwritten if an exception or interrupt is taken, in both user and kernel mode." Size is 16 bytes, not the larger SysV-style red zone. Use is "stores two registers at [sp, #-16]."
- **Stack alignment:** "the stack must always remain 16-byte aligned. AArch64 contains a hardware feature that generates stack alignment faults whenever the SP isn't 16-byte aligned... Windows always runs with this feature enabled."
- **Stack probes (__chkstk):** "Functions that allocate 4k or more worth of stack must ensure that each page before the final page is touched in order... Typically the touching is done by the `__chkstk` helper, which has a custom calling convention that passes the total stack allocation divided by 16 in x15." Page size "4k" is stated here; see the 4 KiB note below.
- **LLP64:** The ABI page does not state data sizes. Data Type Ranges (https://learn.microsoft.com/en-us/cpp/cpp/data-type-ranges), ms.date 2020-05-28, updated 2024-06-13, lists `long` = 4 bytes (range -2,147,483,648 to 2,147,483,647), `long long` = 8 bytes, `wchar_t` = 2 bytes (0 to 65,535), pointers not listed. That page is about the Microsoft C++ compilers generally and does not name ARM64 separately. Treat LLP64 for ARM64 as strongly implied, not separately confirmed.
- **Variadic functions:** Addendum on the ABI page: "1. All composites are treated alike; no special treatment of HFAs or HVAs. 2. SIMD and Floating-point Registers aren't used. Effectively, it's the same as following rules C.12–C.15 to allocate arguments to an imaginary stack, where the first 64 bytes of the stack are loaded into x0-x7, and any remaining stack arguments are placed normally." So on classic ARM64 Windows, a variadic double goes in a general register (x0-x7), not in v0-v7.
- **Callee-saved v8-v15:** "v8-v15 | Both | Low 64 bits are Non-Volatile. High 64 bits are Volatile."
- **Alignment policy:** "Windows running on ARM64 enables the CPU hardware to handle misaligned accesses transparently... this support now also works for all integer accesses (including multi-word accesses) and for floating-point accesses. However, accesses to uncached (device) memory still must always be aligned." Applies to user mode as stated; kernel-specific wording not given.
- **Endianness:** "on ARM64 Windows executes in little-endian mode."
- **Page size / allocation granularity:** Not confirmed. SYSTEM_INFO (https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-system_info, ms.date 2018-12-05, updated 2024-02-22) says dwPageSize is "the page size and the granularity of page protection and commitment" and dwAllocationGranularity is "the granularity for the starting address at which virtual memory can be allocated," but gives no number. VirtualAlloc (https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc, ms.date 2024-02-05, updated 2025-07-01) says to call GetSystemInfo, no number. So 4 KiB pages (ABI page says "4k" in the stack-probe text) and 64 KiB granularity: 64 KiB is UNVERIFIED from the pages read.
- **User-mode address space:** Memory Limits (https://learn.microsoft.com/en-us/windows/win32/memory/memory-limits-for-windows-releases, ms.date 2025-06-11) gives "User-mode virtual address space for each 64-bit process ... x64: Windows 8.1 and Windows Server 2012 R2 or later: 128 TB" for the 64-bit column. It has no ARM64-specific VA row. So 128 TB is verified for x64 only; ARM64 user VA size is UNVERIFIED.
- **Floating-point exceptions (gotcha):** "Windows resets the FPCR register to its defaults every time an FP exception is about to be raised" instead of delivering an unmasked exception, per the ABI page's `_set_controlfp` note. The same page says Windows "delivers exceptions for processors that support hardware floating-point exceptions" (contradiction-looking; read both).
- **Cycle counter:** PMCCNTR_EL0 readable at any EL, configured by Windows.

## Q2. ARM64EC

Sources: Understanding Arm64EC ABI and assembly code (https://learn.microsoft.com/en-us/windows/arm/arm64ec-abi), ms.date 2025-11-06, updated 2025-11-07. Overview of ARM64EC ABI conventions (https://learn.microsoft.com/en-us/cpp/build/arm64ec-windows-abi-conventions), ms.date 2022-06-03, updated 2025-11-05.

- **Purpose:** "Arm64EC ('Emulation Compatible') is a new application binary interface (ABI) for building apps for Windows 11 on Arm... delivers native-level functionality and performance, while providing transparent and direct interoperability with x64 code running under emulation." Calls between Arm64EC and x64 in one process go through thunks.
- **Register mapping (integer):** x0-x3 = rcx, rdx, r8, r9; x4-x5 = r10, r11; x8 = rax; x18 = GS.base (TEB, "fixed(TEB)"); x19-x22 = r12-r15; x25-x27 = rsi, rdi, rbx; fp = rbp; sp = rsp; lr is "both"; x16 = xip0 and x17 = xip1 (volatile); x6, x7, x9-x12, x15 map to x87 MM registers; x16/x17 also appear as high 16 bits of x87 R0-R7 in the x64 column.
- **Disallowed in ARM64EC:** the ABI overview says "x13 | N/A | disallowed," "x14 | N/A | disallowed," "x23 | N/A | disallowed," "x24 | N/A | disallowed," "x28 | N/A | disallowed." Vector: "v16-v31 | xmm16-xmm31 | disallowed (x64 emulator doesn't support AVX-512)." It also says "ARM64EC never uses registers outside of this subset, except to read the Thread Environment Block (TEB) address from x18."
- **Vector mapping:** v0-v5 = xmm0-xmm5; v6-v7 = xmm6-xmm7 (volatile in ARM64EC, non-volatile in x64); v8-v15 = xmm8-xmm15 with low 64 bits non-volatile (ARM64) and "volatile" in ARM64EC; entry thunks save/restore them. FPCR/FPSR map to MXCSR bits.
- **Variadic (ARM64EC):** "Only the first four registers are used for parameter passing: x0, x1, x2, x3." FP/SIMD register args use a GP register. Structs of size 1, 2, 4, 8 go in the register; other sizes are passed by pointer. "x4 loads a pointer to the first parameter passed via stack (the fifth parameter)." "x5 loads the size, in bytes, of all parameters passed by stack." This differs from classic ARM64 variadic, where x0-x7 are used.
- **Call checkers:** Arm64EC indirect calls use `__os_arm64x_check_icall` or `__os_arm64x_check_icall_cfg`; target in x11, exit thunk address in x10; "The Arm64EC call checker... take an extra parameter and they may modify the register containing the target address." Classic Arm64 uses `__guard_check_icall_fptr` with target in x15. Call checkers preserve "x0-x8, x15 (chkstk), and q0-q7."
- **Stack checker:** Arm64EC uses `__chkstk_arm64ec` (x64 keeps `__chkstk`). Same convention as classic: "x15 provides the size of the allocation in bytes, divided by 16."
- **Entry thunks:** "the emulator provides the address of the target function in x9"; the x64 emulator aligns SP down to 16 bytes and stores the original in x4 before calling an entry thunk. Entry thunks "must explicitly save all SIMD registers that are considered non-volatile in x64." New unwind opcode `save_any_reg (0xE7)` is used for Qn spills.
- **Exit thunks:** "the compiler names them... by the signature they address." Exit thunks call `__os_arm64x_dispatch_call_no_redirect` via `blr x16`; "A blr x16 instruction is required because the x64 emulator parses this instruction as a hint."
- **Entry-thunk pointer location:** "Arm64EC functions reserve the four bytes before the first instruction in the function for storing information... the relative address of Entry Thunk for the function can be found." The emulator masks the low two bits and adds the value to the function address.
- **Fast-forward sequences:** DLL exports and `__declspec(hybrid_patchable)` functions get a small x64 FFS that tail-calls the Arm64EC body, so GetProcAddress returns x64 code that hooks can patch.
- **ABI helper pointers:** "On-disk, the ABI routine pointers are null. At load time, the loader updates the pointers to point to the x64 emulator routines." (ARM64EC overview page.)
- **JIT:** Dynamic Arm64EC code must use `VirtualAlloc2` with `MEM_EXTENDED_PARAMETER_EC_CODE` and ARM64 `RtlAddGrowableFunctionTable` entries; otherwise the OS treats JIT code as x64. This is a gotcha for C2O's own JIT later.
- **No __vectorcall:** "The ARM64EC toolchain currently doesn't support `__vectorcall`."
- **CHPE / load config:** Microsoft's IMAGE_LOAD_CONFIG_DIRECTORY64 (https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-image_load_config_directory64, ms.date 2018-12-05, updated 2025-05-19) lists members `DynamicValueRelocTable`, `CHPEMetadataPointer`, `DynamicValueRelocTableOffset`, `DynamicValueRelocTableSection`, `EnclaveConfigurationPointer`, `VolatileMetadataPointer`. Member descriptions are blank in that page. The CHPE metadata layout is UNVERIFIED (no Microsoft page with it was read).
- **Machine type and loader detection:** PE format (https://learn.microsoft.com/en-us/windows/win32/debug/pe-format, ms.date 2026-09-10) lists Machine values IMAGE_FILE_MACHINE_ARM64 = 0xAA64, ARM64EC = 0xA641, ARM64X = 0xA64E, AMD64 = 0x8664. Whether an ARM64EC image's header reports AMD64 (as the question suggests) is UNVERIFIED; the pages read do not say.

## Q3. ARM64X

Sources: Arm64X PE Files (https://learn.microsoft.com/en-us/windows/arm/arm64x-pe), ms.date 2025-11-06, updated 2025-11-07. Build Arm64X Files (https://learn.microsoft.com/en-us/windows/arm/arm64x-build), ms.date 2025-11-06. PE format (above).

- **Definition:** "Arm64X is a new type of binary that can contain both the classic Arm64 code and Arm64EC code together... The built Arm64X binary has two sets of code, entry points, and other elements, while eliminating redundant parts to save space on disk."
- **Views:** The page uses an image metaphor: "An x64 app sees the DLL as though it's an x64 DLL, while an Arm64 app sees the same DLL as an Arm64 DLL." Microsoft's words are "the operating system applies transformations to expose the correct sections depending on the architecture of the process." The terms "native view" and "EC view" are not used on these pages; that is the question's wording. The EC/x64 view is the one that is transformed.
- **Default view:** "By default, Arm64X binaries appear to be Arm64 binaries. This default setting allows a system running Windows 10 on Arm, which doesn't recognize the Arm64X format or know how to apply transformations, to load the Arm64X binary into an Arm64 process successfully."
- **Can a plain ARM64 loader load the native view without ARM64X relocations?** Microsoft's text says yes for the Arm64 process case: the default appearance is plain ARM64 and Windows 10 on Arm loads it. Inference: the native view does not need the ARM64X transformations. Exact rules of the transformation are UNVERIFIED.
- **Dynamic value relocations (IMAGE_DYNAMIC_RELOCATION_ARM64X):** The load configuration directory has `DynamicValueRelocTable`, `DynamicValueRelocTableOffset` and `DynamicValueRelocTableSection` (winnt page above). Microsoft's read pages do not describe the table format or the ARM64X relocation records. The search leads (LLVM/LLD commits) were not opened, so nothing about entry encoding is cited. UNVERIFIED.
- **System DLLs:** "developers recompile any binaries in System32 that an app might need to load as Arm64X binaries." Which DLLs are actually ARM64X is not listed on the pages read. UNVERIFIED.
- **No SysWoW64:** "there's no separate folder of pure x64 operating system binaries... both x64 applications and Arm64 applications can load binaries and call APIs by using the binaries in System32." Emulation: "x64 applications can access the entire OS, both filesystem and registry, without the need for special code." (How emulation works, https://learn.microsoft.com/en-us/windows/arm/apps-on-arm-x86-emulation, ms.date 2025-11-06.)
- **Pure forwarder:** a small Arm64X DLL with no code, forwarding to foo_arm64.dll and foo_x64.dll. Build example uses `link ... /machine:arm64x /defArm64Native:...`.
- **Build:** VS property `BuildAsX` (true for Arm64X); CMake `BUILD_AS_ARM64X`; `/machine:arm64x`; `/LINKREPROFULLPATHRSP` requires VS 17.11+.

## Q4. Prevalence and known native apps

- **No public app-count share (native ARM64 vs ARM64EC vs x64-only) was found.** UNVERIFIED for 2025-2026 counts.
- Arm newsroom (https://newsroom.arm.com/blog/best-windows-on-arm-applications-2025), dated May 16, 2025: "there are over 100 Arm-native applications available today." And "Today, over 90% of the time spent by the average Windows user is with applications that now run natively on Arm." The article gives no method or data source (it is an Arm editorial piece). Apps named as Arm-native: Slack, Spotify, WhatsApp, Google Drive, Canva, NordVPN, Camo, Adobe Lightroom, DaVinci Resolve, Blender; also Office, Chrome, Fantastical, Zoom, Pieces.
- Microsoft (https://blogs.windows.com/windowsdeveloper/2026/08/25/expanding-the-windows-on-arm-app-ecosystem/), dated 2026-08-25: "This site catalogs over 7000 verified apps and games available for Windows on Arm." That is the worksonwoa.com catalog count; it does not split native vs emulated. The worksonwoa.com page I fetched was a shell with no data, so I could not read its labels.
- Microsoft Windows on Arm overview (https://learn.microsoft.com/en-us/windows/arm/overview), ms.date 2026-06-25: "Arm apps run natively without any emulation, while x86 and x64 apps run under emulation on Arm devices." Store behaviour: if only x86 is submitted, "the operating system installs that version and runs it under emulation." Also: "If you submit x86, Arm32, and Arm64 versions... the operating system automatically installs the Arm64 version."

Apps with native ARM64 builds (verified on the page cited):
- **Google Chrome:** Native Arm build rolled out to stable on Windows, "Mar 26 2024" (9to5Google, https://9to5google.com/2024/03/26/chrome-windows-arm/). Arm Ambassador post (https://newsroom.arm.com/blog/arm-native-google-chrome-enhances-windows-on-arm-performance), dated 2024-10-02: Speedometer 3.0 "more than three times better than on emulated x86"; single benchmark, one vendor-side test.
- **Firefox:** The Register (https://www.theregister.com/2025/03/04/firefox_136/), 2025-03-04: "native Arm64 builds of Firefox for both Linux and Windows are available" (Firefox 136). 2026 Windows ARM64 status not confirmed.
- **Notepad++:** Official v8.8.9 page (https://notepad-plus-plus.org/downloads/v8.8.9/) has "Download ARM64" with an Installer; "Release Date: 2025-12-09."
- **LibreOffice:** Official download page (https://www.libreoffice.org/download/download-libreoffice/) lists "26.8.3 Windows (ARM64)" with an aarch64 .msi.
- **Git for Windows:** Official page (https://git-scm.com/install/windows) lists "Git for Windows/ARM64 Setup" and "Portable" for "2.56.1(2)" (ARM64 builds on GitHub release v2.56.1.windows.2).
- **Python:** python.org (https://www.python.org/downloads/windows/) lists "Download Windows installer (ARM64)" for "Python 3.15.2" (latest, per that page).
- **VS Code:** Official download page (https://code.visualstudio.com/Download) lists an "Arm64" link under "Other builds" for Windows, stable. Version not shown.
- **7-Zip:** Official download page (https://www.7-zip.org/download.html) lists the Windows ARM64 installer for "7-Zip 26.06," linked on GitHub as 7z2606-arm64.exe (page date shown as 2026-11-06).
- **Microsoft Office:** Arm newsroom names Office as native; the ABI detail (Office uses ARM64EC) is UNVERIFIED.

## Q5. Prism (Windows 11 24H2+)

Prism is the emulator in Windows 11 24H2 and is "optimized and tuned specifically for Qualcomm Snapdragon processors" (How emulation works, https://learn.microsoft.com/en-us/windows/arm/apps-on-arm-x86-emulation, ms.date 2025-11-06). It JIT-compiles x86 blocks into ARM64, caches the translated blocks per module, and "emulation only supports user mode code and doesn't support drivers. Any kernel mode components must be compiled as Arm64." Windows 11 emulates x86 and x64; Windows 10 emulates x86 only. The page does not list instruction-set features. AVX and AVX2: Microsoft Tech Community post (https://techcommunity.microsoft.com/blog/windowsosplatform/-/4475631), dated 2025-12-05: the update has "rolled out to all Windows on Arm devices running Windows 11, version 24H2 or later." Prism translates AVX and AVX2 plus BMI, FMA, F16C and others. Scope: 64-bit x86 apps have it on by default; 32-bit apps have it off by default and can opt in. ARM64EC ABI page (above) says the x64 emulator "doesn't support AVX-512." The "Hide newer emulated CPU features" option is UNVERIFIED (appeared only in search snippets). The Nov 2024 Canary build (27744) first-preview date is UNVERIFIED.

## Current best practices (for C2O design)

- Follow the classic ARM64 Windows rules for native Win32 code: x18 = TEB in user mode, x29 frame chain, 16-byte SP, 16-byte red zone, `__chkstk` with x15 = size/16, LLP64 (long 4 bytes).
- Keep ARM64EC out of scope until needed: it needs the thunk set, load-config CHPE data, fast-forward sequences and ARM64EC variadic rules. Plan the x64 JIT path with the ARM64EC JIT rules (VirtualAlloc2 + EC flag + growable function tables) in mind.
- Plan for Arm64X system DLLs as a model: one file, two views; the native view needs no extra loader work per the default-appearance text above.

## Breaking changes / gotchas

- ARM64EC register set excludes x13, x14, x23, x24, x28, v16-v31; any EC thunk or helper must not use them.
- ARM64EC variadic calls use x0-x3 only; classic ARM64 variadic uses x0-x7 with FP args in GP registers. Mixing them silently breaks.
- Emulation runs user mode only. Kernel-mode components are native ARM64 only (How emulation works page).
- Prism AVX/AVX2 is 64-bit only; x64 AVX-512 is not emulated (ARM64EC ABI page).
- JIT code in an Arm64EC process must be EC-marked, or the OS treats it as x64 (ARM64EC JIT section).
- FP exceptions: Windows resets FPCR instead of raising unmasked exceptions (ABI page).

## Unverified

- Page size 4 KiB and allocation granularity 64 KiB: no Microsoft number was read.
- ARM64 user-mode VA size (128 TB, x64-only row read).
- Kernel-mode ARM64 VA size.
- Whether x16/x17 may be used by linker veneers on Windows.
- Whether user code may write x18 (table says reserved; no write rule read).
- ARM64X dynamic relocation record format (IMAGE_DYNAMIC_RELOCATION_ARM64X entries, value types) and the exact transformation applied to x64 processes.
- Which Windows system DLLs are ARM64X.
- CHPE metadata layout and the x64 code range table format.
- Whether an ARM64EC image's machine field reads AMD64 or 0xA641 in practice.
- The 'Hide newer emulated CPU features' option (only in search snippets).
- Nov 2024 Canary date for AVX preview.
- Any 2025-2026 public share of native vs ARM64EC vs x64-only apps: none found. worksonwoa.com page was a shell when fetched.
- Firefox native Windows ARM64 status in 2026 (only the March 2025 Register article read).
- VS Code Arm64 version number (page did not show it).
- Chrome Arm64 "3x" figure is a single vendor-side benchmark.
- AAPCS64 text itself (ARM-software abi-aa) not read; plain-AAPCS64 comparisons rely on the MS page's own list of differences.

## Sources

| Title | URL | Page date (as shown) | What it gave |
|---|---|---|---|
| Overview of ARM64 ABI conventions | https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions | ms.date 2025-04-08; updated 2025-11-05 | Register roles (x18, x16/x17, x29, x15 for __chkstk), red zone, stack alignment, variadic rules, v8-v15, alignment, endianness, FPCR gotcha |
| Understanding Arm64EC ABI and assembly code | https://learn.microsoft.com/en-us/windows/arm/arm64ec-abi | ms.date 2025-11-06; updated 2025-11-07 | Design, call checkers, __chkstk_arm64ec, ARM64EC variadic, entry/exit thunks, FFS, JIT rules |
| Overview of ARM64EC ABI conventions | https://learn.microsoft.com/en-us/cpp/build/arm64ec-windows-abi-conventions | ms.date 2022-06-03; updated 2025-11-05 | Register mapping table, disallowed registers, x64 AVX-512 note, ABI helper routines, no __vectorcall |
| Arm64X PE Files | https://learn.microsoft.com/en-us/windows/arm/arm64x-pe | ms.date 2025-11-06 | Arm64X definition, default Arm64 appearance, OS transformations, System32 approach |
| Build Arm64X Files | https://learn.microsoft.com/en-us/windows/arm/arm64x-build | ms.date 2025-11-06 | BuildAsX, CMake, pure forwarder build steps |
| PE Format | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | ms.date 2026-09-10 (per metadata read) | Machine values 0xAA64, 0xA641, 0xA64E, 0x8664; no ARM64X relocation text in the portion read |
| IMAGE_LOAD_CONFIG_DIRECTORY64 | https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-image_load_config_directory64 | ms.date 2018-12-05; updated 2025-05-19 | Field names DynamicValueRelocTable, CHPEMetadataPointer, DynamicValueRelocTableOffset/Section (no descriptions) |
| Data Type Ranges | https://learn.microsoft.com/en-us/cpp/cpp/data-type-ranges | ms.date 2020-05-28; updated 2024-06-13 | long = 4 bytes, long long = 8, wchar_t = 2 bytes |
| Memory Limits for Windows Releases | https://learn.microsoft.com/en-us/windows/win32/memory/memory-limits-for-windows-releases | ms.date 2025-06-11 | 64-bit user VA 128 TB (x64 row); no ARM64 VA row |
| SYSTEM_INFO | https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-system_info | ms.date 2018-12-05; updated 2024-02-22 | PROCESSOR_ARCHITECTURE_ARM64 = 12; page/granularity fields described, no numbers |
| VirtualAlloc | https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc | ms.date 2024-02-05; updated 2025-07-01 | Says to call GetSystemInfo for page and granularity; no numbers |
| How emulation works on Arm | https://learn.microsoft.com/en-us/windows/arm/apps-on-arm-x86-emulation | ms.date 2025-11-06 | Prism in 24H2, user-mode only, no WOW64 for x64, System32 Arm64X, GetMachineTypeAttributes |
| Windows on Arm documentation | https://learn.microsoft.com/en-us/windows/arm/overview | ms.date 2026-06-25 | Native vs emulated app definitions and store install rules |
| Prism AVX/AVX2 post (Tech Community) | https://techcommunity.microsoft.com/blog/windowsosplatform/-/4475631 | 2025-12-05 (post date) | AVX, AVX2, BMI, FMA, F16C; 24H2+; 64-bit default on |
| Expanding the Windows on Arm app ecosystem | https://blogs.windows.com/windowsdeveloper/2026/08/25/expanding-the-windows-on-arm-app-ecosystem/ | 2026-08-25 (byline) | "over 7000 verified apps and games" |
| Best Windows on Arm applications 2025 (Arm newsroom) | https://newsroom.arm.com/blog/best-windows-on-arm-applications-2025 | 2025-05-16 | "over 100 Arm-native applications"; "over 90% of the time" claim; app list |
| Arm newsroom: native Chrome on Windows on Arm | https://newsroom.arm.com/blog/arm-native-google-chrome-enhances-windows-on-arm-performance | 2024-10-02 | Speedometer 3.0 "more than three times"; single benchmark |
| Chrome Arm build rolls out to stable | https://9to5google.com/2024/03/26/chrome-windows-arm/ | 2024-03-26 | Arm/Snapdragon Chrome for Windows rolling out to stable |
| The Register: Firefox 136 | https://www.theregister.com/2025/03/04/firefox_136/ | 2025-03-04 | Native Arm64 Firefox builds for Linux and Windows |
| Notepad++ v8.8.9 | https://notepad-plus-plus.org/downloads/v8.8.9/ | Release Date 2025-12-09 | ARM64 installer section |
| LibreOffice download | https://www.libreoffice.org/download/download-libreoffice/ | none shown | "26.8.3 Windows (ARM64)" aarch64 .msi |
| Git for Windows install | https://git-scm.com/install/windows | none for ARM64 (x64 text says 2026-11-30) | Git for Windows/ARM64 Setup and Portable, version 2.56.1(2) |
| Python downloads for Windows | https://www.python.org/downloads/windows/ | none shown | ARM64 installer and embeddable zip for Python 3.15.2 |
| VS Code download | https://code.visualstudio.com/Download | none shown | "Arm64" link under Windows "Other builds" |
| 7-Zip download | https://www.7-zip.org/download.html | page shows 26.06 dated 2026-11-06 | 7z2606-arm64.exe, "64-bit Windows arm64" |
| worksonwoa.com | https://www.worksonwoa.com/en/ | none | Shell only; no counts or labels readable |
