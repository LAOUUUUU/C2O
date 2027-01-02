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

## Records (sources outside the allowed list, kept in the open)
- **ramfb config layout (G1, 2026-12-01):** QEMU has no written spec for
  ramfb's fw_cfg file (address, fourcc, flags, width, height, stride; 28
  bytes, big-endian). An early research pass read QEMU's `ramfb.c` for this
  layout (flagged in `research/desktop/EXTERNAL-gpu-display.md`). Only the
  interface facts were used, the driver was written without that code, and
  the layout is confirmed by our own screendumps. Everything else in the
  display and input drivers came from the virtio spec (5.7, 5.8) and QEMU's
  docs.
- **virtio-input event codes (G3):** the virtio spec defers key and button
  codes to the evdev numbering. We use the names and numbers only (an
  interface, not code), and the ones we use are confirmed by QMP
  `input-send-event` observation.
- **Console font (G4):** the 8x16 bitmap font is our own drawing, kept as
  text in `kernel/drivers/display_font.txt` and turned into
  `display_font.h` by `tests/boot/display/font_table.py`. It was drawn on
  the grid by us and not traced or converted from any other font.
- **9P2000.L numbers (disk lane D7, 2026-12-03):** the 9P2000.L notes
  (diod's protocol.md) and the 9P2000 RFC draft give every message's
  fields but not the numeric message types, and 9P2000.L's errors and open
  flags are Linux's errno and open(2) values; the virtio 9P transport has
  no section in VIRTIO 1.3. We use those numbers as interface facts (as
  with the evdev codes above), no code was read (not QEMU's 9P server,
  not Linux's or diod's), and each one D7 uses is confirmed by observation
  against QEMU's 9P server in the `disk-9p-*` boot cases. Details:
  `research/persistent-disk/EXTERNAL-9p.md`, Addendum.
- **PCI register numbers (G-utm, decision 028, 2026-12-09):** PCI-SIG's
  specifications are members-only, so the register numbers no public
  document we could read states are interface facts derived from our own
  observation against QEMU 11.1.3 (Lao's decision 1, as with 9P). Search
  results once showed snippets of other projects' PCI source to a research
  agent; those values were never written down and are not used. Found
  from public documents only: the ECAM formula (Arm BSA), the type 0
  header offsets (AMD PG213), BAR sizing and space bits (IEEE 1275 PCI
  binding), the capability header and vendor capability (virtio 1.3 4.1.4).
  Observed by `c2o.test=pci-observe` (`kernel/core/ktest_pci.c`, boot case
  `pci-observe` in `tests/boot/cases.d/pci.sh`, which checks every
  conclusion again on each run):
  - dword 0x04: the low half is the writable Command register (bits
    0x0507 stick on virtio-rng-pci and pci-testdev), the high half Status;
  - Status bit 4 (0x0010) is set exactly on the functions whose
    capability pointer (byte 0x34) is not 0;
  - header type (byte 0x0e) bit 7 is set only on function 0 of a device
    with more functions;
  - with a BAR placed, only Command bit 1 alone makes the BAR answer (the
    virtio common configuration reads back real fields; every other
    writable bit alone leaves all ones): memory decoding;
  - byte 0x3d is the interrupt pin (1 = INTA on virtio-pci), 0x3c the line.
  Type 1 (bridge) header, P2: only PG213's type 1 table said where to look.
  Observed by `c2o.test=bridge-observe` (boot case `bridge-observe`: a
  pcie-root-port with virtio-rng-pci behind it, and a second root port
  with a pcie-pci-bridge and an rng behind that):
  - header type byte 0x0e is 1 on both bridges; their dword 0x04 has the
    same writable Command bits 0x0507;
  - dword 0x18: byte 0x19 alone set to N makes the device behind the bridge
    answer on bus N (secondary); a bus deeper than that answers only when
    byte 0x1a reaches it (subordinate); byte 0x18 is writable with no
    effect seen (PG213: primary), byte 0x1b too on the PCI bridge;
  - memory window, dword 0x20: writable bits 0xfff0fff0; the device behind
    is reached only with the bridge's Command bit 1 on and its address's
    bits 31:20 between bits 15:4 (base) and bits 31:20 (limit) inclusive,
    1 MiB units; base above limit reaches nothing;
  - prefetchable window, dword 0x24, the same layout, with low nibble 1
    (read-only) on both bridges, and dwords 0x28/0x2c holding address bits
    63:32 of base and limit (the 64-bit BAR is reached only when they
    match);
  - I/O base/limit in dword 0x1c bits 7:4 and 15:12 (writable 0xf0f0, not
    used); bridge BARs at 0x10/0x14 (root port: 32-bit 4 KiB; PCI bridge:
    64-bit 256 bytes).
  Bus mastering and INTx, P3. Observed by `c2o.test=intx-observe` (boot
  case `intx-observe`: virtio-rng-pci on the first bus at slots 2 and 3,
  behind a root port, at slots 1-4 behind a PCI bridge under a root port,
  and at slot 5 behind a second such pair). Each function is driven by
  hand from the virtio 1.3 spec with one 16-byte request; GIC pending
  state is read from GICD_ISPENDR (Arm IHI 0069):
  - Command bit 2 (0x0004): with bit 2 on before DRIVER_OK the request is
    served; writing Command with bit 2 off while the device runs makes it
    drop DRIVER_OK (device status 0x0f to 0x0b) and serve nothing more:
    bus mastering. QEMU also serves a device whose bit 2 was never
    written, so it is set before DRIVER_OK on every device we drive. The
    bridges' bit 2 was only read back (off: C2O never writes it before a
    driver starts), and requests from behind one and two bridges were
    served with it off; whether QEMU needs it on a bridge was not tested.
    C2O sets it on every bridge above a driven device anyway, as the same
    writable Command bit;
  - the device's INTx (pin A on every virtio-pci function) makes one GIC
    SPI pending, level: it stays pending until the ISR byte is read
    (virtio 1.3 4.1.4.5), then goes;
  - INTx through bridges: a function on the first bus uses the
    interrupt-map entry for its own device and pin; behind a bridge the
    pin presented upstream is ((pin - 1 + device) mod 4) + 1, device being
    the function's device number on the bridge's secondary bus (slots 1-5
    behind PCI bridges gave pins B, C, D, A, B; a root port's device 0
    passes the pin unchanged), until the first bus is reached, whose
    device and that pin then pick the interrupt-map entry;
  - Command bit 10 (0x0400): on, the pending SPI goes; off, it comes back:
    INTx disable;
  - Status bit 3 (0x0008, dword 0x04 bit 19): set while the function
    asserts INTx, whatever bit 10 says; clear after the ISR read.
  MSI-X and GICv2m, P4. Known from public documents: an MSI is a memory
  write (Arm BSA E.4), a table entry is address, data and a mask bit (AMD
  PG195), a v2m frame has a register that raises the SPI written to it (Arm
  SBSA 3.1), a queue's vector is `queue_msix_vector` (virtio 1.3 4.1.4.3).
  Observed by `c2o.test=msix-observe` (boot case `msix-observe`:
  virtio-rng-pci functions with and without vectors, on a machine with
  `msi=gicv2m`, before any driver):
  - capability ID 0x11 is the one that appears with `vectors=` and is absent
    with `vectors=0`;
  - its first dword, upper half: 0x0002 with 3 vectors, 0x0004 with 5,
    0x007f with 128, 0x03ff with 1024, 0x07ff with 2048 (the last index, 11
    bits; the boot case repeats 3 and 2048, the others were run once by
    hand); the writable bits of that dword are 0xc0000000 only;
  - bit 31 alone makes a queue's message arrive in the RAM word its entry
    points at: enable;
  - with bit 30 also on, the message is held and pending bit 0 is set, and it
    arrives when bit 30 goes off. Masking one entry (vector control bit 0,
    PG195) does the same for one vector;
  - dword +4 gives the table: BAR in bits 2:0, offset in the rest (BAR1 +0 on
    virtio-rng-pci, BAR2 on vmxnet3, BAR3 on e1000e; bit 2 is inferred from
    there being six BARs: no device here has its table in BAR4 or 5); dword +8 gives the pending bits the same way (BAR1
    +0x800); entries start masked;
  - a vector number past the table reads back 0xffff; the ISR byte still gets
    set with MSI-X on;
  - GICv2m frame: writing an SPI's INTID to offset 0x040 raises that SPI, for
    80-143 (64 SPIs) and nothing else; offset 0x008 reads 0x00500040 = first
    SPI << 16 | count. Only that value was seen, so the fields' widths aren't
    known: C2O takes the whole halves and refuses anything out of range. A virtio request aimed at the frame made SPI 143
    pending.
- **virtio-net (N1, decision 034, 2026-12-23):** device id, queues, feature
  bits, the configuration's fields, the header and the receive buffer sizes
  come from the OASIS VIRTIO 1.3 specification (CSD01), section 5.1, and the
  ring flags from 2.7. One thing is QEMU's behaviour, observed: on modern
  devices without `MRG_RXBUF` it leaves the header's `num_buffers` 0, where
  5.1.6.4.1 demands 1. The Mac pack's error numbers are from the public SDK
  header `sys/errno.h`. No network stack's or driver's source was read.
- **TCP (N2a, decision 036, 2026-12-24):** written from the RFCs listed in
  the decision, read as text from rfc-editor.org. The congestion control tests
  compare against a model and against the examples in RFC 9937, not against
  another implementation. `tcpdump` reads a capture as an independent checker.
  No TCP implementation's source was read. N2b (decision 037) used nothing more;
  the Mac pack's new error numbers are from the public `sys/errno.h`.
- **Keys and the pointer's shapes (G9.4, decision 035, 2026-12-24):** what is
  printed on each key is from the USB HID Usage Tables 1.5 (usb.org), section 10,
  Keyboard/Keypad page (0x07), usages 0x1E to 0x64. Which code names which position is
  the numbering virtio-input carries (virtio 1.3, 5.8), as the console already uses it; the
  two agree on every key, which a test checks. The table's form is ours. The pointer's
  shapes (`user/winserver/cursor.c`) are our own drawings, made as numbers in that file; no
  other system's pointers or cursor themes were opened, traced or converted.
