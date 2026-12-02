# External research: W2 loader and VM values (clean-room)
**Date:** 2026-12-01

Method: Microsoft Learn, [MS-ERREF] and the WDK ntifs pages, plus ntdoc.m417z.com as the community source. Pages were read with WebFetch, which returns a small-model extraction of the page, so quotes are close to but not guaranteed verbatim. No Wine, ReactOS or mingw-w64 pages were opened.

## Key findings

### 1. NTSTATUS values ([MS-ERREF] NTSTATUS Values)
- CONFIRMED (page read): the 20 values from the brief all match the page: STATUS_DLL_NOT_FOUND 0xC0000135, STATUS_ENTRYPOINT_NOT_FOUND 0xC0000139, STATUS_ORDINAL_NOT_FOUND 0xC0000138, STATUS_PROCEDURE_NOT_FOUND 0xC000007A, STATUS_INVALID_IMAGE_FORMAT 0xC000007B, STATUS_DLL_INIT_FAILED 0xC0000142, STATUS_CONFLICTING_ADDRESSES 0xC0000018, STATUS_INVALID_PAGE_PROTECTION 0xC0000045, STATUS_MEMORY_NOT_ALLOCATED 0xC00000A0, STATUS_NOT_COMMITTED 0xC000002D, STATUS_FREE_VM_NOT_AT_BASE 0xC000009F, STATUS_OBJECT_NAME_NOT_FOUND 0xC0000034, STATUS_NO_MEMORY 0xC0000017, STATUS_INVALID_ADDRESS 0xC0000141, STATUS_IMAGE_NOT_AT_BASE 0x40000003, STATUS_INVALID_INFO_CLASS 0xC0000003, STATUS_INFO_LENGTH_MISMATCH 0xC0000004, STATUS_NOT_SUPPORTED 0xC00000BB. (https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55)
- CONFIRMED: STATUS_INVALID_PARAMETER_2 = 0xC00000F0 and STATUS_INVALID_PARAMETER_6 = 0xC00000F4 (same page). Values 3, 4 and 5 were not read in this run; by the sequence they should be 0xC00000F1..F3, marked UNVERIFIED.
- Note: the brief lists STATUS_DLL_INIT_FAILED twice. It is one value.

### 2. Memory constants and structures
- CONFIRMED: MEM_COMMIT 0x1000, MEM_RESERVE 0x2000, MEM_RESET 0x80000, MEM_TOP_DOWN 0x100000 (VirtualAlloc page). MEM_DECOMMIT 0x4000 and MEM_RELEASE 0x8000 (VirtualFree page). MEM_FREE 0x10000, MEM_PRIVATE 0x20000, MEM_MAPPED 0x40000, MEM_IMAGE 0x1000000 (MEMORY_BASIC_INFORMATION page). (https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc, https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree, https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-memory_basic_information)
- CONFIRMED, new constant: MEM_RESET_UNDO = 0x1000000 (VirtualAlloc page). This is the same numeric value as MEM_IMAGE, which is in a different namespace (VirtualAlloc flag versus MBI Type). Do not share one constant table between them.
- CONFIRMED: MEM_PHYSICAL 0x00400000, MEM_WRITE_WATCH 0x00200000, MEM_LARGE_PAGES 0x20000000 (VirtualAlloc page).
- CONFIRMED: MEMORY_BASIC_INFORMATION field order: BaseAddress (PVOID), AllocationBase (PVOID), AllocationProtect (DWORD), PartitionId (WORD), RegionSize (SIZE_T), State (DWORD), Protect (DWORD), Type (DWORD). The brief's "PartitionId?" is present. (https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-memory_basic_information)
- CONFIRMED but inconsistent: the same page's Remarks give a MEMORY_BASIC_INFORMATION64 variant with no PartitionId, and with explicit __alignment1/__alignment2 DWORDs and DECLSPEC_ALIGN(16). Use the main syntax block.
- UNVERIFIED: the struct size on 64-bit. The page does not state it. Derived from the field layout: 48 bytes (BaseAddress 0, AllocationBase 8, AllocationProtect 16, PartitionId 20, RegionSize 24, State 32, Protect 36, Type 40, padded to 48). Check with a compile-time assert against a Windows SDK header, not by trusting this derivation.
- CONFIRMED, VirtualAlloc with MEM_COMMIT on pages already committed: it does not fail ("An attempt to commit a page that is already committed does not cause the function to fail").
- CONFIRMED, MEM_COMMIT on an address that is not reserved and MEM_RESERVE was not given: fails with ERROR_INVALID_ADDRESS ("Attempting to commit a specific address range by specifying MEM_COMMIT without MEM_RESERVE and a non-NULL lpAddress fails unless the entire range has already been reserved"). The page also says the entire range's state must be compatible, or none of the pages are allocated.
- CONFIRMED: VirtualAlloc returns the base address on success, NULL on failure. Memory is zero-initialized.
- CONFIRMED, VirtualFree MEM_RELEASE: dwSize must be 0, and lpAddress must be the base returned by VirtualAlloc when the region was reserved. The call fails otherwise. The whole reserved range is released at once.
- CONFIRMED, VirtualFree MEM_DECOMMIT: decommits every page touched by [lpAddress, lpAddress+dwSize). If lpAddress is the VirtualAlloc base and dwSize is 0, the entire region goes back to the reserved state. Decommitting an uncommitted page does not fail.
- CONFIRMED: VirtualFree returns nonzero on success, 0 on failure.

