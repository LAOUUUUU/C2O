# tools/win/

The ARM64 Windows test kit (W0): our own test programs and DLLs, built with
clang and lld-link and no Microsoft headers or libraries. `make win-kit`
builds them into `build/win/` (rules in [mk/win.mk](../../mk/win.mk));
`make test-host` builds them first, because `test_pe` reads them. Needs
`lld-link`, `llvm-dlltool`, `llvm-readobj` and `llvm-nm` on `PATH` (or named
by `LLD_LINK=`, `LLVM_READOBJ=` and so on; libraries are made with
`lld-link /lib`, `LLVM_LIB=` to change it). `hello.exe` is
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
| [w1/](w1/) | W1 test programs, linked against our ntdll (`make win-w1`): `w1-hello` (prints a line), `w1-exit` (ends with `0xC0000005`), `w1-tls` (TLS variable and callback through `TEB+0x58`), `w1-tlsbig` (a 20,000-byte TLS template: ended with `0xC0000017`), `w1-x18` (x18 = TEB across calls and preemption), `w1-stack` (a 512 KiB frame, every page written), `w1-calls` (the calls' error answers, a 66,000-byte write, a bad status block stopping a write, the image path and command line printed back, exit 0x12A), `w1-reloc` (built at ntdll's base and at 0, so ntdll or the program must move; prints where both went), `w1-gate` (calls the kernel itself with the NT gate, linked below and above ntdll, and with the native gate: must be killed); `w1lib.h` holds their helpers. Run by `tests/boot/cases.d/win.sh`. |
| [damage_pe.py](damage_pe.py) | `damage_pe.py IN OUT KIND`: a damaged copy of a program (`trunc`, `wx`: a W+X section, `x64`: machine 0x8664, `reloc`: an unknown relocation type and base 0, so it only shows when the image moves; `dll`: imports from `ntxyz.dll`; `sym`: imports `NtWriteFilx`; `noreloc`: the relocation directory emptied, made from `w1-reloc-zero`, which must move). The kernel must refuse each. |
