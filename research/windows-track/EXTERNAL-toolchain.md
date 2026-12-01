# Toolchain for ARM64 PE files without Microsoft libraries

Read 2026-12-01 by a Haiku research agent (saved from its report by the
`win` session; the agent returned text instead of writing the file). Items
the agent marked UNVERIFIED that our own box probe settled are marked
**[probe]**: see [EXTERNAL-toolchain-probe.md](EXTERNAL-toolchain-probe.md).

## Findings
- **llvm-mingw** latest release `20261117`, LLVM 23.1.6, published
  2026-11-18 (GitHub API `releases/latest`); assets include
  `llvm-mingw-20261117-ucrt-aarch64.zip` and an ubuntu-22.04 aarch64
  tarball. UCRT is the default; four target architectures incl. arm64.
  Licence: ISC for the scripts/wrappers, components keep their own (LLVM:
  Apache-2.0 WITH LLVM-exception). The box runs clang 21.1.8, two majors
  older.
- **mingw-w64** (headers + CRT): ZPL-2.1 "with exception of" files marked
  Public Domain, BSD or LGPL (check per file).
- **lld-link** accepts almost all link.exe options (exotic ones like
  `/DRIVER` not); `.def` directives EXPORTS, HEAPSIZE, STACKSIZE, NAME,
  VERSION (lld docs, lld 24 dev).
- **Delay-load** needs delayimp.lib unless you write your own helper
  (Microsoft documents writing your own); kernel32 can't be delay-loaded,
  data imports not supported, `__declspec(thread)` not handled in
  delay-loaded DLLs. lld's tests alias `__delayLoadHelper2` via
  `/alternatename:`.
- **`__chkstk`** on ARM64: size in x15 in 16-byte units, probes every
  4 KiB, clobbers x16/x17 (Microsoft ABI page; compiler-rt chkstk.S).
  **[probe]** clang emits `bl __chkstk` for a 9,000-byte frame;
  `-mno-stack-arg-probe` removes it.
- **/GS** (MSVC) is on by default; an alternate entry point must call
  `__security_init_cookie`. **[probe]** plain clang (not clang-cl) emits no
  cookie unless `-fstack-protector*` is given.
- **TLS**: `_tls_used` supplies the TLS directory; AddressOfCallBacks is a
  NULL-terminated array of `(DllHandle, Reason, Reserved)` callbacks,
  DLL_PROCESS_ATTACH = 1 (PE spec). **[probe]** lld-link does not define
  `_tls_used`; with `/nodefaultlib` our startup object must.
- **Unwind**: `.pdata` 8-byte records + `.xdata` or packed form; LLVM emits
  it from MCWin64EH. **[probe]** emitted automatically at -O2.
- **SEH**: the LLVM 21 notes say nothing about aarch64-windows SEH; the 2026
  "Windows SEH" patch (PR #184953) is 32-bit ARM. **[probe]** clang 21
  compiles `__try/__except` for aarch64-pc-windows-msvc at -O0 and -O2 and
  references `__C_specific_handler`; C++ `try/catch` references
  `__CxxFrameHandler3`.
- **Import libraries**: `llvm-dlltool -m arm64 -d foo.def -l foo.lib` or
  `llvm-lib /def:foo.def /machine:arm64 /out:foo.lib` (`/def` needs
  `/machine`; added 2023). **[probe]** both dlltool and lld-link `/implib`
  work.
- **ARM64EC/ARM64X**: lld gained ARM64EC delay-load (PR #110042, 2024) and
  ARM64X delay-load (PR #124600, 2025) (mailing-list snippets). llvm-mingw
  README does not name ARM64EC.
- **Inspecting output**: `llvm-readobj --coff-imports --coff-exports
  --coff-basereloc --coff-tls-directory --unwind --coff-load-config
  --coff-debug-directory --coff-resources` (llvm-readobj docs).

## Still unverified
`_fltused` needs; `/guard:cf` and `/fixed` behaviour on ARM64 in lld;
`arm64ec-*` triple names; any Linux-side PE test runner.

## Sources
| Title | URL | Date | Gave |
|---|---|---|---|
| llvm-mingw README | https://github.com/mstorsjo/llvm-mingw | — | arches, UCRT default |
| llvm-mingw latest release (API) | https://api.github.com/repos/mstorsjo/llvm-mingw/releases/latest | 2026-11-18 | 20261117, LLVM 23.1.6 |
| llvm-mingw LICENSE | https://github.com/mstorsjo/llvm-mingw/blob/master/LICENSE.txt | — | ISC |
| mingw-w64 | https://github.com/mingw-w64/mingw-w64 | — | ZPL-2.1 + exceptions |
| lld Windows support | https://lld.llvm.org/windows_support.html | 2026-12-01 (lld 24 dev) | options, .def directives |
| Clang 21.1.0 notes | https://releases.llvm.org/21.1.0/tools/clang/docs/ReleaseNotes.html | 2025 | no aarch64 SEH entry |
| llvm-readobj | https://llvm.org/docs/CommandGuide/llvm-readobj.html | — | COFF options |
| compiler-rt chkstk.S | https://llvm.googlesource.com/llvm-project/+/refs/heads/main/compiler-rt/lib/builtins/aarch64/chkstk.S | main | __chkstk contract |
| ARM64 ABI conventions | https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions | upd. 2025-11-05 | x15 probe, x18 |
| ARM64 exception handling | https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling | 2026-10-14 | .pdata/.xdata |
| PE format | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | 2026-09-10 | machines, TLS |
| Delay-loaded DLLs | https://learn.microsoft.com/en-us/cpp/build/reference/linker-support-for-delay-loaded-dlls | 2021-01-19 | helper, limits |
| /GS | https://learn.microsoft.com/en-us/cpp/build/reference/gs-buffer-security-check | upd. 2025-05-29 | cookie |
| PR #184953 (snippet) | https://lists.llvm.org/pipermail/cfe-commits/Week-of-Mon-20260302/817480.html | 2026 | ARM32 SEH |
| PR #110042 (snippet) | https://lists.llvm.org/pipermail/llvm-commits/Week-of-Mon-20240923/1463489.html | 2024 | ARM64EC delay-load |
| PR #124600 (snippet) | https://lists.llvm.org/pipermail/llvm-commits/Week-of-Mon-20250127/1554975.html | 2025 | ARM64X delay-load |
| llvm-lib /def (snippet) | https://lists.llvm.org/pipermail/llvm-commits/Week-of-Mon-20230227/1132433.html | 2023-03-01 | /def support |
