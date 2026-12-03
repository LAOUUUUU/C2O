# Hardening: PAN, pointer authentication, `ranges`

Three tech-debt items from K1-K5, done together (2026-12-01). Design and
reasons: [decision 008](../decisions/008-pan-pauth-ranges.md); research:
[research/hardening](../../research/hardening/RESEARCH.md).

## PAN (`start.S` `cpu_harden`)
- On each CPU, after its MMU is on and before any C runs there:
  `SCTLR_EL1.SPAN` cleared (every exception to EL1 sets `PSTATE.PAN`) and
  `PSTATE.PAN = 1` (written as `S3_0_C4_C2_3`). Only when
  `ID_AA64MMFR1_EL1.PAN` is non-zero: on Armv8.0 bit 23 is RES1 and stays.
- The kernel never clears PAN. User memory is reached only through
  `uaccess.c` (page-table walk, then the linear map), which PAN doesn't
  affect. A direct load or store faults; `trap.c` adds "the kernel touched
  user memory directly (PAN)" to the report.
- `harden_report` (from `kmain`) panics if the CPU has PAN but
  `PSTATE.PAN` is clear, and prints `c2o: harden: pan on (level N)`.

## Pointer authentication (`harden.c`, `start.S`, `vectors.S`)
- Everything in the kernel (C, C++ drivers, K7 modules) is built with
  `-mbranch-protection=pac-ret`: `PACIASP` signs the return address with
  the APIA key and SP, `AUTIASP` checks it before `RET`. Both are hints,
  NOPs on CPUs without PAuth (cortex-a76), so the image runs everywhere.
- **Keys.** `pauth_make_keys(dtb)` runs on the boot CPU from `start.S`
  before `kmain` (MMU on with the boot tables): SHA-512 over a domain
  string, CNTVCT/CNTPCT, MIDR/MPIDR, up to 8 `RNDR` values (when
  `ID_AA64ISAR0_EL1.RNDR` says so) and `/chosen/rng-seed` and
  `kaslr-seed` from the DTB; then the counter again. Bytes 0-15 are the
  kernel key, 16-31 EL0's. They go into `pauth_state` (`start.S`,
  `.rodata`: written before `vm_init`, read-only after). The digest is
  wiped.
- **Per CPU.** `cpu_harden` loads the kernel key into
  `APIAKeyLo/Hi_EL1` and sets `SCTLR_EL1.EnIA`: on the boot CPU right
  after `pauth_make_keys`, on the others in `secondary_high` before
  `secondary_main`. The key is the same everywhere and never changes, so
  `cpu_switch` and migration need nothing: a thread's signed return
  addresses check out on any CPU. (Code before that point is either
  assembly or `pauth_make_keys`, whose PACIASP/AUTIASP are NOPs while
  EnIA is clear, consistently.)
- **EL0.** EnIA covers EL0 too. The vectors load the kernel key (and
  `ISB`) on every entry from EL0 before `trap_entry`; `trap_return` loads
  the EL0 key before an `eret` to EL0 (SPSR M = EL0t). Programs aren't
  built with pac-ret; one that uses PAC instructions signs with EL0's key,
  never the kernel's.
- **EL2 drop.** `drop_to_el1` sets `HCR_EL2.APK` and `.API` when
  `ID_AA64ISAR1_EL1.APA/API` or `ID_AA64ISAR2_EL1.APA3` is non-zero;
  otherwise key writes and PAC instructions would trap to EL2.
- **Assumptions.** Every CPU has the boot CPU's features (a secondary
  without PAuth would fault on the key write: heterogeneous systems are
  not supported). Entered at EL1 directly, the firmware or hypervisor must
  have set `SCR_EL3.APK/API` (or the EL2 equivalent); QEMU and HVF do.
- **K8 (exec hooks, services).** Checked at the merge with dev c30d2f7:
  `syscall_entry` restores every SPSR bit but NZCV after a dispatch, so
  no personality can turn an EL0 return into an EL1 one (and EL0 frames
  always get EL0's key); exec builders and `exec_push` reach user memory
  through `uvm.c`'s linear-map copy (PAN-safe); personality hooks and
  `thread_start` run module code built with `MODFLAGS` (pac-ret, the
  kernel key). The K8 boot cases (`k8-all` at `-cpu max` included) pass
  with PAN and PAuth on.
- **x18 check.** Untouched: the vectors' stack check uses x18 only, and
  pac-ret uses x30 and SP.
- **Reports.** EC 0x1C (FPAC) is "pointer authentication failure"; an
  EL1 instruction abort at a non-canonical address (no FPAC: the failed
  `AUTIASP` poisoned the pointer and the `RET` jumped to it) gets the same
  explanation, "seen at the jump (no FPAC)".
- Boot line: `c2o: harden: pauth on (level N[, fpac]), keys from the
  random generator; EL0 has its own key` ("before it was seeded (weak)"
  when no source gave 256 bits that early), or "no pointer authentication
  on this cpu". K10: the keys come from the random generator's early stage
  (`random_early`: the DTB seed, RNDR, the counters, timer jitter when the
  others gave less than 256 bits); `c2o: random: ...` says which sources
  ([vfs-time-random.md](vfs-time-random.md), decision 024).

## `fdt_reg` and `ranges` (`kernel/core/fdt.c`)
- `fdt_reg` reads `reg` with the parent bus's cells, then walks up: each
  bus that isn't the root translates through its `ranges` (child address
  in its own `#address-cells`, parent address in its parent's, length in
  its own `#size-cells`). Missing `ranges` = no CPU address (-1); empty =
  identity; the whole region must fit in one window; overflow refused; at
  most 2 address cells and 2 size cells per level, 32 levels.
