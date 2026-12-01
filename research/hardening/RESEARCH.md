# Kernel hardening: PAN, PAuth, `fdt_reg` and `ranges`

Short brief for three tech-debt items (scope approved by the coordinator,
2026-12-01). Lookups were done with a research agent; anything it could not
confirm from a source was checked by booting (marked **tested**).

Sources: Arm Architecture Reference Manual for A-profile (DDI 0487),
register pages for SCTLR_EL1, HCR_EL2, ID_AA64ISAR1_EL1, ID_AA64ISAR2_EL1,
ID_AA64MMFR1_EL1, APIAKeyLo_EL1 (developer.arm.com, "AArch64 System
Registers", DDI 0601); Devicetree Specification v0.4 section 2.3.8
(devicetree.org); QEMU "Arm CPU features" (qemu.org/docs/master/system/arm/cpu-features.html)
and `target/arm/cpu64.c`; QEMU commit "target/arm: Support PAuth extension
for hvf" (2022); GCC/clang `-mbranch-protection` docs.

Clean-room note: during the lookups the research agent also fetched Linux's
`arch/arm64/include/asm/asm_pointer_auth.h` and reported the names of its
key-install macros. Linux is on the "not allowed" list of
[CLEANROOM.md](../../docs/CLEANROOM.md); nothing from it was used, and the
design below follows from the Arm ARM alone (EnIA covers EL0 and EL1, so
EL0 must not run with the kernel's key). Flagged here so the coordinator
can judge it.

## PAN (FEAT_PAN, Armv8.1)

- Present when `ID_AA64MMFR1_EL1.PAN` (bits 23:20) is non-zero: 1 PAN, 2
  PAN2 (adds `AT S1E1RP/WP`), 3 PAN3 (adds `SCTLR_EL1.EPAN`).
- `PSTATE.PAN = 1`: EL1 loads and stores to pages EL0 can access fault with
  a permission fault. Instruction fetches are not affected (PXN does that),
  and `LDTR`/`STTR` are not checked (we don't use them).
- `SCTLR_EL1.SPAN` (bit 23): **0** = every exception taken to EL1 sets
  `PSTATE.PAN`; 1 = PAN is left as it was. So "PAN on" means SPAN *clear*.
  Without FEAT_PAN the bit is RES1 (our old SCTLR constant `0x30d00800` had
  it set). With SPAN = 1 an entry from EL0 would keep EL0's PAN value (0,
  from the SPSR we build for EL0) and run the whole syscall with PAN off.
- `ERET` restores `PSTATE.PAN` from `SPSR_EL1` bit 22, so returns to EL1
  keep it set (the saved SPSR has it), returns to EL0 don't matter (PAN
  only acts at EL1/EL2). **Tested**: kernel-mode SPSRs in fault reports read
  `0x400345` (bit 22 set).
- Set it as `msr S3_0_C4_C2_3, x` (the PAN register, bit 22) so the
  assembler needs no `-march` change.

## PAuth (FEAT_PAuth, Armv8.3)

- Present when `ID_AA64ISAR1_EL1.APA` (7:4), `.API` (11:8) or
  `ID_AA64ISAR2_EL1.APA3` (15:12) is non-zero: 1 PAuth, 2 EPAC, 3 PAuth2,
  4 FPAC, 5 FPACCOMBINE. `ID_AA64ISAR2_EL1` is in the ID space that reads as
  zero where it isn't implemented.
- `-mbranch-protection=pac-ret` emits `PACIASP` / `AUTIASP` (HINT #25 /
  #29) in non-leaf functions (`+leaf` adds leaf functions). Hint-space
  instructions are NOPs without PAuth, so one kernel image runs on every
  CPU. **Tested**: 286 signed functions; the image boots on cortex-a76.
- `SCTLR_EL1.EnIA` (bit 31) enables the APIA key for the **whole EL1&0
  regime**: there is no EL1-only switch. A kernel key left installed while
  EL0 runs would let any program compute kernel PACs with `PACIA`. So
  there are two keys: the kernel's is loaded on every entry
  from EL0, an EL0 key before every return to EL0. Writing the key needs an
  `ISB` before the next PAC instruction on entry; `ERET` synchronises on
  the way out.
- `HCR_EL2.APK` (bit 40) = 0 traps EL1 key-register access to EL2;
  `HCR_EL2.API` (bit 41) = 0 traps PAC instructions. Both must be 1 at the
  EL2 drop (RES0 without PAuth, so set them only when it exists). Whether
  a `PACIASP` with EnIA = 0 would still trap when API = 0 (the order of the
  checks in the pseudocode) was not confirmed and doesn't matter here: the
  drop sets both bits before any PAC instruction runs. **Tested**: boots
  at EL2 with `-cpu max`; a mutant without the bits hangs there.
- Key registers: `APIAKeyLo_EL1` = `S3_0_C2_C1_0`, `APIAKeyHi_EL1` =
  `S3_0_C2_C1_1`.
- A failed `AUTIASP`: with FPAC it raises an exception at once (EC 0x1C);
  without, it leaves an error code in the pointer's top bits and the `RET`
  faults with an instruction abort on a non-canonical address. **Tested**:
  both, `-cpu max`/`neoverse-n2` (FPACCOMBINE) and `neoverse-v1` (PAuth2,
  no FPAC).
- Keys must not change while a signed return address is live, so the
  kernel key is set once per CPU, before the first C function that will
  return on that CPU (the boot CPU: before `kmain`; others: before
  `secondary_main`), and is the same on every CPU: threads move between
  CPUs and authenticate there.

## Entropy for the keys

No CSPRNG until K10. What exists: `RNDR` (FEAT_RNG, `ID_AA64ISAR0_EL1`
bits 63:60; QEMU `-cpu max` has it, backed by the host), the DTB's
`/chosen/rng-seed` and `/chosen/kaslr-seed` (QEMU virt fills them from the
host unless `dtb-randomness=off`), and the counters. We hash all of them
with SHA-512 (K7's own) and take the APIA key for the kernel and EL0 from
the digest. With only the counter the keys are guessable: recorded as tech
debt, and the boot line says "weak".

## QEMU and HVF

- QEMU 11.1 TCG `-cpu max`: PAN 3, PAuth with FPACCOMBINE (level 5), RNDR.
  The default PAuth algorithm is QEMU's fast IMPDEF one since QEMU 10.0
  (QARMA5/QARMA3 are selectable and slow). `cortex-a76` (v8.2) has PAN but
  no PAuth; `neoverse-v1` has PAuth2 without FPAC. **Tested.**
- HVF: QEMU passes PAuth through to hvf guests since 2022 (`-cpu host`).
  The M3 reports FEAT_PAuth, PAuth2, FPAC (no FPACCOMBINE) and BTI.
  **Tested** (QEMU 11.1, `-accel hvf -cpu host` on the M3): the guest sees
  PAN level 3 and PAuth level 4 (FPAC), no RNDR; keys and checks work at
  EL1 and from EL2. Details in [docs/modules/hardening.md](../../docs/modules/hardening.md).

## BTI

`-mbranch-protection=pac-ret+bti` alone does nothing in the kernel: BTI is
enforced per page by the stage-1 GP bit, which `kernel/mm/vm.c` (another
lane) would have to set on kernel text, `SCTLR_EL1.BT1` must be on, every
assembly target of an indirect branch needs a landing pad (`high_entry`
via `br`, `vm_switch_ttbr1` via a function pointer, the module veneers of
K7) and the module loader would have to map module text with GP. Not cheap
and not clean inside this lane: left for later (tech debt).

## `fdt_reg` and `ranges` (Devicetree spec 2.3.8)

- `ranges` on a bus node: entries of (child address in the bus's
  `#address-cells`, parent address in the parent's `#address-cells`,
  length in the bus's `#size-cells`). Empty = identity. **Absent = no
  mapping** to the parent address space.
- Translation walks up from the node's bus to the root, translating once
  per bus. A region must fit inside one window.
- `/cpus` has no `ranges` (its `reg` values are MPIDRs, not addresses), so
  CPU ids are read untranslated (`fdt_reg_raw`). `/reserved-memory` must
  have an empty `ranges` (spec 3.5), so its children translate as identity.
- PCI-style 3-cell addresses are not translated (refused).
