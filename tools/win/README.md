# tools/win/

The ARM64 Windows test kit (W0): our own test programs and DLLs, built with
clang and lld-link and no Microsoft headers or libraries. `make win-kit`
builds them into `build/win/` (rules in [mk/win.mk](../../mk/win.mk));
`make test-host` builds them first, because `test_pe` reads them. Needs
`lld-link`, `llvm-dlltool`, `llvm-lib`, `llvm-readobj` and `llvm-nm` on
`PATH` (or named by `LLD_LINK=`, `LLVM_READOBJ=` and so on). `hello.exe` is
also linked with Microsoft-style alignment (`hello-align.exe`) and a
512-byte DOS stub (`hello-stub.exe`). See
[docs/modules/pe.md](../../docs/modules/pe.md).

## Files
| File | What |
|---|---|
| [crt0/crt0.c](crt0/crt0.c) | Startup object for test programs: `_tls_used` (the TLS directory), the `.tls` and `.CRT$XL*` brackets, `_tls_index`, and `mainCRTStartup`, which calls `main` and ends the process with `NtTerminateProcess`. |
| [crt0/chkstk.S](crt0/chkstk.S) | `__chkstk`: touches each whole 4 KiB page of a big frame, top down (x15 = size / 16; clobbers x16, x17). |
| [crt0/delayhelper.c](crt0/delayhelper.c) | A placeholder `__delayLoadHelper2` that traps, so programs using `/delayload` link; the real one comes with the loader (W2). |
| [def/ntdll.def](def/ntdll.def) | The ntdll exports test programs import; `llvm-dlltool` makes `ntdll.lib` from it. |
| [progs/hello.c](progs/hello.c) | The test program: imports by name and ordinal, a delay-loaded DLL, TLS variable and callback, relocated pointers, a big frame, `.pdata`. |
| [progs/testdll.c](progs/testdll.c), [progs/testdll.def](progs/testdll.def) | A DLL with named, ordinal-only, data and forwarder exports. |
| [progs/delaydll.c](progs/delaydll.c) | The DLL `hello.exe` delay-loads. |
| [progs/hybrid.c](progs/hybrid.c), [progs/ec_stub.c](progs/ec_stub.c) | One DLL built as ARM64X (parsed as ARM64) and as ARM64EC (machine 0x8664, refused); the stub stands in for an OS symbol ARM64EC code needs. |
| [readobj_facts.py](readobj_facts.py) | `readobj_facts.py FILE` (`LLVM_READOBJ` names the tool): what `llvm-readobj` sees in a PE file, as plain fact lines that `test_pe` compares with our parser's. |
