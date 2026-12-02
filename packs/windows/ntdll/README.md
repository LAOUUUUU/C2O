# packs/windows/ntdll/

Our own `ntdll.dll`, version 0 (W1), built with clang and lld-link
(`/dll /noentry`, base 0x180000000) into `build/win/ntdll.dll`, plus the
import library test programs link against (`build/win/ntdll-v0.lib`). It
ships in `windows-support.c2pack` as `lib/ntdll.dll`. See
[docs/modules/nt.md](../../../docs/modules/nt.md).

## Files
| File | What |
|---|---|
| [ntdll.def](ntdll.def) | Exports: `NtTerminateProcess`, `NtWriteFile`, `NtClose`, `C2oAbiVersion`, `C2oLdrStart`. |
| [syscalls.S](syscalls.S) | One stub per call: `mov x8, #n; svc #0x4E; ret` (numbers from `../common/ntcall.h`). The only SVCs the `nt` module accepts are these. |
| [ldr.c](ldr.c) | `C2oLdrStart(peb)`: where every Windows program starts. Parses the program's headers from memory, sets up its TLS (static 16 KiB block, `TEB+0x58`), runs its TLS callbacks, calls its entry point and ends the process with the result. |
