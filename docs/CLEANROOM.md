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

## Keep a trail
Every non-trivial file says in its header comment where its knowledge came
from (for example "written from the PE/COFF spec on learn.microsoft.com").
Research briefs under `research/` record the sources read.