### 3. VM syscall parameter lists (WDK ntifs; user mode uses the Nt names)
- CONFIRMED, ZwAllocateVirtualMemory(ProcessHandle [in], BaseAddress PVOID* [in,out], ZeroBits ULONG_PTR [in], RegionSize PSIZE_T [in,out], AllocationType ULONG [in], Protect ULONG [in]). RegionSize cannot be zero on input. ZeroBits must be less than 21 and only applies when BaseAddress is NULL. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwallocatevirtualmemory, ms.date 2022-07-26, updated 2024-12-03)
- CONFIRMED, ZwFreeVirtualMemory(ProcessHandle [in], BaseAddress PVOID* [in,out], RegionSize PSIZE_T [in,out], FreeType ULONG [in]). With MEM_RELEASE, *RegionSize must be 0. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwfreevirtualmemory, ms.date 2022-07-26, updated 2024-12-03)
- CONFIRMED, ZwQueryVirtualMemory(ProcessHandle [in], BaseAddress [in, optional], MemoryInformationClass MEMORY_INFORMATION_CLASS [in], MemoryInformation PVOID [out], MemoryInformationLength SIZE_T [in], ReturnLength PSIZE_T [out, optional]). Only MemoryBasicInformation is supported. Min client Windows 10. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwqueryvirtualmemory, updated 2025-10-08)
- CONFIRMED on ntdoc, COMMUNITY: NtProtectVirtualMemory(ProcessHandle [in], BaseAddress PVOID* [in,out], RegionSize PSIZE_T [in,out], NewProtection ULONG [in], OldProtection PULONG [out]). The caller needs PROCESS_VM_OPERATION (per the NTinternals notes on the page). Unaligned address and length are expanded to page boundaries for private pages. (https://ntdoc.m417z.com/ntprotectvirtualmemory)
- UNVERIFIED on Microsoft Learn: the ZwProtectVirtualMemory page URL returned HTTP 404 in this run. The ntdoc page says ZwProtectVirtualMemory has the same parameter list.
- Note: the ZwAllocate page says that for user-mode code the Nt name should be used ("NtAllocateVirtualMemory"). Same note on the Free and Query pages.

### 4. Delay-load descriptor
- CONFIRMED, PE format page, Delay-Load Directory Table (32 bytes, eight 4-byte fields): Attributes (0), Name (4), Module Handle (8), Delay Import Address Table (12), Delay Import Name Table (16), Bound Delay Import Table (20), Unload Delay Import Table (24), Time Stamp (28). (https://learn.microsoft.com/en-us/windows/win32/debug/pe-format, ms.date 2026-09-10)
- CONFIRMED meaning: Attributes bit 0 is RvaBased. All other bits are reserved and must be zero. In winnt.h the field is IMAGE_DELAYLOAD_DESCRIPTOR.Attributes; in delayimp.h it is grAttrs, with dlattrRva = 0x1. With the bit set, Name, Module Handle, IAT, INT, and the bound and unload tables are RVAs. With it clear, they are virtual addresses (the old VC6 form). Name is the DLL name in read-only data. Module Handle is where the helper stores the HMODULE (phmod in delayimp.h). The IAT is the table the helper patches with real entry points. The INT holds the names. The BIAT is used with TimeStamp by the bind step. The UIAT is an exact copy of the original IAT, used to restore thunks on unload.
- CONFIRMED: the page says the helper "updates these pointers with the real entry points", so the delay IAT must be writable at runtime. The page does not use the word "writable". The UIAT "written over the IAT" on unload also implies writable. Treat "writable" as implied, not quoted.
- UNVERIFIED: the MS Learn "Understand the delay load helper function" page was not read in this run.

### 5. Native loader calls (COMMUNITY: ntdoc.m417z.com, based on phnt headers)
- CONFIRMED (ntdoc): NTSTATUS LdrLoadDll(PCWSTR DllPath [in,opt], PULONG DllCharacteristics [in,opt], PCUNICODE_STRING DllName [in], PVOID* DllHandle [out]). Returns a loader module base, not an Object Manager handle. A successful load takes a reference that is released with LdrUnloadDll, not NtClose. (https://ntdoc.m417z.com/ldrloaddll)
- CONFIRMED (ntdoc): NTSTATUS LdrGetProcedureAddress(PVOID DllHandle [in], PCANSI_STRING ProcedureName [in,opt], ULONG ProcedureNumber [in,opt], PVOID* ProcedureAddress [out]). One of name or ordinal must be given. (https://ntdoc.m417z.com/ldrgetprocedureaddress)
- CONFIRMED (ntdoc): NTSTATUS LdrUnloadDll(PVOID DllHandle [in]). Releases one loader reference. (https://ntdoc.m417z.com/ldrunloaddll)
- CONFIRMED (ntdoc): NTSTATUS LdrGetDllHandle(PCWSTR DllPath [in,opt], PULONG DllCharacteristics [in,opt], PCUNICODE_STRING DllName [in], PVOID* DllHandle [out]). Adds no load reference. (https://ntdoc.m417z.com/ldrgetdllhandle)
- CONFIRMED (ntdoc): NTSTATUS LdrAddDllDirectory(PCUNICODE_STRING NewDirectory [in], PDLL_DIRECTORY_COOKIE Cookie [out]). NewDirectory must be absolute. The cookie comes back through the pointer. (https://ntdoc.m417z.com/ldradddlldirectory)
- CONFIRMED (ntdoc): NTSTATUS LdrRemoveDllDirectory(DLL_DIRECTORY_COOKIE Cookie [in]). (https://ntdoc.m417z.com/ldrremovedlldirectory)
- CONFIRMED (ntdoc): NTSTATUS LdrSetDefaultDllDirectories(ULONG DirectoryFlags [in]). The page does not list the DirectoryFlags values. Use the LOAD_LIBRARY_SEARCH_* values from the LoadLibraryEx page, which was not read in this run (UNVERIFIED).
- CONFIRMED (ntdoc): UNICODE_STRING is { USHORT Length; USHORT MaximumLength; PWSTR Buffer; }. Length and MaximumLength are in bytes. (https://ntdoc.m417z.com/unicode_string)
- UNVERIFIED: the 64-bit size (16 bytes) and field offsets. The page gives no offsets. Derived from C layout: Length 0, MaximumLength 2, Buffer 8, size 16.
- UNVERIFIED: ANSI_STRING layout. The ntdoc page only quoted the Buffer annotation of the underlying STRING type (PCHAR Buffer). Length and MaximumLength were not read.

### 6. API sets (MS Learn)
- CONFIRMED: a versioned contract name ends with l<n>-<n>-<n>. It "should be considered an immutable identifier for that version". A contract alias has no version (e.g. api-win-core-samplefeature). The loader resolves both through the same schema. (https://learn.microsoft.com/en-us/windows/win32/apiindex/windows-apisets, ms.date 2026-09-03; https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation, ms.date 2026-09-03)
- CONFIRMED: no rule is stated for matching a different minor version (e.g. -l1-2-0 against -l1-2-1). Neither page says a newer minor can satisfy an older import, or the reverse. Do not assume either way. Note: LoadLibraryW's api_location metadata lists API-MS-Win-Core-LibraryLoader-L1-2-0 through L1-2-3 as separate contracts, which suggests separate versions exist, but that is metadata, not a rule.
- CONFIRMED: static import of an unresolved contract makes the process fail to start. A delay-loaded import starts and fails on first call. A missing export fails with a missing entry point error. A reverse forwarder carries only a subset of exports. (api-set-loader-operation page)
- CONFIRMED: the .dll suffix is not part of the contract name. The loader routes names beginning with api- or ext- to the API set runtime.

### 7. LoadLibrary / GetModuleHandle naming
- CONFIRMED: LoadLibraryW: "If the string specifies a module name without a path and the file name extension is omitted, the function appends the default library extension '.DLL'... include a trailing point character (.) in the module name string" to prevent the append. (https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryw, updated 2025-07-01)
- CONFIRMED: GetModuleHandleW: "If the file name extension is omitted, the default library extension .dll is appended. The file name string can include a trailing point character (.) to indicate that the module name has no extension." (https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getmodulehandlew, ms.date 2024-12-09, updated 2025-07-01)
- CONFIRMED: GetModuleHandle does not increment the reference count. Passing its result to FreeLibrary is a bug.

## Current best practices
- Treat NTSTATUS names and values as the MS-ERREF table, and check against a header. Use the Nt* names in user mode.
- Build the MEM_* constants per namespace (VirtualAlloc flags, VirtualFree types, MBI State and Type). Do not merge them.
- Use the RvaBased bit to choose RVA or VA decoding for delay-load descriptors. Treat the delay IAT as writable.
- For API sets, prefer the contract name for current Windows, and expect a static import of a missing contract to fail the whole process.

## Breaking changes / gotchas
- The MBI 64-bit variant in the MS Learn Remarks does not match the main struct (PartitionId missing). Use the main syntax.
- 0x1000000 is both MEM_RESET_UNDO (VirtualAlloc) and MEM_IMAGE (MBI Type).
- VirtualAlloc MEM_COMMIT on committed pages succeeds. Code that expects failure there will misbehave.
- VirtualFree MEM_RELEASE with dwSize != 0 fails. Passing the size you allocated is a common bug.
- LoadLibrary and GetModuleHandle both append .dll unless the name ends in a trailing ".".
- ntdoc is community (phnt-derived). The Ldr* signatures are not Microsoft-documented.

## Unverified
- Exact sizeof(MEMORY_BASIC_INFORMATION) on 64-bit (derived 48; not stated).
- STATUS_INVALID_PARAMETER_3, _4, _5 values (not read; sequence implies 0xC00000F1..F3).
- ZwProtectVirtualMemory on Microsoft Learn (404 in this run; ntdoc used instead).
- Delay IAT writability as an explicit statement (implied by page wording, not quoted).
- UNICODE_STRING 64-bit size and offsets (derived 16 bytes; not stated on page).
- ANSI_STRING field layout (not read).
- LdrSetDefaultDllDirectories flag values (not on ntdoc page; LoadLibraryEx flags not read).
- API set minor-version matching rule (no rule stated on either page).

## Sources
- [MS-ERREF] NTSTATUS Values, https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55, metadata updated_at 2024-11-20.
- VirtualAlloc, https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc, ms.date 2024-02-05, updated 2025-07-01.
- VirtualFree, https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree, ms.date 2024-02-05, updated 2025-07-01.
- MEMORY_BASIC_INFORMATION, https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-memory_basic_information, ms.date 2018-12-05, updated 2024-02-22.
- LoadLibraryW, https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryw, updated 2025-07-01.
- GetModuleHandleW, https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getmodulehandlew, ms.date 2024-12-09, updated 2025-07-01.
- ZwAllocateVirtualMemory (WDK), https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwallocatevirtualmemory, ms.date 2022-07-26, updated 2024-12-03.
- ZwFreeVirtualMemory (WDK), https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwfreevirtualmemory, ms.date 2022-07-26, updated 2024-12-03.
- ZwQueryVirtualMemory (WDK), https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/nf-ntifs-zwqueryvirtualmemory, ms.date 2022-07-26, updated 2025-10-08.
- PE Format (Delay-Load Import Tables), https://learn.microsoft.com/en-us/windows/win32/debug/pe-format, ms.date 2026-09-10.
- Windows API sets, https://learn.microsoft.com/en-us/windows/win32/apiindex/windows-apisets, ms.date 2026-09-03.
- API set loader operation, https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation, ms.date 2026-09-03.
- NtDoc LdrLoadDll, https://ntdoc.m417z.com/ldrloaddll (community, no date shown).
- NtDoc LdrGetProcedureAddress, https://ntdoc.m417z.com/ldrgetprocedureaddress (community, no date shown).
- NtDoc LdrUnloadDll, https://ntdoc.m417z.com/ldrunloaddll (community, no date shown).
- NtDoc LdrGetDllHandle, https://ntdoc.m417z.com/ldrgetdllhandle (community, no date shown).
- NtDoc LdrAddDllDirectory, https://ntdoc.m417z.com/ldradddlldirectory (community, no date shown).
- NtDoc LdrRemoveDllDirectory, https://ntdoc.m417z.com/ldrremovedlldirectory (community, no date shown).
- NtDoc LdrSetDefaultDllDirectories, https://ntdoc.m417z.com/ldrsetdefaultdlldirectories (community, no date shown).
- NtDoc NtProtectVirtualMemory, https://ntdoc.m417z.com/ntprotectvirtualmemory (community, no date shown).
- NtDoc UNICODE_STRING, https://ntdoc.m417z.com/unicode_string (community, no date shown).
