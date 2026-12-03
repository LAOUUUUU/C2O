# packs/windows/ntdll/

Our own `ntdll.dll` (W1, W2), built with clang and lld-link
(`/dll /noentry`, base 0x180000000) into `build/win/ntdll.dll`, plus the
import library test programs link against (`build/win/ntdll-v0.lib`). It
ships in `windows-support.c2pack` as `lib/ntdll.dll`. See
[docs/modules/nt.md](../../../docs/modules/nt.md).

## Files
| File | What |
|---|---|
| [ntdll.def](ntdll.def) | Exports: the NT calls (`NtTerminateProcess`, `NtWriteFile`, `NtClose`, `NtUnmapViewOfSection`, `Nt{Allocate,Free,Protect,Query}VirtualMemory`), the loader (`C2oLdrStart`, `LdrLoadDll`, `LdrUnloadDll`, `LdrGetProcedureAddress`, `LdrGetDllHandle`, `LdrAddDllDirectory`, `LdrRemoveDllDirectory`, `LdrSetDefaultDllDirectories`, `RtlExitUserProcess`, `C2oLdrResolveDelayImport`), `C2oAbiVersion`. |
| [syscalls.S](syscalls.S) | One stub per call: `mov x8, #n; svc #0x4E; ret` (numbers from `../common/ntcall.h`). The only SVCs the `nt` module accepts are these; `C2oMapImage` is private (not exported). |
| [ldr.c](ldr.c) | The loader (W2): `C2oLdrStart(peb)` (records for the program and ntdll, the program's imports bound and its DLLs attached as one operation, its entry called, `RtlExitUserProcess` at the end), module records and `PEB_LDR_DATA`, the loader lock, the search order, slot writes through `NtProtectVirtualMemory` one page at a time, TLS slots and blocks, `DllMain` order, rollback, unload, the `Ldr*` calls and the delay-load resolver; a small allocator for its records. |
| [ldr_core.h](ldr_core.h), [ldr_core.c](ldr_core.c) | W2. Pure (host-tested by `tests/host/test_ldr.c`): DLL names, UTF-8/UTF-16, the API set table and rule, forwarder strings, export lookup with forwarders, import binding, delay-load slots. |
| [mem.c](mem.c) | `memset`, `memcpy`, `memmove` (clang emits calls to them; ntdll links no library). |
