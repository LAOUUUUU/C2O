# Minimal NT native API set: files, memory, heap, threads, sync, console, status

Read 2026-12-01 by a Haiku research agent (saved from its report by the
`win` session; the agent returned text instead of writing the file).
"community" = not Microsoft (ntdoc.m417z.com / phnt, Geoff Chappell).
UNVERIFIED = not confirmed on a page actually read.

## Files
- **NtCreateFile** (user mode, winternl.h, documented): 11 parameters, same
  as ZwCreateFile: `(PHANDLE FileHandle, ACCESS_MASK DesiredAccess,
  POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock,
  PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess,
  ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG
  EaLength)`. [NtCreateFile, ZwCreateFile pages]
- CreateDisposition names: FILE_SUPERSEDE, FILE_CREATE, FILE_OPEN,
  FILE_OPEN_IF, FILE_OVERWRITE, FILE_OVERWRITE_IF (numeric values
  UNVERIFIED on the pages read).
- CreateOptions: FILE_DIRECTORY_FILE (only with CREATE/OPEN/OPEN_IF),
  FILE_NON_DIRECTORY_FILE, FILE_SYNCHRONOUS_IO_NONALERT (needs SYNCHRONIZE;
  the file keeps a position), FILE_SYNCHRONOUS_IO_ALERT,
  FILE_NO_INTERMEDIATE_BUFFERING (sector-aligned I/O), FILE_WRITE_THROUGH,
  FILE_DELETE_ON_CLOSE (needs DELETE), FILE_OPEN_REPARSE_POINT,
  FILE_OPEN_BY_FILE_ID, FILE_OPEN_FOR_BACKUP_INTENT, FILE_SEQUENTIAL_ONLY,
  FILE_RANDOM_ACCESS.
- IoStatusBlock.Information after create: FILE_CREATED, FILE_OPENED,
  FILE_OVERWRITTEN, FILE_SUPERSEDED, FILE_EXISTS, FILE_DOES_NOT_EXIST.
- **IO_STATUS_BLOCK** = `union { NTSTATUS Status; PVOID Pointer; };
  ULONG_PTR Information;` Information = bytes transferred on success.
- **OBJECT_ATTRIBUTES**: Length, RootDirectory, ObjectName
  (PUNICODE_STRING), Attributes (OBJ_CASE_INSENSITIVE, OBJ_INHERIT,
  OBJ_KERNEL_HANDLE ...), SecurityDescriptor, SecurityQualityOfService.
- **UNICODE_STRING**: USHORT Length, USHORT MaximumLength, PWSTR Buffer;
  Length in bytes without the terminator (byte semantics: community).
