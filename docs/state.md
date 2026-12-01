# State

**Updated:** 2026-11-30 (K1)

## Done
- Plan and research (2026-11-30): roadmap, three research briefs, clean-room
  rules, lessons from the old MacxOS code.

## Parked
- Phase 1 (parked by Lao 2026-11-30, "logo later"): Lao picked direction 1, Twin hex, from brand/logo-directions.png. Still to do: final mark (white C inside the dark overlap of the two hexagons; draw the overlap as its own path, not a multiply blend, so SVG exports match), wordmark lockup, 16 px check, exported sizes.

- Kernel brief approved by Lao (2026-11-30), with the Hub / support-pack goal (K7).
- **K1** (2026-11-30): boot to `Hello from C2O` and power-off. Image header,
  EL2 → EL1 drop, load-address check, DTB reader (bounds-checked, fuzzed),
  kprintf, C++ driver registry with a PL011 console from the DTB, PSCI
  power-off. Tests: kfmt 28 + fdt 39 host checks, boot cases el1 / el2-drop /
  one-cpu. Booted by hand under HVF on the M3 at EL1 and at EL2 (dropped to
  EL1). 10 mutation checks, all caught (two after strengthening the tests).
  See docs/modules/boot.md, decision 001.

## In progress
- Nothing.

## Next
- K2: exception vectors and fault reports, GICv3, timer, PSCI.

## Open questions
- No licence file yet: until one is added the public code is all rights
  reserved. Lao to choose.

## Repo
- Public: https://github.com/LAOUUUUU/C2O (main + dev), commits as the
  GitHub no-reply address. The build box is set in `tools/box.conf` (not
  committed). The old code lives in the private `LAOUUUUU/MacxOS`.

## Tech debt
- PL011 baud rate isn't set (needs the clock from the DTB); fine on QEMU.
- Only the boot CPU runs; others stay off until K4.
- Built with -mstrict-align until the MMU is on (K3).
