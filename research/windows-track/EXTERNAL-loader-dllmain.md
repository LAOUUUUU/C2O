# Windows loader and DllMain: documented semantics for C2O

Read 2026-12-01 by a Haiku research agent

Scope: Microsoft Learn first. Community and archived sources are labelled. No Wine or ReactOS source was read. [S#] tags map to the sources table at the end. Anything not confirmed is listed under UNVERIFIED.

## 1. DLL search order (unpackaged app, safe DLL search mode on)

- Standard order: DLL redirection; API sets; SxS manifest redirection; loaded-module list; Known DLLs; (Windows 11 21H2+) package dependency graph; folder the app was loaded from; system folder (GetSystemDirectory); 16-bit system folder (no API, still searched); Windows folder (GetWindowsDirectory); current folder; PATH directories. App Paths is not used. [S1]
- Safe mode is the default. Setting HKLM\System\CurrentControlSet\Control\Session Manager\SafeDllSearchMode to 0 disables it; then the current folder moves to just after "folder the app was loaded from". [S1]
- KnownDLLs: the registry key HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\KnownDLLs lists them. A known DLL is taken from the system copy, along with its dependents. [S1]
- Loaded-module list: the system checks "whether a DLL with the same module name is already loaded into memory (no matter which folder it was loaded from)". [S1]
- Dependencies are searched "as if they were loaded with just their module names", even when the first DLL was loaded by full path. [S1]
- Alternate order: LoadLibraryEx with LOAD_WITH_ALTERED_SEARCH_PATH and an absolute path. It starts in the folder of the module being loaded, not the app folder. It is in force only until DLL initialization routines start; after that the system reverts to the standard order. [S1][S5]
- SetDllDirectory: effectively disables safe mode while the folder is in the path; the LoadLibraryEx page says it "is not thread safe". Microsoft prefers AddDllDirectory. [S1][S5]
- LOAD_LIBRARY_SEARCH_* order when several are set: DLL_LOAD_DIR (only for the DLL's dependencies), APPLICATION_DIR, USER_DIRS, SYSTEM32. [S1][S5]
- LoadLibraryEx flag values as published (hex): DONT_RESOLVE_DLL_REFERENCES 0x1 (Microsoft says "Do not use this value"); LOAD_LIBRARY_AS_DATAFILE 0x2; LOAD_WITH_ALTERED_SEARCH_PATH 0x8; LOAD_IGNORE_CODE_AUTHZ_LEVEL 0x10; LOAD_LIBRARY_AS_IMAGE_RESOURCE 0x20; LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE 0x40; LOAD_LIBRARY_REQUIRE_SIGNED_TARGET 0x80; LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x100; LOAD_LIBRARY_SEARCH_APPLICATION_DIR 0x200; LOAD_LIBRARY_SEARCH_USER_DIRS 0x400; LOAD_LIBRARY_SEARCH_SYSTEM32 0x800; LOAD_LIBRARY_SEARCH_DEFAULT_DIRS 0x1000 (= APPLICATION_DIR | SYSTEM32 | USER_DIRS); LOAD_LIBRARY_SAFE_CURRENT_DIRS 0x2000. [S5]
- LOAD_WITH_ALTERED_SEARCH_PATH cannot be combined with any LOAD_LIBRARY_SEARCH flag. With a relative path it is "undefined". [S5]
- LOAD_LIBRARY_AS_DATAFILE / _EXCLUSIVE / AS_IMAGE_RESOURCE: the image is not run as code, its static imports are not loaded, and GetProcAddress does not work on it. If the module is already loaded as a DLL, the call returns its handle and increments the refcount. [S5][S17]
- SetDefaultDllDirectories(DirectoryFlags): sets a per-process search path that "persists for the life of the process" and cannot be removed. Directories added by AddDllDirectory are used only by LoadLibraryEx calls that pass LOAD_LIBRARY_SEARCH_USER_DIRS unless that flag is set in SetDefaultDllDirectories. Needs Windows 8 (KB2533623 on Windows 7 and Vista). [S6]
- Packaged apps use a different list (LoadPackagedLibrary, package dependency graph); not needed for C2O unless packaged apps are in scope. [S1]
- Security note from Microsoft: SearchPath uses a different order and "is likely to first search the user's current working directory"; do not feed its output to LoadLibraryEx. [S5]

## 2. API sets (api-ms-win-*, ext-ms-*)

- An API set name identifies a contract, not a file. Conventions: starts with "api-" or "ext-", alphanumerics and dashes, case-insensitive, optional "~group" suffix, optional "-lN-N-N" version. [S7]
- The loader routes any name beginning "api-" or "ext-" to an "API set runtime". The prefix carries no meaning to the loader; do not infer availability from it. [S7][S8]
- ".dll" on a contract name is a naming convention and is not part of the contract name. [S7][S8]
- Resolution: the loader consults the "API set schema", an OS property that "can differ depending on which binaries are included on a given device". The schema maps a contract to a host binary (example in S8: one contract maps to samplefeature.dll, a refactored samplefeaturecore.dll, or nothing). [S8]
- Static import of an unmapped contract: the process fails to start. Delay-loaded import: the process starts and the failure appears on the first call. [S8]
- A missing export from a mapped host gives a separate "missing entry point" error. [S8]
- Reverse forwarders: on editions where a legacy module was replaced (e.g. a DLL name), a forwarder with the legacy name redirects its exports to an API set. It carries only the exports that have API set equivalents. [S8]
- Surprising: GetProcAddress on a legacy name "can return a valid function pointer that resolves to a stub returning an error". [S8]
- Contract hosts visible in metadata: Kernel32.dll, KernelBase.dll and MinKernelBase.dll appear in the api_location metadata of the LoadLibraryEx, GetProcAddress, FreeLibrary and TlsAlloc pages, together with many api-ms-win-core-*-l1-x-y.dll names (e.g. api-ms-win-core-processthreads-l1-1-8.dll for TlsAlloc). That metadata lists where an API is exposed; it is not a loader specification. [S5][S10][S17][S18]
- The same metadata lists "vertdll.dll" for TlsAlloc, GetProcAddress and DisableThreadLibraryCalls. Its meaning is not explained in the pages read. UNVERIFIED.
- Detect availability with the Is*Present helpers or IsApiSetImplemented; a successful load is not proof that a capability exists. [S7][S8]

## 3. DllMain: reasons, loader lock, rules

- Signature: BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved). The entry point must be declared WINAPI; if not, "the DLL is not loaded". [S3][S4]
- The four reasons, with values from the DllMain page: DLL_PROCESS_DETACH = 0; DLL_PROCESS_ATTACH = 1; DLL_THREAD_ATTACH = 2; DLL_THREAD_DETACH = 3. The same numbers appear in the PE spec TLS-callback table. [S3][S12]
- DLL_PROCESS_ATTACH: sent on process start or LoadLibrary. lpvReserved is NULL for dynamic loads and non-NULL for static loads. Returning FALSE fails the load: LoadLibrary returns NULL, and at process start the process terminates. For a dynamic load the system then calls DETACH immediately and unloads. [S3]
- If DLL_PROCESS_ATTACH throws an exception, the DLL does not get DLL_PROCESS_DETACH. [S3]
- DLL_THREAD_ATTACH is sent only to threads created after the DLL was loaded. Existing threads do not get it when LoadLibrary is used. The initial thread gets PROCESS_ATTACH, not THREAD_ATTACH. [S3]
- DLL_THREAD_DETACH is not sent for a thread ended by TerminateThread. [S3]
- DLL_PROCESS_DETACH: sent when the refcount reaches zero (FreeLibrary) or the process terminates. lpvReserved is NULL when FreeLibrary was called or the load failed, and non-NULL when the process is terminating. [S3]
- Free resources in DETACH only when lpvReserved is NULL. At process termination other threads may have exited and heaps may be inconsistent. [S3]
- TerminateProcess and TerminateJobObject: no DLL_PROCESS_DETACH is sent. [S3]
- DllMain runs with the loader lock held: "Threads in DllMain hold the loader lock so no additional DLLs can be dynamically loaded or initialized." Access to the entry point is "serialized by the system on a process-wide basis". [S3]
- Do not call LoadLibrary or LoadLibraryEx (or anything that calls them) from DllMain; the DllMain page says this "may create dependency loops". FreeLibrary is "not safe" in DllMain. [S3][S5][S18]
- Best Practices list of calls to avoid in DllMain: LoadLibrary / LoadLibraryEx; GetStringType*; synchronising with other threads; acquiring a sync object owned by code that waits on the loader lock; CoInitializeEx; registry functions; CreateProcess; ExitThread; CreateThread ("can work if you do not synchronize with other threads, but it is risky"); ShGetFolderPath; User32/Gdi32 calls; managed code; CRT memory functions if the CRT is not initialised. [S2]
- Safe per the same page: static initialisation; creating sync objects; allocating memory (avoiding the list above); TLS; file I/O; Kernel32 calls except the listed ones. [S2]
- Caveat: the Best Practices page body says "Updated: May 17, 2006" (ms.date 2018-05-31). Its guidance predates later loader changes. [S2]
- Kernel32 is guaranteed loaded when DllMain runs. The DllMain page warns that "calling User, Shell, and COM functions can cause access violation errors". [S3][S4]
- Threads created inside DllMain cannot run the DLL's code until DllMain returns (Grier 2005, archived). [S24]
- Waiting on a worker created in DllMain can deadlock. Grier's rule: "Calling any function from within your DLL_PROCESS_ATTACH which requires synchronization can deadlock." [S24]
- Best Practices gives a thread-exit pattern (signal the thread, let it reach a consistent state, then terminate it) and warns that a DLL unloaded before its threads start can crash them. [S2]
- DisableThreadLibraryCalls(hModule): disables THREAD_ATTACH/DETACH for that module. It fails if the DLL has active static TLS. Do not call it from a DLL linked to the static CRT. It does nothing if static TLS is in use (thread_local, __declspec(thread), function-local static). [S19]
- The DllMain page recommends calling DisableThreadLibraryCalls in ATTACH "unless your DLL is linked with static C run-time library". [S3]

## 4. Dependency order of DLL_PROCESS_ATTACH

- No Microsoft Learn page read states an order. The DllMain page says the system "scans the list of loaded DLLs" and calls the entry of each DLL not yet attached. [S3]
- Archived Microsoft blog (2003, XP SP1 tests): "there's no explicit guarantee as to the order of these things - it is all in the loader's hands." The loader builds its DllMain list from static dependencies; the observed order followed the import order in the EXE. [S25]
- The same post: if a DLL is loaded with LoadLibrary but is already in the loader's plan, the loader "will just skip it", so its DllMain may not have run when its exports are called. [S25]
- Grier (2005, archived): the loader's plan is derived from static imports; the behaviour is not a contract: "do not consider this in any way shape or form a contract". [S23]
- Gotcha from the 2003 post: with a statically linked CRT, the CRT heap is set up in DllMain of the owning DLL. Calling printf from another DLL before that DllMain ran crashed with an access violation. [S25]

## 5. Process startup before the EXE entry point

- Documented: static imports are resolved by the loader "before any of your code runs". [S8]
- Documented: the system calls each loaded DLL's entry point "using the first thread of the process" when the process starts. [S3]
- Archived Microsoft CRT blog (2011): for a statically imported DLL, the DLL entry (_DllMainCRTStartup) ran before the EXE entry point (the EXE's __tmainCRTStartup); global C++ constructors in the DLL ran before its DllMain. [S26]
- CRT initialization page: the startup code "initializes the CRT library, calls global initializers, and then calls the user-provided main function for console applications". [S16]
- /ENTRY page: the default entry points are mainCRTStartup (console, calls main), WinMainCRTStartup (windows, calls WinMain), and _DllMainCRTStartup (DLL, calls DllMain if present). User-defined entry points must use __stdcall. [S15]
- Exact argument list the OS passes to an EXE entry point: not in the pages read. UNVERIFIED.
- TLS callbacks vs DllMain vs EXE entry: see section 6. The Microsoft pages read do not give the full order. UNVERIFIED for static load.
- The internal loader sequence (LdrInitializeThunk and so on) is not in the Microsoft pages read. A Rust forum post describes a chain; it is not a source of record. UNVERIFIED.

## 6. TLS: static TLS, TLS slots, TLS callbacks, FLS

- TLS API: "This minimum is guaranteed to be at least 64 for all systems" (TLS_MINIMUM_AVAILABLE). "The maximum number of indexes per process is 1,088." [S9]
- TlsAlloc returns a TLS index; slots are initialised to zero. On failure it returns TLS_OUT_OF_INDEXES. The index is opaque: "do not assume that it is an index into a zero-based array". TLS indexes are not valid across processes. [S10]
- Each thread "receives its own slot". Threads that existed before LoadLibrary do not get DLL_THREAD_ATTACH, so a dynamically loaded DLL must handle TlsGetValue returning NULL on those threads (the page's example does this). [S9][S11]
- Static TLS in PE: the .tls section has a TLS directory with Raw Data Start/End VA, Address of Index (the loader writes the TLS index there), Address of Callbacks, Size of Zero Fill and Characteristics. [S12]
- Static TLS and LoadLibrary: "Before Windows Vista, statically declared TLS data objects can be used only in statically loaded image files"; from Vista the loader can allocate TLS slots at load time for dynamically loaded DLLs. [S12]
- LoadLibraryEx page: a DLL using __declspec(thread) cannot be loaded explicitly on Windows versions before Vista. [S5]
- TLS callbacks: an array of PIMAGE_TLS_CALLBACK, null-terminated (an empty list is one null pointer). "Each function is called in the order in which its address appears in the array." Signature (PVOID DllHandle, DWORD Reason, PVOID Reserved), NTAPI, Reserved should be zero. Reason values: DLL_PROCESS_ATTACH 1; DLL_THREAD_ATTACH 2 (not for the first thread); DLL_THREAD_DETACH 3 (not for the first thread); DLL_PROCESS_DETACH 0. [S12]
- TLS slot access on x86: the TEB holds the TLS array pointer at offset 0x2C, reached through FS (x86) or GS (x64). The PE spec calls this "Intel x86-specific". The ARM64 TEB and TLS-array layout is NOT in the pages read. UNVERIFIED for C2O.
- Community test (SANS ISC diary, 2025-12-19): a DLL with a TLS callback and a DllMain, loaded with rundll32 (a LoadLibrary path, not a static import), ran the TLS callback before DllMain. One test, dynamic load only. [S27]
- FLS: FlsAlloc(optional PFLS_CALLBACK_FUNCTION) returns an FLS index initialised to zero, or FLS_OUT_OF_INDEXES on failure. Minimum client Windows Vista. The callback's timing and the FLS slot limit are not in the text read. [S20]

## 7. Export resolution, forwarders, GetProcAddress, GetModuleHandle, FreeLibrary

- Export address table entry: if the RVA falls inside the export section it is a forwarder string; otherwise it is the code or data RVA. Forwarder strings look like "MYDLL.expfunc" or "MYDLL.#27" (DLL name plus name or ordinal). [S12]
- Example in the PE spec: Kernel32 HeapAlloc is forwarded to "NTDLL.RtlAllocateHeap" so an app imports only Kernel32 (the example is from Windows XP). [S12]
- Name lookup: the export name pointer table is sorted for binary search; the ordinal table maps name index to address-table index; a biased ordinal minus the Ordinal Base gives the address-table index. [S12]
- GetProcAddress(hModule, lpProcName): the name must match "identical" in spelling and case. An ordinal goes in the low-order word with the high-order word zero. If ordinals are not consecutive, GetProcAddress may return a non-NULL address for a nonexistent ordinal. [S17]
- GetProcAddress does not retrieve addresses from modules loaded with LOAD_LIBRARY_AS_DATAFILE. [S17]
- FreeLibrary: per-process refcount. A module loaded at startup by the import table has refcount 1. LoadLibrary increments it; LoadLibraryEx increments it unless the module is first loaded as a data or image file. When the count reaches zero, DllMain gets DETACH before the module is removed. [S18][S5]
- GetModuleHandle does not increment the refcount; passing its handle to FreeLibrary can unload the module early. [S18]
- A thread that must unload its own DLL and exit should call FreeLibraryAndExitThread, not FreeLibrary then ExitThread (race). [S18]
- LoadLibraryEx with a module name that has no path: if a module of that name is already loaded, the handle of the first-loaded match is returned and no search happens; the search runs only when no module of that name is loaded. [S5]

## 8. Delay load

- /DELAYLOAD:dll loads on first call through a thunk. Data imports are not supported. Delay-loading Kernel32.dll is not supported. Binding of forwarded entry points is not supported. [S13]
- Per-process initialisation in the delay-loaded DLL's entry point runs later than it would at startup. Static TLS (__declspec(thread)) "isn't handled when the DLL is loaded via LoadLibrary"; dynamic TLS (TlsAlloc etc.) still works. [S13]
- __delayLoadHelper2(PCImgDelayDescr pidd, FARPROC *ppfnIATEntry), __stdcall. It checks the stored module handle, calls LoadLibrary, calls GetProcAddress, and returns the entry point; the thunk jumps to it. On failure it raises an exception. [S14]
- Hooks: __pfnDliNotifyHook2 and __pfnDliFailureHook2. Notify values, in enum order: dliStartProcessing (= dliNoteStartProcessing), dliNotePreLoadLibrary, dliNotePreGetProcAddress, dliFailLoadLib, dliFailGetProc, dliNoteEndProcessing. The page gives names, not numeric values. [S14]
- Failure hooks: dliFailLoadLib can return a replacement HMODULE; dliFailGetProc can return a replacement FARPROC. Returning 0 lets the helper raise ERROR_MOD_NOT_FOUND or ERROR_PROC_NOT_FOUND. [S14]
- /delay:unload plus __FUnloadDelayLoadedDLL2(name) restores the IAT and frees the DLL. The name is case-sensitive. [S13][S14]
- A DLL project that delay-loads should not call a delay-loaded entry point from its own DllMain. [S13]
- The default helper does not save floating-point registers ("the floating-point registers aren't saved on any platform"). [S13]

## 9. Public structures: PEB_LDR_DATA and LDR_DATA_TABLE_ENTRY

- Microsoft's winternl.h page: "[This structure may be altered in future versions of Windows.]". PEB_LDR_DATA publishes only Reserved1[8], Reserved2[3] and InMemoryOrderModuleList (a LIST_ENTRY head). [S21]
- The published LDR_DATA_TABLE_ENTRY has Reserved1[2], InMemoryOrderLinks (LIST_ENTRY), Reserved2[2], DllBase, Reserved3[2], FullDllName (UNICODE_STRING), Reserved4[8], Reserved5[3], CheckSum/Reserved6, TimeDateStamp. BaseDllName, EntryPoint and Flags are not published. [S21]
- Community (Geoff Chappell, created 2016-06-13, modified 2019-09-08). LDR_DATA_TABLE_ENTRY offsets, x86 / x64: InLoadOrderLinks 0x00/0x00; InMemoryOrderLinks 0x08/0x10; InInitializationOrderLinks 0x10/0x20 (union with InProgressLinks from 6.2); DllBase 0x18/0x30; EntryPoint 0x1C/0x38; SizeOfImage 0x20/0x40; FullDllName 0x24/0x48; BaseDllName 0x2C/0x58; Flags 0x34/0x68; LoadCount 0x38/0x6C (ObsoleteLoadCount from 6.2); TlsIndex 0x3A/0x6E. Chappell says many original members "keep their same positions through the whole history". [S28]
- The list links point at InMemoryOrderLinks inside the entry, not at the entry start. Subtract the member offset to reach the entry. The MS wording "Each item in the list is a pointer to an LDR_DATA_TABLE_ENTRY structure" is loose on this point. [S21][S28]
- Offsets of the list head inside PEB_LDR_DATA beyond the published struct were not confirmed from a community page (Chappell's PEB_LDR_DATA page was not fetched). UNVERIFIED.

## 10. Side-by-side manifests and activation contexts

- An activation context is a data structure that lets the system redirect DLL loads, COM objects and window classes to a version. [S22]
- Beginning with Windows XP, CreateProcess checks for an application manifest; if one exists, the system fills the activation context from it. [S22]
- Example in S22: a manifest declaring a dependence on COMCTL32 version 6.0 makes window classes resolve to the version-named ones. [S22]
- LoadLibraryEx with a bare assembly name listed in the system compatible manifest is redirected to the side-by-side assembly. [S5]
- Needed for: comctl32 v6 (Common Controls) and apps that depend on a specific SxS assembly version. Not needed for plain DLL loads. [S22][S5]
- DLL redirection (.local folders) is a separate mechanism; the Dynamic-Link Library Redirection page was NOT read. UNVERIFIED.

## 11. Gotchas for the C2O loader

- Dependency-first init is not a documented guarantee; archived sources say the observed order followed static imports. Implement dependency-first order explicitly. [S25][S23]
- Dedupe by module name: the loaded-module list means a second request for the same name must return the existing module without re-running DllMain. [S1][S5][S25]
- Do not call LoadLibrary, FreeLibrary, or synchronise inside DllMain or inside a loader step. [S3][S2]
- DLL_PROCESS_ATTACH returning FALSE: the load fails; at startup the process terminates. [S3]
- Static CRT sets up its heap in DllMain: run DllMain before any export of that DLL is used. [S25]
- Pass lpvReserved as NULL for dynamic loads and non-NULL for static loads, and non-NULL at process exit. [S3]
- Unresolved static API set: the process fails to start. Unresolved delay-load API set: the failure appears on the first call. [S8]
- GetProcAddress on a legacy name may return a stub; C2O should not treat a returned pointer as proof of a working implementation. [S8]

## 12. Real-world implementations

- Target was two real-world loader implementations (not Wine or ReactOS). Not met: the pages I could open are demonstrations, not loader implementations. Read: Oleg Lvovitch's 2003 DllMain sample [S25] and the 2011 CRT startup sample [S26]. No production loader was read. Gap: a follow-up is needed.

## Unverified

- The argument list the OS passes to an EXE entry point (mainCRTStartup). The Microsoft "main" function page returned 404 for both URLs tried.
- Whether TLS callbacks run before DllMain and before the EXE entry on a static load. Only one community test exists (SANS, rundll32, dynamic load).
- Any guaranteed DLL_PROCESS_ATTACH order across dependencies. Only archived blog remarks.
- Schema format of API sets; the "Detect API set availability" page was not read.
- DLL redirection (.local) details; the page was not read.
- FLS callback timing and the FLS slot maximum.
- ARM64 TEB and TLS array layout.
- Numeric values of dliNotify codes (enum order only).
- Offsets of the list head inside PEB_LDR_DATA beyond the published struct.
- Meaning of "vertdll.dll" in api_location metadata.
- The Windows 11 21H2+ package-graph step is quoted from the Microsoft page; not tested on any build.

## Sources

| Title | URL | Page date | What it gave |
|---|---|---|---|
| [S1] Dynamic-link library search order | https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order | ms.date 2023-02-08; updated 2025-04-15 | Standard and alternate search orders, SafeDllSearchMode, KnownDLLs, LOAD_LIBRARY_SEARCH order |
| [S2] Dynamic-Link Library Best Practices | https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-best-practices | ms.date 2018-05-31; body "Updated: May 17, 2006" | Calls not allowed in DllMain, deadlock notes, thread-exit pattern |
| [S3] DllMain entry point | https://learn.microsoft.com/en-us/windows/win32/dlls/dllmain | ms.date 2020-07-22; updated 2026-07-15 | Signature, four reasons with values, lpvReserved, return values, loader lock, DisableThreadLibraryCalls |
| [S4] Dynamic-Link Library Entry-Point Function | https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-entry-point-function | ms.date 2018-05-31; updated 2025-04-15 | When the entry point is called; WINAPI requirement; no LoadLibrary in entry |
| [S5] LoadLibraryExA | https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryexa | ms.date 2018-12-05; updated 2025-07-01 | Flag values, LOAD_WITH_ALTERED_SEARCH_PATH, datafile semantics, SetDllDirectory warning, compatible manifest, same-name rule |
| [S6] SetDefaultDllDirectories | https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-setdefaultdlldirectories | ms.date 2018-12-05; updated 2025-10-31 | Process-wide search path, AddDllDirectory interaction, platform requirements |
| [S7] Windows API sets | https://learn.microsoft.com/en-us/windows/win32/apiindex/windows-apisets | ms.date 2026-09-03; updated 2026-09-10 | Contract vs file, naming rules, api-/ext- prefix meaning, static vs delay-load failure |
| [S8] API set loader operation | https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation | ms.date 2026-09-03; updated 2026-09-10 | Schema, direct vs legacy import, reverse forwarders, stub risk |
| [S9] Thread Local Storage | https://learn.microsoft.com/en-us/windows/win32/procthread/thread-local-storage | ms.date 2025-07-14 | TLS_MINIMUM_AVAILABLE (64), maximum 1,088 indexes |
| [S10] TlsAlloc | https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-tlsalloc | ms.date 2024-12-05; updated 2025-07-01 | Return values, zeroed slots, opaque index, api_location metadata |
| [S11] Using TLS in a DLL | https://learn.microsoft.com/en-us/windows/win32/dlls/using-thread-local-storage-in-a-dynamic-link-library | ms.date 2018-05-31; updated 2025-03-11 | DLL TLS pattern; threads that predate LoadLibrary |
| [S12] PE format | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | ms.date 2026-09-10 | .tls directory and callbacks, export forwarders, export tables, TEB note (x86) |
| [S13] Linker support for delay-loaded DLLs | https://learn.microsoft.com/en-us/cpp/build/reference/linker-support-for-delay-loaded-dlls | ms.date 2021-01-19; updated 2021-08-03 | Delay-load constraints, unload, TLS caveat |
| [S14] Understand the delay load helper function | https://learn.microsoft.com/en-us/cpp/build/reference/understanding-the-helper-function | ms.date 2021-01-19 | __delayLoadHelper2, hook names, dliNotify enum order, ImgDelayDescr |
| [S15] /ENTRY (Entry-Point Symbol) | https://learn.microsoft.com/en-us/cpp/build/reference/entry-entry-point-symbol | ms.date 2016-11-04; updated 2021-08-03 | Default entry names per subsystem; __stdcall |
| [S16] CRT Initialization | https://learn.microsoft.com/en-us/cpp/c-runtime-library/crt-initialization | ms.date 2021-08-02; updated 2025-06-19 | Startup order: CRT init, global initializers, main; .CRT section ordering |
| [S17] GetProcAddress | https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getprocaddress | ms.date 2024-02-05; updated 2025-07-01 | Name case rule, ordinal rule, datafile caveat |
| [S18] FreeLibrary | https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary | ms.date 2018-12-05; updated 2025-07-01 | Refcount rules, DETACH on unload, GetModuleHandle caveat, FreeLibraryAndExitThread |
| [S19] DisableThreadLibraryCalls | https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-disablethreadlibrarycalls | ms.date 2024-02-05; updated 2025-07-01 | Failure with static TLS; not for static CRT |
| [S20] FlsAlloc | https://learn.microsoft.com/en-us/windows/win32/api/fibersapi/nf-fibersapi-flsalloc | ms.date 2018-12-05; updated 2025-07-01 | FLS index, FLS_OUT_OF_INDEXES, Vista minimum; callback text not read |
| [S21] PEB_LDR_DATA (winternl.h) | https://learn.microsoft.com/en-us/windows/win32/api/winternl/ns-winternl-peb_ldr_data | ms.date 2018-12-05; updated 2025-08-15 | Published PEB_LDR_DATA and LDR_DATA_TABLE_ENTRY; "may be altered" note |
| [S22] Activation Contexts | https://learn.microsoft.com/en-us/windows/win32/sbscs/activation-contexts | ms.date 2018-05-31; updated 2025-03-11 | What activation contexts are; manifests; comctl32 v6 example |
| [S23] Grier, How the NT Loader works (archived) | https://learn.microsoft.com/en-us/archive/blogs/mgrier/how-the-nt-loader-works | 2005-06-18 (archived) | Loader plan from static imports; not a contract |
| [S24] Grier, DLL callouts and DLL_PROCESS_ATTACH deadlocks (archived) | https://learn.microsoft.com/en-us/archive/blogs/mgrier/the-nt-dll-loader-dll-callouts-dllmain-dll_process_attach-deadlocks | 2005-06-21 (archived) | CreateThread in DllMain deadlock; "Calling any function ... requires synchronization can deadlock" |
| [S25] Lvovitch, DllMain: a horror story (archived) | https://learn.microsoft.com/en-us/archive/blogs/oleglv/dllmain-a-horror-story | 2003-10-28 (archived; XP SP1 tests) | No explicit DllMain order guarantee; loader skips modules already in plan; static CRT heap set up in DllMain |
| [S26] Reiley, CRT Startup (archived) | https://learn.microsoft.com/en-us/archive/blogs/reiley/crt-startup | 2011-12-14 (archived) | Static-import DLL entry runs before EXE entry; CRT startup duties |
| [S27] SANS ISC diary, DLLs & TLS Callbacks (community) | https://isc.sans.edu/diary/DLLs%20%26%20TLS%20Callbacks/32580 | 2025-12-19 | One test: TLS callback ran before DllMain on a rundll32 load |
| [S28] Geoff Chappell, LDR_DATA_TABLE_ENTRY (community) | https://geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/ntldr/ldr_data_table_entry.htm | created 2016-06-13; modified 2019-09-08 | Member offsets x86/x64 by version; stability note |
