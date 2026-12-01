# External research: AArch64 and Windows ARM64 questions for K8 personality services
**Date:** 2026-12-01

**Source caveat:** developer.arm.com and support.arm.com DDI0601/DDI0487 pages returned only a title to WebFetch (JavaScript-rendered), so the Arm register facts below come from a third-party mirror of Arm's sysreg XML (kib.kiev.ua, release folder 2026-03, mirrored 2026-09). Treat them as Arm-derived, not as Arm-hosted. The Arm ARM PDF could not be read. Microsoft Learn pages were read directly.

---

## 1. SPSR_EL1 bit layout and dangerous fields
- N=bit 31, Z=bit 30, C=bit 29, V=bit 28. Other AArch64 fields: TCO 25, DIT 24, UAO 23, PAN 22, SS 21, IL 20, ALLINT 13, SSBS 12, BTYPE [11:10], D 9, A 8, I 7, F 6, M[4] 4, M[3:0] [3:0]. (There is no single "DAIF" field; D/A/I/F are separate bits.)
- M[3:0] = 0b0000 is EL0t. Other reserved or unimplemented-EL values are an illegal return. An exception return from EL1 makes SPSR_EL1 UNKNOWN.
- Source: https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-spsr_el1.html (Arm sysreg XML, 2026-03 release, mirror)
- Analysis, not from the source: if user-influenced, the dangerous ones are M[3:0] (wrong EL or SP selection, illegal return), PAN and UAO (clearing PAN lets EL1 touch user memory), and BTYPE/TCO/SSBS/DIT (less severe). Set M, PAN, UAO, DAIF from the kernel, never copy them from user state.
- **Confidence:** High for bit positions (mirror of Arm XML). Medium for the "dangerous" ranking (my analysis).

## 2. TLBI VAE1IS / VALE1IS operand; break-before-make
- Xt for TLBI VAE1IS: ASID [63:48] (16 bits; if only 8 ASID bits are used, software writes the upper 8 as 0). TTL [47:44] (only with FEAT_TTL, else RES0). VA[55:12] in [43:0]. Bits [11:0] of the operand are not VA bits. The scope is all PEs in the same Inner Shareable domain. Global entries match on VA regardless of ASID.
- Source: https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-tlbi-vae1is.html (mirror, 2026-03 release)
- **VALE1IS:** I did not open its page. Its operand layout is assumed to match VAE1IS (last-level variant). Unverified.
- **Permission-only change (AP, UXN/PXN) on a valid page:** Not settled. I could not get the Arm ARM break-before-make text. A Linux patch thread (lkml.iu.edu, 2024-12-11) says the BBM rules have levels 0-2 and does not discuss permission-only changes. A forum thread (community.arm.com, 11527 "AArch64 TLB maintenance requirements") quotes D4.10.1 for block-size changes and does not mention permission-only changes. Practical reading: no BBM is needed for AP/XN-only changes, but a TLBI is still needed so that revoking access takes effect. Do the TLBI by VA+ASID for the changed page.
- **Output address change:** BBM is required. Quoted Armv8-A text: (1) replace the old entry with an invalid one and DSB; (2) broadcast TLBI and DSB; (3) write the new entry and DSB. Source (secondhand quote): https://arxiv.org/pdf/2203.00642 (arXiv 2203.00642, "Relaxed virtual memory in Armv8-A", 2022). The forum thread above also treats output/block change as BBM.
- **Confidence:** High for the operand layout. Low for the permission-only rule (no primary text read). Medium-high for output-address BBM (secondhand quote of the ARM).

