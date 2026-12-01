# 012: Mach-O loading and the Darwin personality as a pack (Mac track M1)

**Date:** 2026-12-01 · **Status:** accepted (M1; the Mac track plan was approved by Lao)

Research: [research/mac-track/RESEARCH.md](../../research/mac-track/RESEARCH.md)
(recommendations 2, 3 and 10). Module page: [mac-darwin.md](../modules/mac-darwin.md).

## Decision
- **Mach-O and Darwin live in a pack's module, not the kernel.** The `mac`
  pack's module registers the `mach-o` binary format and the `darwin`
  personality through K7's registries. The kernel gains no Mach-O code:
  the module uses K8's service table (module API 2, decision 009) for
  everything: registration, `svc_native`, `svc_result`, `proc_exit`,
  `proc_kill`.
- **The parser is pure and strict.** One C file with no kernel calls,
  shared by the module and the host tests. It refuses anything it can't
  fully account for: unknown `LC_REQ_DYLD` commands, obsolete commands, a
  32-bit `LC_SEGMENT`, two platform statements, two arm64 slices, a fat
  table that lies about any slice. Unknown commands without `LC_REQ_DYLD`
  are skipped, as dyld does.
- **Static only in M1.** `LC_UNIXTHREAD` and no dyld; ordinary programs are
  refused with "needs dyld". Only `pc` is taken from the thread state.
- **16 KiB alignment** of every non-empty segment and of the arm64 slice of a fat file (what Apple's tools write), on a
  4 KiB-page kernel: a program that believes in 16 KiB pages works, and two
  segments can never share a page.
- **`__PAGEZERO` is a reservation**, not a mapping: a no-access segment
  with no file bytes becomes a `SEG_RESERVE` segment (K8), so nothing is
  ever mapped there. `maxprot` becomes the segment's `maxflags`.
- **The code signature is located, not read.** Trust in C2O comes from
  C2O's signed packs and the user, never Apple's certificates.
- **The gate is `svc #0x80`, the number in x16** (the coordinator's
  registry). The kernel's gate check stays strict even though XNU ignores
  the immediate: it is what catches a program running another ABI's code.
- **x16 decoding as XNU does it:** low 32 bits as a signed int: 0x80000000
  platform, negative Mach trap, else BSD with the number in the low 16
  bits; 0 is the indirect call. Measured on macOS 27.2 (x16 = 0x10014 and
  0x1_0000_0014 both run `getpid`), and read in xnu's `sleh.c` /
  `systemcalls.c` as a specification.
- **Results through the kernel's carry convention:** the personality
  declares `PERS_RET_CARRY` with `darwin_errno` as `map_error`, and every
  result goes through `svc_result` (carry clear, x0 = value; or carry set,
  x0 = positive Darwin errno); the call layer sets x1 = 0; all other
  registers kept. Native calls run on a scratch frame so the program's
  registers (x8 included) aren't touched. Errors are translated by one
  table; an error the table doesn't know yet becomes `EIO`, never 0.
- **Unknown BSD numbers kill** (XNU sends SIGSYS) with a status programs
  can't forge (`C2O_STATUS_BADSYS`, -130, through `proc_kill`); unknown
  Mach traps return `KERN_INVALID_ARGUMENT` as XNU's empty slots do.
- **Fixtures are committed binaries built from our own sources** with
  Apple's `ld -static` on the Mac, since no other linker writes static
  `LC_UNIXTHREAD` files; each sits next to its source and the script that
  built it.

## Why
The research brief sets the order: M1 proves the parser, the gate and the
table and the pack plumbing before `mmap` exists, so M2 only adds dyld.
Strictness costs nothing now (we write every file M1 runs) and keeps the
attack surface of a parser fed untrusted downloads small; rules can be
relaxed later with a test, never the reverse. Keeping all of it in a pack
proves K7's promise that a whole ABI can arrive as a signed download.

## Consequences
- Packs are module API 2; a kernel without the service table refuses them.
- M2 builds on K8's hooks: `exec_setup` (map our dyld with
  `exec_load_image`), `build_stack` (the Darwin start-up stack: argc at
  [sp], argv, envp, `apple[]`), `proc_set_tpidrro` (the TSD base).
