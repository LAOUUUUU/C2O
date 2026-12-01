# Toolchain probe on the build box (our own observation)

Run 2026-12-01 by the `win` session (Opus) in a throwaway folder on the box
(`/root/c2o-win-probe`, deleted afterwards). Nothing from it is in the repo.
This is "behaviour we observe ourselves" under docs/CLEANROOM.md.

## Box tools
`Ubuntu clang version 21.1.8`; present in `/usr/bin`: `clang`, `lld-link`,
`ld.lld`, `llvm-dlltool`, `llvm-lib`, `llvm-rc`, `llvm-objdump`,
`llvm-readobj`. No llvm-mingw (`aarch64-w64-mingw32-clang` missing). No
Microsoft SDK or libraries anywhere.

## What was built
- A fake `ntdll.dll` from one C file + a `.def` (two exports, each a
  `svc` with the call number in x8), no CRT, linked with
  `lld-link /dll /noentry /nodefaultlib /machine:arm64 /def:ntdll.def
  /implib:ntdll.lib`. It produced the DLL and its import library.
- `hello.exe` from one C file with `__declspec(dllimport)` calls into it, a
  `__declspec(thread)` variable, a TLS callback in `.CRT$XLB` and a
  hand-written `_tls_used`, linked with `lld-link /nodefaultlib
  /machine:arm64 /subsystem:console /entry:mainCRTStartup hello.o
  ntdll.lib`. 3,584 bytes.
- `llvm-dlltool -m arm64 -d ntdll.def -l ntdll2.lib` also works.

## What the output looked like (llvm-readobj)
- Machine `IMAGE_FILE_MACHINE_ARM64 (0xAA64)`, ImageBase `0x140000000`,
  Subsystem `WINDOWS_CUI (3)`, subsystem version 6.0.
- lld-link's defaults: DllCharacteristics `0x8160` = DYNAMIC_BASE (0x40),
  HIGH_ENTROPY_VA (0x20), NX_COMPAT (0x100), TERMINAL_SERVER_AWARE
  (0x8000). So by default our test images are relocatable and NX.
- Imports: one descriptor for `ntdll.dll`, separate ILT and IAT, both
  symbols by name (hint 0).
- Base relocations: only `DIR64` entries plus one `ABSOLUTE` padding entry
  (block padding). No ARM64-specific base relocation types appeared.
- TLS directory present: StartAddressOfRawData / EndAddressOfRawData /
  AddressOfIndex / AddressOfCallBacks are **virtual addresses** (VA, based
  on ImageBase 0x140000000), not RVAs, so they need base relocations too.
- `_tls_used`, `_tls_index` and the `.CRT$XL*` bracket symbols are not
  provided by the linker: with `/nodefaultlib` our own startup object must
  define them (normally the CRT does). Our "c2o-crt0" for test programs has
  to carry this.

## Code generation facts
- A function with a 9,000-byte frame calls `__chkstk`
  (`IMAGE_REL_ARM64_BRANCH26 __chkstk`). With `/nodefaultlib` the link
  would fail unless we provide `__chkstk` (our ntdll or crt0 must export
  one) or compile with `-mno-stack-arg-probe` (then no call is emitted).
- Ordinary non-leaf functions get `.pdata` and `.xdata` automatically
  (`--target=aarch64-pc-windows-msvc`, -O2).
- `__try/__except` compiles at -O0 and -O2 and references
  `__C_specific_handler` (we must export it from our ntdll).
- C++ `try/catch` (`-fcxx-exceptions -fexceptions`) references
  `__CxxFrameHandler3` (not FH4) in clang 21.
- Plain `clang --target=aarch64-pc-windows-msvc -O2` (the clang driver,
  not clang-cl) emits **no** stack cookie. With `-fstack-protector-strong`
  it references `__security_cookie` and `__security_check_cookie`, which
  our crt0 or ntdll would then have to supply. (clang-cl's `/GS` default
  was not checked.)

## Second probe (same day): TEB offsets and trap instructions in codegen
- `__declspec(thread) int t; return t;` compiles to
  `ldr x9, [x18, #0x58]` (TEB.ThreadLocalStoragePointer), `_tls_index`
  loaded through ADRP/LDR, `ldr x8, [x9, x8, lsl #3]` (the module's TLS
  block from that array), then the variable at its `SECREL` offset. So
  **TEB+0x58 is hard ABI**: compiled code reads it directly, our loader
  must fill it per thread with an array of per-module TLS blocks indexed by
  each module's `_tls_index`. (This matches the community x64 offset 0x58.)
- `__debugbreak()` → `brk #0xf000`. `__fastfail(7)` → `mov`, `brk #0xf003`
  (code in x0, presumably), then `brk #0x1`. The NT personality's fault hook
  must turn the BRK immediate (ESR ISS) into the right exception:
  0xF000 → STATUS_BREAKPOINT; 0xF003 → fast fail (terminate, no handlers).
- Integer division `a/b` compiles to a bare `sdiv` with **no** zero check
  in clang 21 (AArch64 `sdiv` returns 0 for b = 0, no trap). So clang-built
  programs never raise STATUS_INTEGER_DIVIDE_BY_ZERO by themselves; whether
  MSVC inserts a check (`brk` with another immediate) was not checked.