## 3. Cache maintenance after writing code through a kernel alias
- Recommended sequence for one line at x0: dc cvau, x0; dsb ish; ic ivau, x0; dsb ish; isb. The Arm blog says ic ivau invalidates to the Point of Unification (PoU).
- Source: https://developer.arm.com/community/arm-community-blogs/b/architectures-and-processors-blog/posts/caches-self-modifying-code-implementing-clear-cache (Jacob Bramley, 2025-01-20; cites Arm ARM B2.7.4.2)
- CTR_EL0.IDC = bit 28. IDC=1: DC CVAU to PoU is not required for instruction-to-data coherence. CTR_EL0.DIC = bit 29. DIC=1: IC maintenance is not required after overwriting instructions. A DSB is still needed when IDC=1.
- Source: https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-ctr_el0.html (mirror). The Arm page does not mention DC CVAU, IC IVAU or DSB by name.
- Real implementation: Linux arm64 cache.S (caches_clean_inval_pou_macro): with IDC, it skips the dc cvau and runs only dsb ishst; with DIC, it skips ic ivau and runs only isb. Source: https://github.com/torvalds/linux/blob/master/arch/arm64/mm/cache.S (read 2026-12-01; no commit date in view).
- Real implementation: Fuchsia Zircon cache.cc (GlobalCacheConsistencyContext::SyncRange). It does dc cvau per line if !IDC, always dsb ish, then ic ivau per line + dsb ish + isb if !DIC and no aliasing, and only isb (or dsb+isb) when DIC. It states: "if there is possible aliasing then we cannot rely on invalidation by virtual address and must resort to invalidating the entirety of the instruction cache." Source: https://fuchsia.googlesource.com/fuchsia/+/HEAD/zircon/kernel/lib/arch/arm64/cache.cc (no date in view).
- Aliasing: Linux cache.h says "Whilst the D-side always behaves as PIPT on AArch64, aliasing is permitted in the I-cache" and gates icache_is_aliasing(). Source: https://github.com/torvalds/linux/blob/master/arch/arm64/include/asm/cache.h (read 2026-12-01). Linux flush.c, for aliased mappings, does dcache_clean_pou then icache_inval_all_pou (whole I-cache), not per-VA. Source: https://github.com/torvalds/linux/blob/master/arch/arm64/mm/flush.c.
- **Is IC IVAU by the kernel alias valid for execution at another VA?** Not confirmed by a primary source. Fuchsia and Linux both avoid relying on VA invalidation when I-cache aliasing is possible and invalidate the whole I-cache. So for a user page executed at a different VA, do not rely on ic ivau by alias VA. Use the whole-I-cache invalidate (IC IALLU / IALLUIS) on a VIPT-with-aliasing I-cache. Confirm the exact IC op names in the Arm ARM before use (unverified here).
- Sequence summary (C2O-relevant): kernel writes via alias; dc cvau by alias (skip if IDC); dsb ish; ic ivau by alias if !DIC and not aliasing, else whole-I-cache invalidate; dsb ish; isb. This is what the Linux and Fuchsia code does, and it is the Arm blog sequence.
- **Confidence:** High for the blog sequence and IDC/DIC bits. Medium for the Linux/Fuchsia structure (read, undated). Low for the claim that per-VA IC IVAU fails for a different VA (not settled by Arm text).

## 4. TPIDRRO_EL0 access
- EL0 read: permitted (pseudocode X[t] = TPIDRRO_EL0). EL0 write: UNDEFINED. EL1, EL2, EL3: read and write permitted. HFGRTR_EL2 / HFGWTR_EL2 can trap EL1 accesses to EL2.
- Source: https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-tpidrro_el0.html (mirror; access rules are in MRS/MSR pseudocode, not prose)
- **Confirmed:** EL0 readable, EL1+ writable. Confidence: High (mirror, pseudocode).

## 5. Windows VirtualAlloc granularity and page size
- Current Learn (SYSTEM_INFO, updated 2024-02-22): dwPageSize is "the page size and the granularity of page protection and commitment". dwAllocationGranularity is "the granularity for the starting address at which virtual memory can be allocated". No numeric value given. Read the value at runtime with GetSystemInfo.
- Source: https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-system_info
- Current Learn (VirtualAlloc, updated 2025-07-01): lpAddress for a reservation is rounded down to the allocation granularity. Use GetSystemInfo for page size and granularity.
- Source: https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc
- Archived SYSTEM_INFO (ms.date 2015-11-18, not current): "This value was hard coded as 64 KB in the past, but other hardware architectures may require different values." Source: https://learn.microsoft.com/en-us/previous-versions/aa911521(v=msdn.10)
- The current Learn pages do not state 64 KB or 4 KB for ARM64. 64 KB is the historical value. The 4 KB ARM64 page size is not stated in any page I read. Unverified.
- **Confidence:** High that the current docs give no fixed value (use GetSystemInfo). Low for any specific number on ARM64 (not verified).

