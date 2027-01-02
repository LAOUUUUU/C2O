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
| [crt0/crt0.c](crt0/crt0.c) | Startup object for test programs: `mainCRTStartup`, which calls `main` and ends the process through ntdll's `RtlExitUserProcess` (DLLs detached first). |
| [crt0/tls.c](crt0/tls.c) | `_tls_used` (the TLS directory), the `.tls` and `.CRT$XL*` brackets and `_tls_index`, for programs and DLLs with TLS (split from crt0 in W2). |
| [crt0/chkstk.S](crt0/chkstk.S) | `__chkstk`: touches each whole 4 KiB page of a big frame, top down (x15 = size / 16; clobbers x16, x17). |
| [crt0/delayhelper.c](crt0/delayhelper.c) | `__delayLoadHelper2`, called by lld-link's `/delayload` thunks: hands the descriptor and slot to our ntdll's `C2oLdrResolveDelayImport`. |
| [def/ntdll.def](def/ntdll.def) | The ntdll exports test programs import; `llvm-dlltool` makes `ntdll.lib` from it. |
| [progs/hello.c](progs/hello.c) | The test program: imports by name and ordinal, a delay-loaded DLL, TLS variable and callback, relocated pointers, a big frame, `.pdata`. |
| [progs/testdll.c](progs/testdll.c), [progs/testdll.def](progs/testdll.def) | A DLL with named, ordinal-only, data and forwarder exports. |
| [progs/delaydll.c](progs/delaydll.c) | The DLL `hello.exe` delay-loads. |
| [progs/hybrid.c](progs/hybrid.c), [progs/ec_stub.c](progs/ec_stub.c) | One DLL built as ARM64X (parsed as ARM64) and as ARM64EC (machine 0x8664, refused); the stub stands in for an OS symbol ARM64EC code needs. |
| [readobj_facts.py](readobj_facts.py) | `readobj_facts.py FILE` (`LLVM_READOBJ` names the tool): what `llvm-readobj` sees in a PE file, as plain fact lines that `test_pe` compares with our parser's. |
| [w1/](w1/) | W1 test programs, linked against our ntdll (`make win-w1`): `w1-hello` (prints a line), `w1-exit` (ends with `0xC0000005`), `w1-tls` (TLS variable and callback through `TEB+0x58`), `w1-tlsbig` (a 20,000-byte TLS template: refused in W1, runs since W2), `w1-x18` (x18 = TEB across calls and preemption), `w1-stack` (a 512 KiB frame, every page written), `w1-calls` (the calls' error answers, a 66,000-byte write, a bad status block stopping a write, the image path and command line printed back, exit 0x12A), `w1-reloc` (built at ntdll's base and at 0, so ntdll or the program must move; prints where both went), `w1-gate` (calls the kernel itself with the NT gate, linked below and above ntdll, and with the native gate: must be killed); `w1lib.h` holds their helpers. Run by `tests/boot/cases.d/win.sh`. |
| [w2/](w2/) | W2 test DLLs and programs (`make win-w2`), each DLL with a `.def` file (import libraries come from them, so DLLs that import each other link in any order): a diamond `w2a` → `w2b`, `w2c` → `w2d` (named, ordinal-only and data exports) at their own bases; `w2e`/`w2fwd` (forwarders by name, ordinal, two hops, to an API set, to nothing); `w2-apihost` (hosts our test contract `ext-c2o-w2test-l1-1`); `w2tls` (static TLS, aligned, a callback), `w2tls2` (TLS loaded at run time); `w2fail` (`DllMain` says no); `w2cyc1`/`w2cyc2` (a cycle); `w2base` (linked at the programs' base); `w2nest` (loads DLLs from a TLS callback and from its `DllMain`); `w2sub` (in `sub/`, found only through added folders); `w2bad` (a damaged `w2d`). Programs: `w2-load`, `w2-fwd`, `w2-apiset`, `w2-delay`, `w2-base`, `w2-dyn` (run-time loading), `w2-vm` (memory calls), and `w2-imports.c` built six ways whose imports can't be satisfied, plus `w2-delaymiss`. `w2lib.h` holds their helpers. Run by `tests/boot/cases.d/win.sh`. |
| [damage_pe.py](damage_pe.py) | `damage_pe.py IN OUT KIND`: a damaged copy of a program (`trunc`, `wx`: a W+X section, `x64`: machine 0x8664, `reloc`: an unknown relocation type and base 0, so it only shows when the image moves; `dll`: imports from `ntxyz.dll`; `sym`: imports `NtWriteFilx`; `noreloc`: the relocation directory emptied and `DYNAMIC_BASE` cleared, made from `w1-reloc-zero`, which must move). The kernel must refuse each. |
| [boot.sh](boot.sh) | `sh tools/win/boot.sh IMG`: only the Windows boot cases (`tests/boot/cases.d/win.sh`) on a development image; `HVF=1` runs them under Apple's hypervisor. |
