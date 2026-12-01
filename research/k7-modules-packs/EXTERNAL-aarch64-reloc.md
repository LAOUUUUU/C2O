# External: AArch64 ELF relocations for an `ET_REL` loader
**Date:** 2026-12-01 · research agent (Haiku), written up by session `k7`

## Spec
- **AAELF64 2026Q3**, issued 3 November 2026: `aaelf64/aaelf64.rst` in
  github.com/ARM-software/abi-aa. 2026Q3 made `PREL32`/`PREL16` signed
  ranges, simplified the relative-relocation expressions and removed ILP32.
- Notation: `S` symbol address, `A` addend, `P` place, `Page(x) = x & ~0xFFF`
  (whatever the real page size), `X` the result before masking. **Range
  checks are applied to X before the bits are taken.**
- System V gABI chapter 3 (sections): `SHT_RELA` `sh_info` = index of the
  section the relocations apply to; `SHN_UNDEF`/`SHN_ABS`/`SHN_COMMON`.

## Relocations
| Name | No. | Operation | Field | Check |
|---|---|---|---|---|
| NONE | 0 | - | - | - |
| ABS64 | 257 | S+A | 64-bit word | none |
| ABS32 | 258 | S+A | 32-bit word | -2^31 <= X < 2^32 |
| ABS16 | 259 | S+A | 16-bit word | -2^15 <= X < 2^16 |
| PREL64 | 260 | S+A-P | 64-bit word | none |
| PREL32 | 261 | S+A-P | 32-bit word | -2^31 <= X < 2^31 |
| PREL16 | 262 | S+A-P | 16-bit word | -2^15 <= X < 2^15 |
| MOVW_UABS_G0 / _NC | 263 / 264 | S+A | MOVZ/MOVK imm16 = X[15:0] | 0 <= X < 2^16 / none |
| MOVW_UABS_G1 / _NC | 265 / 266 | S+A | imm16 = X[31:16] | 0 <= X < 2^32 / none |
| MOVW_UABS_G2 / _NC | 267 / 268 | S+A | imm16 = X[47:32] | 0 <= X < 2^48 / none |
| MOVW_UABS_G3 | 269 | S+A | imm16 = X[63:48] | none |
| LD_PREL_LO19 | 273 | S+A-P | LDR literal imm19 = X[20:2] | -2^20 <= X < 2^20 |
| ADR_PREL_LO21 | 274 | S+A-P | ADR immhi:immlo = X[20:0] | -2^20 <= X < 2^20 |
| ADR_PREL_PG_HI21 | 275 | Page(S+A)-Page(P) | ADRP = X[32:12] | -2^32 <= X < 2^32 |
| ADR_PREL_PG_HI21_NC | 276 | Page(S+A)-Page(P) | ADRP = X[32:12] | none |
| ADD_ABS_LO12_NC | 277 | S+A | ADD imm12 = X[11:0] | none |
| LDST8_ABS_LO12_NC | 278 | S+A | imm12 = X[11:0] | none |
| TSTBR14 | 279 | S+A-P | TBZ/TBNZ imm14 = X[15:2] | -2^15 <= X < 2^15 |
| CONDBR19 | 280 | S+A-P | B.cond/CBZ imm19 = X[20:2] | -2^20 <= X < 2^20 |
| JUMP26 | 282 | S+A-P | B imm26 = X[27:2] | -2^27 <= X < 2^27 |
| CALL26 | 283 | S+A-P | BL imm26 = X[27:2] | -2^27 <= X < 2^27 |
| LDST16/32/64_ABS_LO12_NC | 284/285/286 | S+A | imm12 = X[11:1] / [11:2] / [11:3] | none |
| LDST128_ABS_LO12_NC | 299 | S+A | imm12 = X[11:4] | none |

GOT, TLS, PAuth and dynamic relocations are not needed for `-fno-pic`
modules: the loader refuses them.

## What clang emits for `-mcmodel=small -fno-pic`
- Calls `bl`/tail calls `b`: CALL26/JUMP26. Data addresses: ADRP +
  ADD_ABS_LO12_NC, or ADRP + LDSTn_ABS_LO12_NC. Jump tables: ADRP/ADD to
  `.rodata`, entries either ABS64 or compressed byte offsets (no reloc).
  Function pointers in `.data`: ABS64. (LLVM tests `test/MC/AArch64/
  jump-table.s`, `test/CodeGen/AArch64/jump-table.ll`.)
- `-mcmodel=large` uses a MOVZ/MOVK chain (G0_NC, G1_NC, G2_NC, G3).
- Relocations often name section symbols (`STT_SECTION`, value 0).
- To be checked on our own output with `llvm-readelf -r`: we build test
  modules on the box and compare against `ld.lld`.

## Range and placement
- CALL26/JUMP26 reach +/-128 MiB. The spec lets a *linker* use a veneer
  when the target is a function, in another section, or undefined, and
  otherwise "shall diagnose an error". Nothing binds a loader; a veneer for
  undefined (kernel) targets matches the spec's own allowance.
  x16/x17 are the AAPCS64 intra-procedure-call scratch registers. With BTI
  on, an indirect branch needs a BTI landing pad (later, with PAuth/BTI).
- ADRP reaches +/-4 GiB of page difference: modules must sit within that of
  any kernel symbol they reach by ADRP. ADR reaches only +/-1 MiB.

## Flags for module objects
`-fno-common` (clang's default; still refuse `SHN_COMMON`),
`-fno-asynchronous-unwind-tables -fno-unwind-tables` (no `.eh_frame`; to be
checked with `llvm-readelf -S`), `-fno-pic -mcmodel=small`,
`-fno-stack-protector`. Process only RELA sections whose target is
`SHF_ALLOC`; skip `.debug_*`.

## Sources
- https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst (2026Q3, 2026-11-03)
- https://github.com/ARM-software/abi-aa/releases
- https://gabi.xinuos.com/elf/03-sheader.html (gABI ch. 3)
- https://llvm.googlesource.com/llvm/+/refs/heads/master/test/MC/AArch64/jump-table.s
- https://llvm.googlesource.com/llvm/+/refs/heads/master/test/CodeGen/AArch64/jump-table.ll
- https://clang.llvm.org/docs/ClangCommandLineReference.html (`-fno-common` default)