## 6. Windows ARM64 ABI: TPIDR_EL0 and TPIDRRO_EL0
- Microsoft Learn "Overview of ARM64 ABI conventions" (ms.date 2025-04-08, updated 2025-11-05), System registers table: TPIDR_EL0 = "Reserved." TPIDRRO_EL0 = "Contains CPU number for current processor." TPIDR_EL1 = "Points to KPCR structure for current processor."
- Integer register x18: "Reserved platform register: in kernel mode, points to KPCR for the current processor; In user mode, points to TEB."
- Source: https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions
- Gotcha: the page does not say which system register holds the TEB in user mode. The TEB is reached through x18. Do not assume TPIDR_EL0 holds the TEB on Windows ARM64 (the page marks it Reserved). Arm's architecture says TPIDRRO_EL0 is EL1-written and EL0-readable, which fits the Microsoft CPU-number use.
- **Confidence:** High for what the page says. Medium that it is complete (it is a summary table).

---

## Unverified
- Arm ARM exact text for permission-only BBM rules and the VIPT-alias IC IVAU rule (could not access the PDF or the Arm pages).
- VALE1IS operand layout (not opened).
- Exact IC IALLUIS / IC IALLU semantics (not opened).
- 4 KB page size on Windows ARM64 (not stated in the Learn pages read).
- Date of the Linux cache.S and flush.c snapshots and of the Fuchsia cache.cc snapshot (none shown).

## Sources
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-spsr_el1.html: Arm sysreg XML mirror, 2026-03 release (Q1)
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-tlbi-vae1is.html: Arm sysreg XML mirror (Q2)
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-ic-ivau.html: Arm sysreg XML mirror, IC IVAU PoU and EL0 trap (Q3)
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-ctr_el0.html: Arm sysreg XML mirror, IDC bit 28 / DIC bit 29 (Q3)
- https://kib.kiev.ua/x86docs/ARM/XML/2026-09/SysReg_xml_A_profile_2026-03_96-2026-03_rel/xhtml/AArch64-tpidrro_el0.html: Arm sysreg XML mirror (Q4)
- https://developer.arm.com/community/arm-community-blogs/b/architectures-and-processors-blog/posts/caches-self-modifying-code-implementing-clear-cache: Arm blog, 2025-01-20 (Q3)
- https://arxiv.org/pdf/2203.00642: arXiv 2022, quotes Armv8-A BBM sequence (Q2, secondhand)
- https://community.arm.com/support-forums/f/architectures-and-processors-forum/11527/aarch64-tlb-maintenance-requirements: Arm community forum, undated (Q2, secondary)
- https://lkml.iu.edu/hypermail/linux/kernel/2412.1/05316.html: Linux patch, 2024-12-11 (Q2, BBM levels)
- https://github.com/torvalds/linux/blob/master/arch/arm64/mm/cache.S: Linux source, read 2026-12-01 (Q3)
- https://github.com/torvalds/linux/blob/master/arch/arm64/mm/flush.c: Linux source, read 2026-12-01 (Q3)
- https://github.com/torvalds/linux/blob/master/arch/arm64/include/asm/cache.h: Linux source, read 2026-12-01 (Q3)
- https://fuchsia.googlesource.com/fuchsia/+/HEAD/zircon/kernel/lib/arch/arm64/cache.cc: Fuchsia source, undated (Q3)
- https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-system_info: Microsoft Learn, updated 2024-02-22 (Q5)
- https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc: Microsoft Learn, updated 2025-07-01 (Q5)
- https://learn.microsoft.com/en-us/previous-versions/aa911521(v=msdn.10): archived, 2015-11-18 (Q5, 64 KB historical)
- https://learn.microsoft.com/en-us/cpp/build/arm64-windows-abi-conventions: Microsoft Learn, updated 2025-11-05 (Q6)