- Path forms (naming-a-file): `\\?\` skips normalisation, `\\.\` device
  namespace, `\??\` is the NT form of the Win32 "Global??" directory,
  `\\?\GLOBALROOT`; reserved names CON, NUL, COM1-9, LPT1-9.
- **RtlDosPathNameToNtPathName_U_WithStatus** is in Microsoft DevNotes:
  `(PCWSTR DosFileName, PUNICODE_STRING NtFileName, PWSTR *FilePart,
  PVOID Reserved)`, no header or import lib (GetProcAddress).
- FILE_INFORMATION_CLASS (wdm.h): FileDirectoryInformation 1,
  FileFullDirectoryInformation 2, FileBothDirectoryInformation 3,
  FileBasicInformation 4, FileStandardInformation 5, FileInternalInformation
  6, FileEaInformation 7, FileRenameInformation 10, FileNamesInformation 12,
  FileDispositionInformation 13, FilePositionInformation 14,
  FileAllocationInformation 19, FileEndOfFileInformation 20,
  FileIdBothDirectoryInformation 37, FileIdFullDirectoryInformation 38,
  FileDispositionInformationEx 64, FileRenameInformationEx 65,
  FileStatBasicInformation 77. Struct layouts of the classes: UNVERIFIED
  (not opened).
- NtReadFile/NtWriteFile/NtClose/NtQueryDirectoryFile/
  NtQueryAttributesFile/NtFlushBuffersFile/NtQueryInformationFile/
  NtSetInformationFile signatures: UNVERIFIED in this run (export names
  confirmed via Go x/sys).

## Console
- Console handles page (updated 2026-11-09): GetStdHandle may return a
  redirected file/pipe; then only ReadFile/WriteFile work. `CONIN$` /
  `CONOUT$` open the console even when redirected. Since Windows 8 console
  handles are FILE_DEVICE_CONSOLE (via NtQueryVolumeInformationFile
  FileFsDeviceInformation); GetFileType is not a reliable test (NUL is
  also FILE_TYPE_CHAR).
- Classic vs VT (updated 2025-08-05): VT sequences recommended for new
  code; still needed: GetStdHandle, SetStdHandle, Get/SetConsoleMode (VT
  opt-in), SetConsoleOutputCP/SetConsoleCP, AllocConsole, AttachConsole,
  FreeConsole, SetConsoleCtrlHandler, WriteConsole/ReadConsole,
  GetConsoleScreenBufferInfo. UTF-8 output works through WriteFile and
  WriteConsole.
- Architecture (devblog 2018-07-20): ConDrv.sys carries IOCTLs between apps
  and conhost.exe (API server, buffers, VT parser). `\Device\ConDrv` name
  UNVERIFIED.

## Memory
- VirtualAlloc (updated 2025-07-01): MEM_RESERVE, MEM_COMMIT (reads as
  zero), both; commit without reserve fails (ERROR_INVALID_ADDRESS);
  reserve rounds the address down to the allocation granularity, commit to
  a page. MEM_RESET, MEM_TOP_DOWN, MEM_WRITE_WATCH. The 64 KiB figure is
  not on that page (it defers to GetSystemInfo): UNVERIFIED here.
- PAGE_*: NOACCESS 0x01, READONLY 0x02, READWRITE 0x04, WRITECOPY 0x08,
  EXECUTE 0x10, EXECUTE_READ 0x20, EXECUTE_READWRITE 0x40,
  EXECUTE_WRITECOPY 0x80; GUARD 0x100 (not with NOACCESS), NOCACHE 0x200,
  WRITECOMBINE 0x400, TARGETS_INVALID 0x40000000 (CFG).
- Guard pages: first touch raises STATUS_GUARD_PAGE_VIOLATION
  (0x80000001) and clears the guard (one-shot).
- VirtualQuery → MEMORY_BASIC_INFORMATION for a run of pages with the same
  state/protection/allocation.
- NtAllocateVirtualMemory (community): `(HANDLE ProcessHandle, PVOID
  *BaseAddress, ULONG_PTR ZeroBits, PSIZE_T RegionSize, ULONG
  AllocationType, ULONG Protect)`. Free/Protect/Query signatures:
  UNVERIFIED in this run.

## Heap
- HeapAlloc: HEAP_NO_SERIALIZE 0x01, HEAP_GENERATE_EXCEPTIONS 0x04,
  HEAP_ZERO_MEMORY 0x08; failure returns NULL without SetLastError;
  alignment MEMORY_ALLOCATION_ALIGNMENT (16 on 64-bit).
- RtlCreateHeap/RtlAllocateHeap/...: not on Microsoft pages read. Our heap
  sits on NtAllocateVirtualMemory and exports HeapAlloc semantics.

## Threads
- CreateThread: stack size rounded to pages, 0 = the exe's default;
  CREATE_SUSPENDED 0x04; STACK_SIZE_PARAM_IS_A_RESERVATION 0x00010000
  makes the size the reserve, otherwise it is the commit. Returning from
  the thread function ends the thread with that code.
- RtlCreateUserThread (community, not Microsoft-documented): `(HANDLE
  Process, PSECURITY_DESCRIPTOR, BOOLEAN CreateSuspended, ULONG ZeroBits,
  SIZE_T MaximumStackSize, SIZE_T CommittedStackSize, START_ROUTINE,
  PVOID Parameter, PHANDLE Thread, PCLIENT_ID ClientId)`.
- NtCreateThreadEx: documentation status UNVERIFIED.
- NtQueryInformationThread (community): ThreadBasicInformation, ThreadTimes,
  ThreadPriority, ThreadQuerySetWin32StartAddress.

## Synchronisation
- WaitOnAddress (Win8+): sizes 1/2/4/8; returns at once if the value
  differs; WakeByAddressSingle/All; same process only; may return early,
  callers re-check.
- NtWaitForAlertByThreadId (community, Win8+): `(PVOID Address,
  PLARGE_INTEGER Timeout)`; woken by NtAlertThreadByThreadId; whether
  RtlWaitOnAddress uses it: UNVERIFIED.
- SRW locks: pointer-sized, shared/exclusive, not recursive, not FIFO, no
  upgrade, process-local; SleepConditionVariableSRW.
- CRITICAL_SECTION: process-local, fair but unordered; recursion and spin
  count not stated on the page read.
- NtCreateEvent (community): `(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
  EVENT_TYPE, BOOLEAN InitialState)`; NotificationEvent 0 (manual),
  SynchronizationEvent 1 (auto).
- NtWaitForSingleObject (community): `(HANDLE, BOOLEAN Alertable,
  PLARGE_INTEGER Timeout)`; NULL = infinite, 0 = poll, negative =
  relative in 100 ns units, positive = absolute. Results STATUS_WAIT_0 0,
  STATUS_ABANDONED_WAIT_0 0x80, STATUS_USER_APC 0xC0, STATUS_ALERTED
  0x101, STATUS_TIMEOUT 0x102.
- NtDelayExecution (community): `(BOOLEAN Alertable, PLARGE_INTEGER
  DelayInterval)`; zero = yield (may return STATUS_NO_YIELD_PERFORMED
  0x40000024).
- Mutant/semaphore/set/reset/multiple-wait signatures: UNVERIFIED in this run.

## NTSTATUS ([MS-ERREF] 2.3.1)
STATUS_SUCCESS 0x00000000, STATUS_PENDING 0x00000103, STATUS_TIMEOUT
0x00000102, STATUS_END_OF_FILE 0xC0000011, STATUS_NO_MEMORY 0xC0000017,
STATUS_OBJECT_NAME_NOT_FOUND 0xC0000034, STATUS_ACCESS_DENIED 0xC0000022,
STATUS_INVALID_HANDLE 0xC0000008, STATUS_GUARD_PAGE_VIOLATION 0x80000001.
RtlNtStatusToDosError is documented (winternl.h); unmapped values give
ERROR_MR_MID_NOT_FOUND (its value 317: UNVERIFIED). Severity-bit layout:
UNVERIFIED in this run.

## Sources
| Title | URL | Date | Gave |
|---|---|---|---|
| ZwCreateFile | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwcreatefile | 2022-12-14, upd. 2026-01-09 | signature, dispositions, options |
| NtCreateFile | https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntcreatefile | upd. 2025-08-15 | user-mode form |
| FILE_INFORMATION_CLASS | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ne-wdm-_file_information_class | upd. 2025-10-08 | class values |
| IO_STATUS_BLOCK | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_io_status_block | upd. 2024-02-22 | layout |
| OBJECT_ATTRIBUTES | https://learn.microsoft.com/en-us/windows/win32/api/ntdef/ns-ntdef-_object_attributes | 2023-08-09 | members |
| Naming files | https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file | upd. 2025-04-11 | path namespaces, reserved names |
| RtlDosPathNameToNtPathName_U_WithStatus | https://learn.microsoft.com/windows/win32/devnotes/rtldospathnametontpathname_u_withstatus | 2023-08-30 | signature |
| RtlNtStatusToDosError | https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-rtlntstatustodoserror | upd. 2024-11-20 | mapping |
| [MS-ERREF] 2.3.1 | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55 | — | NTSTATUS values |
| VirtualAlloc | https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc | upd. 2025-07-01 | reserve/commit |
| Memory protection constants | https://learn.microsoft.com/en-us/windows/win32/memory/memory-protection-constants | 2022-05-18 | PAGE_* |
| Creating guard pages | https://learn.microsoft.com/en-us/windows/win32/memory/creating-guard-pages | upd. 2025-03-12 | one-shot guard |
| VirtualQuery | https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualquery | 2024-02-05 | regions |
| HeapAlloc | https://learn.microsoft.com/en-us/windows/win32/api/heapapi/nf-heapapi-heapalloc | 2024-02-02 | flags, alignment |
| CreateThread | https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createthread | 2023-07-31 | stack flags |
| WaitOnAddress | https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitonaddress | upd. 2024-02-22 | semantics |
| SRW locks | https://learn.microsoft.com/en-us/windows/win32/sync/slim-reader-writer--srw--locks | upd. 2025-04-15 | properties |
| InitializeCriticalSection | https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-initializecriticalsection | upd. 2025-08-27 | fairness |
| Console handles | https://learn.microsoft.com/en-us/windows/console/console-handles | upd. 2026-11-09 | handle rules |
| Classic vs VT | https://learn.microsoft.com/en-us/windows/console/classic-vs-vt | upd. 2025-08-05 | required classic calls |
| Inside the Windows Console | https://devblogs.microsoft.com/commandline/windows-command-line-inside-the-windows-console/ | 2018-07-20 | ConDrv/conhost |
| NtDoc (community) | https://ntdoc.m417z.com/ | — | NtAllocateVirtualMemory, RtlCreateUserThread, NtWaitForAlertByThreadId, NtWaitForSingleObject, NtCreateEvent, NtDelayExecution, NtQueryInformationThread |
| Go x/sys/windows | https://pkg.go.dev/golang.org/x/sys/windows | v0.50.0, 2026-11-06 | export names used in the wild |
