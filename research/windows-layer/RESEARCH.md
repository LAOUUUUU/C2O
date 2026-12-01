# Windows layer: .exe and .msi

Research pass 2026-11-30. Items marked *unverified* need checking before code.

## PE/COFF loader
- Spec: https://learn.microsoft.com/en-us/windows/win32/debug/pe-format
  (MZ stub, PE header, optional header, sections, data directories).
- Loader steps: map sections by RVA and alignment, apply base relocations
  (`.reloc`), resolve imports through IAT thunks, run TLS callbacks, register
  `.pdata` for unwinding.
- ARM64 unwinding: `.pdata` is 8-byte records (function RVA + packed unwind
  data or a `.xdata` pointer); must work mid-prolog/epilog.
  https://learn.microsoft.com/en-us/cpp/build/arm64-exception-handling
  x64: https://learn.microsoft.com/cpp/build/exception-handling-x64
- ARM64EC (machine 0xA641): native ARM64 and emulated x64 code in one process;
  registers map 1:1 to x64. https://learn.microsoft.com/windows/arm/arm64ec-abi
- Arm64X (0xA64E): one file with ARM64 and ARM64EC code; the default view looks
  like plain ARM64. https://learn.microsoft.com/en-us/windows/arm/arm64x-pe
- Microsoft's system DLLs are Arm64X, so x64 processes call native code without
  a second copy of the system. C2O copies the idea: translated code calls
  native C2O DLLs through thunks.

## x86-64 to ARM64 translation
- Rosetta 2: AOT at install plus JIT for JIT-ing apps.
  https://developer.apple.com/documentation/apple-silicon/about-the-rosetta-translation-environment
- Prism (Windows 11 24H2+): JIT, can precompile to ARM64EC.
  https://learn.microsoft.com/windows/arm/apps-on-arm-x86-emulation
- FEX-Emu, Box64: user-space dynarecs; Box64 docs cover lazy flags, SMC, x87.
  https://github.com/ptitSeb/box64/blob/main/docs/CHANGELOG.md
- Apple TSO: Apple cores have a runtime TSO toggle in ACTLR_EL1 (Asahi patch
  series, 2024; bit position *unverified*). Global TSO cost about 9%.
  https://lore.kernel.org/asahi/20240411-tso-v1-1-754f11abfbff@marcan.st/T/
  No public Hypervisor.framework API sets TSO per vCPU was found, so under HVF
  use barriers.
- Hard parts: x87, SSE/AVX on 128-bit NEON, memory ordering on atomics and
  unaligned access, self-modifying code, lazy flags, signal-time context.

## Win32 surface
- Core: ntdll, kernelbase/kernel32, user32, gdi32, advapi32, ucrt, ole32,
  comctl32, D3D. Modern apps link API sets (`api-ms-win-*`):
  https://learn.microsoft.com/windows/win32/apiindex/windows-apisets
- Scope reference: Wine is millions of lines (current count *unverified*).
- Clean-room sources: Microsoft Learn Win32 reference, [MS-*] Open Specs.

## MSI
- Container: OLE Compound File, [MS-CFB]
  https://learn.microsoft.com/openspecs/windows_protocols/ms-cfb/
- Tables: Property, Feature, Component, File, Directory, Registry, Media,
  CustomAction, InstallExecuteSequence.
  https://learn.microsoft.com/windows/win32/msi/database-tables
- Embedded CAB (MSZIP, LZX; Quantum has no Microsoft spec).
  https://learn.microsoft.com/previous-versions/bb417343(v=msdn.10)
- Custom action types 1/2/17/18/34/50 plus scripts.
- Minimal msiexec: CFB, tables, CAB extract, copy files, write registry, run
  InstallExecuteSequence. No UI, rollback or repair at first.
- Inno Setup and NSIS: PE stub with appended data; need their own unpackers.

## Graphics
- GDI for windows and dialogs; D3D9/11 for most games; D3D12 for new ones.
- Architecture references: DXVK (D3D8-11 to Vulkan), vkd3d-proton (D3D12),
  D3DMetal (Apple, closed), DXMT (D3D11 to Metal). C2O has no Vulkan, so D3D
  maps onto C2O's own GPU API later.

## Milestones (recommended)
1. ARM64 console `.exe`: imports, relocs, TLS.
2. ntdll/kernel32 subset: files, console, heap, threads.
3. x64 console via the translator.
4. Arm64X-style thunks to native DLLs.
5. user32/gdi32 on the window server.
6. D3D on C2O's GPU API.
7. MSI + CAB, then Inno and NSIS.
