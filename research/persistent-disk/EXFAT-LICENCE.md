# exFAT licence read (disk lane D8, step 1)

**Date:** 2026-12-09. **For:** Lao. The plan says the exFAT driver is written only if this read is clean.
**Verdict: not clean.** The driver is not started. Not legal advice.

## What was read
- Microsoft's exFAT specification page, learn.microsoft.com/windows/win32/fileio/exfat-specification
  (page updated 2025-07-31; spec "exFAT Revision 1.00", seventh release dated 26 Aug 2019).
- Microsoft Learn's Terms of Use, learn.microsoft.com/legal/termsofuse (updated 2025-05-12).
- Microsoft's 2019 announcement, opensource.microsoft.com/blog/2019/08/28/exfat-linux-kernel/.
- The Open Invention Network's Linux System page and licence agreement (OIN 2.0),
  openinventionnetwork.com/linux-system/ and /license-agreement-2/.
- A web search on exFAT patent expiry (no official list found; see below).

## Findings
1. **The spec grants no rights.** Its 2019 release removed the "Microsoft Confidential" notice and
   the old Technical Documentation License Agreement, but the page states no licence and no patent
   promise. It says nothing about who may implement exFAT.
2. **The Terms of Use cover copying the documents** (informational, non-commercial or personal use,
   no modification). They don't address using the information to write an implementation, and they
   give no patent rights.
3. **The patent promise runs through OIN, and only for Linux.** Microsoft's 2019 post supports adding
   exFAT to OIN's "Linux System" definition, so that Linux's exFAT code gets OIN members' defensive
   patent commitments. The OIN licence covers only listed Linux System packages (distributed with or
   for the Linux kernel), and only between OIN signatories. C2O is a from-scratch kernel, not a
   listed package, and C2O is not an OIN member. **Nothing found covers C2O's own exFAT code.**
4. **The patents still look live.** There is no official Microsoft or USPTO list. One public
   project's notes (nifeos/nife PR 2182) list US 8,321,439 (to 2027-03-09), 9,122,695 (to 2027-05-23)
   and 10,614,032 (to 2028-01-27), among others, and say several run until early to mid 2028.
   Others guess later dates (one cites US 8,583,708). **Unverified:** each would need checking on
   USPTO or Google Patents, with term adjustments.
5. C2O's licence is PolyForm Noncommercial. Being noncommercial doesn't change a patent question.

## Options for Lao
- **A. Park D8 until the exFAT patents run out (about 2028; verify the dates first) — recommended.**
  Files move in and out through `/host` (D7, virtio-9p), which works today with QEMU on the Mac.
  UTM gets it with G-utm's virtio-pci (`virtio-9p-pci`).
- **B. A FAT32 exchange partition instead.** The Mac mounts FAT32 too, and the long-name (VFAT)
  patents are reported expired. But Microsoft's 2000 FAT spec carries a restrictive licence, so it
  needs its own licence read and other public sources. 4 GiB file limit.
- **C. Microsoft's commercial exFAT licence.** Paid and made for device makers; it doesn't fit a
  noncommercial project.
- **D. Go ahead anyway.** Not recommended: it puts a patent risk on everyone who runs C2O.

Sources: the pages above; the patent numbers are from
https://github.com/nifeos/nife/pull/2182 and https://en.wikipedia.org/wiki/ExFAT.