- `fdt_reg_raw` is the untranslated value (`fdt_cpu_ids`: `/cpus` has no
  `ranges`, its `reg` values are MPIDRs).

## Files
| File | What |
|---|---|
| `kernel/arch/arm64/start.S` | `HCR_EL2.APK/API` at the drop, `cpu_harden`, the calls before `kmain` / `secondary_main`, `pauth_state` |
| `kernel/arch/arm64/vectors.S` | `pauth_key` macro: kernel key on entry from EL0, EL0 key on return |
| `kernel/core/harden.c`, `kernel/include/harden.h` | feature levels, key derivation, `pac_sign`, the boot report |
| `kernel/core/trap.c` | report lines for PAuth and PAN faults (only when the feature is on); calls `ktest_el0_entry` while a test sets `ktest_el0_mode` |
| `kernel/core/ktest_harden.c` | boot tests below |
| `user/pacuser.c` | signs a pointer at EL0 twice and hands both to the test |
| `kernel/core/fdt.c` | `fdt_reg` (translated), `fdt_reg_raw` |

## What each machine has
| Machine | PAN | PAuth | Key sources |
|---|---|---|---|
| QEMU TCG `cortex-a76` | 1 | none (pac-ret runs as NOPs) | - |
| QEMU TCG `neoverse-v1` | 2 | 3 (PAuth2, no FPAC) | rndr, dtb-seed, counter |
| QEMU TCG `-cpu max`, `neoverse-n2` | 3 / 2 | 5 (FPACCOMBINE) | rndr, dtb-seed, counter |
| HVF on the M3 (`-cpu host`) | 3 | 4 (FPAC) | dtb-seed, counter (no RNDR) |

QEMU 11.1's `-cpu max` uses its fast IMPDEF PAuth algorithm by default,
so the `-cpu max` cases cost no noticeable time.

## Tests
- Host (`tests/host/test_fdt.c`): a hand-built tree with a soc bus,
  nested buses, empty `ranges`, no `ranges`, two windows and the gap
  between, a region running past a window, a damaged `ranges` length,
  64-bit child addresses, an address below a window, a parent address
  that wraps, 3-cell (PCI) addresses refused, a node under `/`, raw CPU ids
  under `/cpus`, empty regions at a window's start and end, a region
  filling a window exactly; plus 20,000 randomly damaged copies under
  ASan/UBSan.
- Boot ([tests/boot/cases.d/harden.sh](../../tests/boot/cases.d/harden.sh),
  sourced by `run.sh` after its own cases):
  - `pan` (cortex-a76, 4 CPUs): PAN set on every CPU (pinned threads);
    a hook on the first entry from a user program's process reads its code
    with `copy_from_user`, then loads it directly: must fault with the PAN
    line.
  - `pauth-ret` (`-cpu max`), `pauth-ret-el2` (from EL2), `pauth-ret-nofpac`
    (`neoverse-v1`: PAuth2 without FPAC): a function overwrites its own
    saved return address with another function's address; its `AUTIASP`
    must stop it with the report line.
  - `pauth-ret-none` (cortex-a76): the same forged return goes through,
    and the test says there is no PAuth.
  - `pauth-cpus`, `pauth-cpus-el2` (`-cpu max`, 4 CPUs): every CPU has EnIA
    and signs a fixed pointer to the same value; `/bin/pacuser` signs the
    same pointer at EL0 before and after a system call (same value, not
    the pointer itself, not the kernel's), and the kernel signs the same
    pointer inside that trap from EL0 and must get its own key's value;
    then `preempt` and `user-all` run with the keys on (threads moving
    between CPUs, every user test), and the case checks their lines.
  - A signature has 15 PAC bits here (48-bit VAs, no TBI), so a forged
    pointer passes or two keys collide with odds of about 1 in 32,768 per
    check: a one-off failure of these cases may be that, not a bug.
  - The existing `-cpu max` cases (`el2-max`, `user-all-max`,
    `fs-all-max`, `pack-all-max`) also run with the keys on.
- Mutation checks (`tests/boot/harden_mutate.py`, scratch copy only): 27
  mutants (SPAN, PAN, EnIA, key loads, secondaries, HCR bits, each key
  swap, the ISB, equal keys, no pac-ret, the report hints, every rule of
  the `ranges` walk); 25 caught. Survivors: the `ISB` after the key load
  (TCG can't show a stale key) and the in-trap key check (a backstop: with
  the swap removed the case fails on it).
- HVF on the M3 (by hand, `tools/run-mac.sh --hvf`), 12 boots, all as
  expected: `pauth-cpus` + `preempt` + `user-all` at EL1 with 4 CPUs (x3),
  EL2 with 4 CPUs, 8 CPUs with 4 GiB at EL1 and at EL2, 1 CPU; `fs-all` +
  `pack-all`; `pack-stress` from EL2; `pan` (PAN fault, FAR = the user
  address); `pauth-ret` at EL1 and from EL2 (EC 0x1C).
