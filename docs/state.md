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
  power-off. Tests: kfmt 37 + fdt 43 host checks, boot cases el1 / el2-drop /
  one-cpu / el2-max / fault-report. Review (Sonnet) fixes: full EL2 reset
  before the drop, EL1 vectors with fault reports, DTB pointer checks,
  DTB v17 only, kfmt width clamp, early UART only on QEMU virt. Booted by hand under HVF on the M3 at EL1 and at EL2 (dropped to
  EL1). 10 mutation checks, all caught (two after strengthening the tests).
  See docs/modules/boot.md, decision 001.

- **K2** (2026-11-30/12-01, on dev, not merged yet): full trap frames and fault
  reports, IRQ layer, GICv3, 100 Hz virtual timer, PL011 receive interrupts,
  PSCI_VERSION. 9 boot cases pass; boots under HVF on the M3 at EL1 and EL2
  with 30 ticks / 30 interrupts in 300 ms. See docs/modules/interrupts.md.

## In progress
- K2 wrap-up: stronger trap-frame test (flip every register) and K2
  mutation checks waiting for the build box (tailnet was down); Sonnet review.

## Next
- K3: page allocator, MMU (W^X, high half, null guard).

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
- PAuth stays off (HCR_EL2.API/APK not set); turn on with -mbranch-protection later.
- fdt_find_compatible restarts from the top each call (fine at DTB sizes).
- fdt_reg ignores `ranges` and /memreserve/: needed in K2/K3.
