# Clean-room rules

C2O is our own code, written from public information. These rules keep it
that way, legally and in fact.

## Allowed sources
- Public specifications: Arm Architecture Reference Manual, Arm TRMs, the
  device tree spec, the arm64 boot protocol, the C and C++ standards and ABIs.
- Microsoft's public docs: learn.microsoft.com (Win32 API, PE/COFF format,
  ARM64 ABI and unwinding, MSI database tables) and the [MS-*] Open
  Specifications (MS-CFB, MS-VHDX, ...).
- Apple's public developer documentation and the public SDK headers, for API
  names and documented behaviour. Apple's APSL open-source code may be read as
  a reference but never copied.
- RFCs, W3C, ISO/ECMA, ITU and Unicode specs for file formats and protocols.
- Asahi Linux's public docs, for hardware facts only (addresses, register
  meanings). Their code (m1n1, kernel drivers) is not used.
- QEMU's docs and behaviour, to learn how the emulated hardware works.
- Behaviour we observe ourselves by testing, probing registers and tracing.

## Not allowed
- Copying code from Wine, ReactOS, Darling, GNUstep, Asahi/m1n1, Linux, BSDs,
  FEX, Box64, or any other OS or emulator. Reading them for scope is a grey
  area: prefer the spec, and never write the matching C2O code from memory
  of it.
- Leaked or otherwise non-public Apple or Microsoft material, in any form.
- Disassembling closed Apple or Microsoft binaries to copy their
  implementation.
- Shipping patent-pool codecs (H.264, HEVC, AAC) in the default build, or any
  RAR code (UnRAR licence).

## Mac track (approved 2026-12-01, from research/mac-track/RESEARCH.md)
- **May read as specifications:** the public macOS SDK headers (in Xcode or
  the Command Line Tools) for names, constants and struct layouts; Apple's
  APSL open source (xnu, dyld, objc4, cctools, Libc, CF) for numbers,
  layouts and behaviour; Apple developer docs, technotes and WWDC talks;
  clang/LLVM docs (ARC, Blocks, TextAPI, lld). Record what was read in the
  research notes.
- **Write our own headers.** Constants and field names are facts we may
  use; header text, comments and code bodies are not. Tables in our docs
  first, then our own declarations.
- **May observe:** what macOS does when our own programs run on it (probes
  and oracle runs), and the symbol names a binary imports or exports
  (`nm`, `dyld_info`): that is API surface, the same thing the SDK lists.
- **Never:** disassemble or decompile Apple's binaries (dyld, libSystem,
  frameworks, the shared cache, `/usr/lib/swift`) to copy how they work;
  extract the shared cache; ship, commit or load any Apple dylib,
  framework, header or `.tbd`; use Darling (GPL-3) or GNUstep (LGPL) code;
  dump Apple frameworks' private ObjC metadata to clone private APIs (a
  private method is implemented only when a third-party app's own
  `__objc_selrefs` shows it needs it, and the note says which app).
- **Test binaries** in the repo are built from our own sources only; real
  apps are tested locally from the user's own copies and never committed.
- **No Apple keys or certificates** in C2O, and no attempt to pass Apple's
  signature or notarization checks.
- **Names:** say "runs Mac apps" (describing compatibility); never use
  Apple logos or present C2O as macOS.

## Keep a trail
Every non-trivial file says in its header comment where its knowledge came
from (for example "written from the PE/COFF spec on learn.microsoft.com").
Research briefs under `research/` record the sources read.
