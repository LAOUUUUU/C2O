# External research: kernel32 / CRT imports for C2O (Windows ARM64 track)

Read 2026-12-01 by a Haiku research agent

Scope: what a plain C console hello world imports on Windows ARM64 (MSVC+UCRT vs llvm-mingw), UCRT redistribution terms, CRT options, API set resolution, and import-frequency data. Rules followed: Microsoft Learn first, then mingw-w64 / llvm-mingw. No Wine or ReactOS source was read. Every fact below has a URL; anything not confirmed is marked UNVERIFIED.

## 1. What a hello world imports

### 1a. MSVC + UCRT (dynamic)
- A Visual Studio "printf" console build (x64, Release, VS version not stated) has two DLL dependencies: `KERNEL32.dll` and `VCRUNTIME140.dll`. Only the DLL names are quoted in text; the function list is in a screenshot. (https://scorpiosoftware.net/2023/03/16/minimal-executables/, dated 2023-03-16, updated 2023-03-18)
- The same post's minimal build (no CRT, calls `GetStdHandle` and `WriteConsoleA`) imports only `Kernel32.dll`. Its binary was 4 KB, x64. (same URL)
- A plain MSVC build needs `kernel32.lib` listed explicitly when the CRT is not linked: `cl example.c /link /subsystem:console kernel32.lib`. (https://nullprogram.com/blog/2023/02/15/, dated 2023-02-15)
- The UCRT import library is `ucrt.lib` (for `ucrtbase.dll`, used with `/MD`); `libucrt.lib` is static (`/MT`). `ucrtd.lib` / `libucrtd.lib` are debug-only and not redistributable. VCRuntime (`VCRUNTIME140.dll`) handles process/thread startup and shutdown, including CRT initialisation, and its DLL entry point is `_DllMainCRTStartup`. ("With Version 14.0, most of the C/C++ runtime was moved into a new DLL, UCRTBASE.DLL. However, C/C++ programs using UCRTBASE.DLL are forced to link against another new DLL, the VCRuntime.") (https://github.com/ntoslinux/C-is-awesome/blob/master/articles/UCRT/ucrt.md, no date shown)
- Expected UCRT-side import names: `api-ms-win-crt-*-l1-1-0.dll` forwarder DLLs (the Learn deployment page says the UCRT set is "ucrtbase.dll and a set of APISet forwarder DLLs named api-ms-win-*.dll"). Exact per-binary list (runtime, stdio, heap, etc.) is UNVERIFIED: no public dump of an ARM64 hello world was found. (https://learn.microsoft.com/en-us/cpp/windows/universal-crt-deployment, ms.date 2022-02-07)
- The exact kernel32 functions the MSVC startup code calls (GetModuleHandleW, IsDebuggerPresent, InitializeSListHead, IsProcessorFeaturePresent, QueryPerformanceCounter, GetSystemTimeAsFileTime, SetUnhandledExceptionFilter, TerminateProcess, RtlCaptureContext, RtlLookupFunctionEntry, RtlVirtualUnwind): UNVERIFIED. The searches only produced malware sandbox reports (not opened) that show these names together, which proves nothing about the CRT code path. Do not treat the list as confirmed. Only the mingw-w64 list below is confirmed.
- An ARM64 hello world written in armasm64 imports only `__imp_MessageBoxA` and `__imp_ExitProcess` (from kernel32.lib and user32.lib, not MSVC CRT). (https://nemanjatrifunovic.substack.com/p/hello-messagebox-on-windows-arm64, dated 2025-01-12)

### 1b. llvm-mingw (UCRT default)
- llvm-mingw defaults to UCRT and targets Windows 7 by default; the four targets are i686, x86_64, armv7 and arm64. (https://github.com/mstorsjo/llvm-mingw, README, no date shown; repo was fetched via the llvm-mingw URL)
- The mingw-w64 ucrt configuration uses the `api-ms-win-crt-*.dll` API set wrappers; the `ucrtbase` option links directly to `ucrtbase.dll`; `msvcrt` links to `msvcrt.dll`. (https://mingw.googlesource.com/mingw-w64/+/381815e194038a4eb96c6381df5391207b23bcda/mingw-w64-doc/howto-build/ucrt-vs-msvcrt.txt, no commit date)
- Starting with mingw-w64 v12, UCRT is the default unless configured with `--with-default-msvcrt=msvcrt`. (same URL)
- A real llvm-mingw ARM64 hello world import table was NOT found. The import list for C2O must come from our own build (`llvm-objdump -p` or `dumpbin /imports`). The Microsoft `/IMPORTS` option lists DLLs and every imported function from each DLL. (https://learn.microsoft.com/en-us/cpp/build/reference/imports-dumpbin, ms.date 2016-11-04, updated 2021-08-03)
- llvm-mingw's startup is mingw-w64 CRT code. The mingw-w64 `crtexe.c` (commit 0d42217, no date shown) calls: `SetUnhandledExceptionFilter` (installs `_gnu_exception_handler`), `Sleep` (spin on startup lock), `InterlockedCompareExchangePointer`, `InterlockedExchangePointer`, `GetACP`, `WideCharToMultiByte`, plus CRT calls `__getmainargs`/`__wgetmainargs`, `_initterm`, `_set_invalid_parameter_handler`, `_fpreset`, `_crt_atexit`, `_cexit`, `_amsg_exit`, `_setargv`/`_wsetargv`, `__set_app_type`, `_pei386_runtime_relocator`. It reads `__ImageBase` directly, with no API call. It does NOT call `GetStartupInfo`, `GetCommandLine`, `GetEnvironmentStrings`, `IsDebuggerPresent`, `GetModuleHandle`, or `ExitProcess` directly. (https://mingw.googlesource.com/mingw-w64/+/0d42217123d3aec0341b79f6d959c76e09648a1e/mingw-w64-crt/crt/crtexe.c)
- Note: this is an old-revision reading of `crtexe.c`; the current master may differ. The exact `crtexe.c` import set for llvm-mingw is UNVERIFIED for the current release.

## 2. UCRT redistribution (can C2O ship ucrtbase / vcruntime140?)

- "The Universal CRT (UCRT) is a Microsoft Windows operating system component. It's included as part of the operating system in Windows 10 or later, and Windows Server 2016 or later." (https://learn.microsoft.com/en-us/cpp/windows/universal-crt-deployment, ms.date 2022-02-07)
- Local (app-local) deployment is "supported, but not recommended". Its DLLs are in the Windows SDK at `Windows Kits\10\Redist\ucrt\DLLs`, and the required set is `ucrtbase.dll` plus `api-ms-win-*.dll` forwarders. (same URL)
- "On Windows 10 and Windows 11, the Universal CRT in the system directory is always used, even if an application includes an application-local copy." (same URL) This is a fact about real Windows, so C2O must provide its own clean-room DLL instead of redistributing Microsoft's.
- "Distribution of the Visual C++ Runtime Redistributable package, merge modules, and individual binaries is limited to licensed Visual Studio users and is subject to Microsoft Software License Terms." (https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files, ms.date 2026-04-13)
- The VS 2022 REDIST list (https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution, ms.date 2025-11-11) permits copying the unmodified Visual C++ runtime files from `VC\redist` and the merge modules "subject to the License Terms for the software". The fetched list does NOT name `ucrtbase.dll` or `api-ms-win-crt-*` in its text, and it covers only licensed VS users.
- Conclusion: C2O cannot ship `ucrtbase.dll`, `vcruntime140.dll` or the api-ms-win-crt forwarders taken from Microsoft. Redistribution is limited to licensed VS users under the Microsoft license. The Windows SDK licence (which governs the `Redist\ucrt` folder) was NOT read: UNVERIFIED.
- Redistributable merge modules (`.msm`) are deprecated (same redistributing page).

## 3. CRT options for C2O

(a) Own clean-room ucrtbase-compatible DLL: no licence issue of its own, but it must export what programs import, including the `api-ms-win-crt-*` set. The export list for `api-ms-win-crt-runtime-l1-1-0` from the mingw-w64 def file (public source, not Microsoft) is partial: `_Exit`, `__p___argc`, `__p___argv`, `__p___wargv`, `__p__acmdln`, `__p__pgmptr`, `__p__wcmdln`, `_beginthread`, `_beginthreadex`, `_c_exit`, `_cexit`, `_configure_narrow_argv`, `_configure_wide_argv`, `_controlfp`, `_controlfp_s`, `_crt_atexit`, `_crt_at_quick_exit`, `_endthread`, `_endthreadex`, `_errno`, `_exit`, `_fpreset`, `_get_initial_narrow_environment`, `_get_initial_wide_environment`, `_initialize_narrow_environment`, `_initialize_wide_environment`, `_initterm`, `_initterm_e`, `_register_onexit_function`, `_seh_filter_exe`, `_set_app_type`, `_set_invalid_parameter_handler`, `_set_new_handler`, `_set_abort_behavior`, `_seterrormode`, `_sleep`, `_statusfp`, `_strerror`, `_wassert`, `_wsystem`, `abort`, `exit`, `quick_exit`, `raise`, `set_terminate`, `signal`, `strerror`, `system`, `terminate`, plus the `fe*` float-env functions. Source: https://mingw.googlesource.com/mingw-w64/+/refs/heads/v14.x/mingw-w64-crt/lib-common/api-ms-win-crt-runtime-l1-1-0.def.in (no date shown). The file says "#include func.def.in" pulls in more: the list is NOT complete.
- The mingw-w64 `api-ms-win-crt-private-l1-1-0.def.in` comment says these symbols "were added in api-ms-win-crt-private-l1-1-0.dll version 10.0.10563.0" and that the file is part of the VC++ 2015 redistributable: exception-handling entries such as `_CxxThrowException`, `__AdjustPointer`, `_CreateFrameInfo`, `_FindAndUnlinkFrame`, `_IsExceptionObjectToBeDestroyed`. (https://mingw.googlesource.com/mingw-w64/+/refs/heads/v14.x/mingw-w64-crt/lib-common/api-ms-win-crt-private-l1-1-0.def.in, no date shown)
- Full export list of ucrtbase.dll and of every api-ms-win-crt-* forwarder: UNVERIFIED. Microsoft Learn does not list them in the pages read. dumpbin on a current Windows 10/11 ARM64 install would be needed (not done).

(b) mingw-w64-crt: licence and linking.
- mingw-w64 COPYING: "With exception of certain parts that are prominently marked as being in the Public Domain, BSD, or LGPL this Software is provided under the Zope Public License (ZPL) Version 2.1." (https://mingw.googlesource.com/mingw-w64/+/d84c638e4ee362971048f7b7e563c92993231ff5/COPYING, no date shown). So the CRT as a whole is ZPL-2.1 with per-file exceptions. Per-file headers must be checked before reuse (for example `crtexe.c` says "placed in the Public Domain" and refers to `DISCLAIMER.PD`).
- llvm-mingw can link the mingw-w64 CRT for UCRT (default) or `msvcrt.dll` (only the old `msvcrt` release packages; the README says x86 has msvcrt releases, not ARM64; ARM64 msvcrt is UNVERIFIED). (https://github.com/mstorsjo/llvm-mingw; ucrt-vs-msvcrt.txt above)
- The mingw-w64 "crt-libraries" compatibility table lists msvcrt, msvcr70-msvcr120, crtdll, and the api-ms-win-crt set (via KB2999226 / VC++ 2019 16.7 for XP). It has an arm64 section (only Windows 10/11 rows) and no ARM64 download links. (https://mingw.googlesource.com/mingw-w64/+/3712548adb616ac05620695a4d7c83bd13e9de09/mingw-w64-doc/howto-build/crt-libraries.txt, no date shown)
- Caveat: `msvcrt.dll` is "frozen since its extension period, and it 'deviates from standard behavior in many aspects'". (ucrt-vs-msvcrt.txt)

(c) Static CRT linked into test programs: Microsoft's universal-crt-deployment page lists "Statically link the Universal CRT" as an option. Only the `libucrt.lib` / `/MT` name is confirmed (ntoslinux article above). A statically linked program has no CRT import at all and imports only kernel32 (the minimal-executable result above is the closest example, though it used no CRT). The ucrt.lib static-link behaviour on ARM64 is UNVERIFIED.

What api-ms-win-crt-* names map to: they are API set contract names. The Learn API-set page says an API set name "identifies a contract, not a file. At run time the loader resolves that contract through the API set schema on the current device, and routes the reference to the DLL that hosts the implementation." (https://learn.microsoft.com/en-us/windows/win32/apiindex/windows-apisets, ms.date 2026-09-03). The Learn docs on the UCRT show that the `api-ms-win-*.dll` forwarders exist and that `ucrtbase.dll` is the host (universal-crt-deployment). The per-name mapping (for example, `api-ms-win-crt-stdio-l1-1-0` to `ucrtbase.dll`) is UNVERIFIED from Learn; the mingw `*.def.in` files show the export sets per contract (see above).

## 4. API set resolution (Microsoft Learn)

- Schema: "When the loader encounters a dependency on an API set at run time, it consults configuration data in the image to identify the host binary for that API set. This configuration data is called the API set schema. The schema is assembled as a property of the OS, and the mapping between API sets and binaries can differ depending on which binaries are included on a given device." (https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation, ms.date 2026-09-03)
- Direct import: resolution is one step (import name -> schema -> host binary -> host export). "An import of a contract name is resolved in a single operation, with no intermediate forwarder module involved." (same URL)
- Legacy import: a legacy module name (e.g. `samplefeature.dll`) is bound directly on editions that ship it; on editions that replaced it, a reverse forwarder with the same name redirects to the API set. (same URL) "A reverse forwarder carries only the exports that have API set equivalents." Missing exports fail with a missing entry point error. (same URL)
- The loader treats names beginning `api-` or `ext-` as API set names; the `.dll` suffix is only a naming convention and is not part of the contract name. (windows-apisets, same date)
- Versioned name: ends `l<n>-<n>-<n>` (e.g. `ext-ms-win-core-samplefeature-l1-1-0`). Contract alias: no version (e.g. `api-win-core-samplefeature`). Group: `contract~group`. The `api-`/`ext-` prefix is not used to infer availability. (windows-apisets)
- Failure behaviour: static import of an unresolved contract makes the process fail to start; delay-loaded import starts and fails on the first call. (api-set-loader-operation, "What resolution requires" table)
- Umbrella libraries (windows-umbrella-libraries, ms.date 2026-09-03): `OneCore.lib` (common core subset, "load successfully on all Windows devices"); `OneCore_apiset.lib` (same APIs, direct API set imports, "isn't guaranteed to run as-is on versions of Windows released before the API sets it imports"); `OneCoreUAP.lib` and `OneCoreUAP_apiset.lib` (WinRT-capable devices). "Don't combine two of these libraries in one binary." The page does NOT mention `WindowsApp.lib`: UNVERIFIED whether it exists or what it covers.
- Relevance for C2O: a Windows ARM64 binary built with `OneCore_apiset.lib` imports api-ms names directly, so C2O's loader must resolve them by name. A binary built with `OneCore.lib` imports legacy module names that the reverse-forwarder path uses. Both must be handled in the C2O loader.

## 5. Most-imported functions (import frequency data)

- Malpedia "WinAPI frequencies" (dll-level, 413 families, .NET excluded, no collection date shown): kernel32.dll in 94.9% of families, ntdll.dll 91.8%, advapi32 80.2%, user32 77.2%, msvcrt.dll 21.8%, msvcr110 0.7%. (https://malpedia.caad.fkie.fraunhofer.de/stats/api_dll_frequencies, no date)
- Top function imports on the same Malpedia page (families, %): kernel32!Sleep 86.7, CloseHandle 86.2, GetModuleHandle 84.8, CreateFile 83.3, WriteFile 82.3, GetProcAddress 81.8, GetModuleFileName 81.1, LoadLibrary 78.9, ExitProcess 77.2, ReadFile 74.6, GetCurrentProcess 73.4, GetTickCount 72.2, ntdll!RtlGetLastWin32Error 71.9, kernel32!WideCharToMultiByte 68.8, ntdll!RtlAllocateHeap 68.0. (same URL)
- Caveat: this is a malware-family sample (the page does not say whether it is malware-only: UNVERIFIED for the corpus). It is NOT a sample of typical console programs. No public statistics for benign console programs were found.
- Malpedia's usage-style page (https://malpedia.caad.fkie.fraunhofer.de/stats/api_usage, no date) gives IT 47.9% / DYN 30.3% / IT+DYN 17.6% of families; this is a usage-style split, not a function list.
- For the C2O first kernel32 subset, the only confirmed hello-world-level data is: a plain console program needs `WriteConsoleA`/`GetStdHandle` (minimal build) and the printf path needs whatever UCRT forwards to. The CRT-startup list is UNVERIFIED (see 1a).

## Current best practices
- Treat `api-ms-win-crt-*` and `api-ms-win-core-*` as contract names the C2O loader must map to C2O's own DLLs (Learn: API set loader operation).
- Build the test binaries with llvm-mingw UCRT and with MSVC, and record the import table (`llvm-objdump -p`, `dumpbin /imports`) as the reference list for C2O. Do this before fixing the kernel32 subset.
- Prefer a clean-room CRT that exports exactly what the test binaries import; use the mingw-w64 `*.def.in` lists only as a starting point (they are not complete).
- Check each mingw-w64 source file's own header before reuse (ZPL-2.1 overall, PD/BSD/LGPL exceptions).

## Breaking changes / gotchas
- Windows 10/11 always uses the system UCRT, even when an app ships its own: so a C2O clean-room DLL must not depend on shipping Microsoft's DLL. (universal-crt-deployment)
- `api-ms-win-*` names end in `.dll` by convention, not as files. Do not treat their absence on disk as an error. (windows-apisets)
- A static import of an unresolved API set fails the process at start; delay-loaded imports fail later. (api-set-loader-operation)
- Reverse forwarders carry only a subset of exports. (api-set-loader-operation)
- `msvcrt.dll` is frozen and deviates from standard behaviour. (ucrt-vs-msvcrt.txt)
- The MSVC `vcruntime140` is required for C++ with `ucrtbase` (ntoslinux article). Our C2O CRT must export the vcruntime side too, or C++ programs fail.
- mingw-w64 CRT export lists are partial (the `#include func.def.in` line and macro-wrapped entries). Do not copy them as complete.

## Unverified
- The exact kernel32/ntdll import list of MSVC CRT startup (GetModuleHandleW, IsDebuggerPresent, InitializeSListHead, IsProcessorFeaturePresent, QueryPerformanceCounter, GetSystemTimeAsFileTime, SetUnhandledExceptionFilter, UnhandledExceptionFilter, TerminateProcess, GetCurrentProcess, GetCurrentProcessId, GetCurrentThreadId). No Microsoft or public dump confirmed it.
- RtlCaptureContext, RtlLookupFunctionEntry, RtlVirtualUnwind as CRT imports. The Learn ARM64 exception-handling page (https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling, ms.date 2026-10-14) describes the `.pdata`/`.xdata` unwind format but does NOT name these functions.
- The llvm-mingw ARM64 hello-world import table (no public dump found).
- VCRUNTIME140.dll and ucrtbase.dll full export lists; the per-name mapping of each `api-ms-win-crt-*` contract to `ucrtbase.dll`.
- Microsoft Windows SDK licence terms for `Redist\ucrt\DLLs` (not read).
- `WindowsApp.lib` as an umbrella library (not on the Learn page read).
- ARM64 msvcrt linking in llvm-mingw.
- Current `crtexe.c` on mingw-w64 master (only an older commit was read).
- Public statistics for typical benign console programs (none found; Malpedia data is malware-skewed and undated).
- Whether the mingw-w64 CRT default `ucrt` + `api-ms-win-crt` names match llvm-mingw 2026 release packages exactly (only the ucrt-vs-msvcrt.txt page was read, not the llvm-mingw release notes).
- Debian copyright file for mingw-w64 (appeared in search results, not opened).
- Geoff Chappell API set schema page (appeared in search results, not opened; not cited).

## Sources

| Title | URL | Page date (if shown) | What it gave |
|---|---|---|---|
| Universal CRT deployment | https://learn.microsoft.com/en-us/cpp/windows/universal-crt-deployment | ms.date 2022-02-07 | UCRT is an OS component on Win10+; local deployment DLL set; system UCRT always used on Win10/11 |
| Redistribute Visual C++ Files | https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files | ms.date 2026-04-13 | Redistribution limited to licensed VS users under MS license terms; merge modules deprecated |
| Visual Studio 2022 Redistribution (REDIST list) | https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution | ms.date 2025-11-11 | VC runtime copy rules under VS license; no ucrtbase entry seen in fetched text |
| API set loader operation | https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation | ms.date 2026-09-03 | Schema, direct vs legacy/reverse forwarding, static vs delay failure behaviour |
| Windows API sets | https://learn.microsoft.com/en-us/windows/win32/apiindex/windows-apisets | ms.date 2026-09-03 | Contract vs file, api-/ext- prefix, versioned names, group names |
| Windows umbrella libraries | https://learn.microsoft.com/en-us/windows/win32/apiindex/windows-umbrella-libraries | ms.date 2026-09-03 | OneCore.lib, OneCore_apiset.lib, OneCoreUAP(.lib/_apiset.lib) |
| /IMPORTS (DUMPBIN) | https://learn.microsoft.com/en-us/cpp/build/reference/imports-dumpbin | ms.date 2016-11-04 (upd. 2021-08-03) | /IMPORTS lists DLLs and each imported function |
| Arm64 exception handling | https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling | ms.date 2026-10-14 | .pdata/.xdata and unwind codes; does not name RtlVirtualUnwind etc. |
| ucrt (UCRT article) | https://github.com/ntoslinux/C-is-awesome/blob/master/articles/UCRT/ucrt.md | none shown | UCRTBASE.DLL and VCRuntime split; ucrt.lib / libucrt.lib / ucrtd not redistributable |
| CRT Startup (archived blog) | https://learn.microsoft.com/en-us/archive/blogs/reiley/crt-startup | 2011-12-14 (archived, upd. 2024-11-06) | CRT does heap init, atexit, argv parsing; old VS 2010 era, historical only |
| Minimal executables (scorpiosoftware) | https://scorpiosoftware.net/2023/03/16/minimal-executables/ | 2023-03-16 (upd. 2023-03-18) | VC hello world imports KERNEL32 + VCRUNTIME140 (x64); minimal build uses GetStdHandle + WriteConsoleA |
| CRT-free in 2023 (nullprogram) | https://nullprogram.com/blog/2023/02/15/ | 2023-02-15 | MSVC needs kernel32.lib listed; CRT linked only when needed |
| Hello MessageBox on Windows ARM64 | https://nemanjatrifunovic.substack.com/p/hello-messagebox-on-windows-arm64 | 2025-01-12 | armasm64 program imports MessageBoxA and ExitProcess |
| llvm-mingw README | https://github.com/mstorsjo/llvm-mingw | none shown | UCRT default, Win7 target, i686/x86_64/armv7/arm64; msvcrt x86-only releases |
| mingw-w64 ucrt-vs-msvcrt.txt | https://mingw.googlesource.com/mingw-w64/+/381815e194038a4eb96c6381df5391207b23bcda/mingw-w64-doc/howto-build/ucrt-vs-msvcrt.txt | none shown | ucrt uses api-ms-win-crt-*; ucrtbase direct; msvcrt; UCRT default from v12 |
| mingw-w64 crt-libraries.txt | https://mingw.googlesource.com/mingw-w64/+/3712548adb616ac05620695a4d7c83bd13e9de09/mingw-w64-doc/howto-build/crt-libraries.txt | none shown | Compatibility table; arm64 rows only Win10/11, no download links |
| mingw-w64 COPYING | https://mingw.googlesource.com/mingw-w64/+/d84c638e4ee362971048f7b7e563c92993231ff5/COPYING | none shown | ZPL 2.1 with PD/BSD/LGPL exceptions |
| mingw-w64 crtexe.c | https://mingw.googlesource.com/mingw-w64/+/0d42217123d3aec0341b79f6d959c76e09648a1e/mingw-w64-crt/crt/crtexe.c | none shown (old commit) | Startup API calls (SetUnhandledExceptionFilter, Sleep, GetACP, WideCharToMultiByte); public domain header |
| mingw-w64 api-ms-win-crt-runtime-l1-1-0.def.in | https://mingw.googlesource.com/mingw-w64/+/refs/heads/v14.x/mingw-w64-crt/lib-common/api-ms-win-crt-runtime-l1-1-0.def.in | none shown (v14.x) | Partial export list of the runtime contract |
| mingw-w64 api-ms-win-crt-private-l1-1-0.def.in | https://mingw.googlesource.com/mingw-w64/+/refs/heads/v14.x/mingw-w64-crt/lib-common/api-ms-win-crt-private-l1-1-0.def.in | none shown (v14.x) | Private contract exports (EH); added in 10.0.10563.0 per comment |
| Malpedia API DLL frequencies | https://malpedia.caad.fkie.fraunhofer.de/stats/api_dll_frequencies | none shown | DLL and top-function import frequencies over 413 families (malware-skewed) |
| Malpedia API usage styles | https://malpedia.caad.fkie.fraunhofer.de/stats/api_usage | none shown | Import-table vs dynamic import split |
