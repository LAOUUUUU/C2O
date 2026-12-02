# Boot cases from other lanes

`tests/boot/run.sh` sources every `*.sh` here after its own cases (K8). A
track (Mac, Windows, drivers) keeps its cases in one file of its own, e.g.
`mac.sh` or `win.sh`, and never edits `run.sh`. Each file uses the
runner's `run_case NAME MACHINE CPUS "expected line"...` and sets `APPEND`,
`CPU`, `MEM`, `INPUT` and `EXPECT_FAULT` as `run.sh` does; put them back to
their defaults at the end (`APPEND=""`, `CPU=cortex-a76`, `MEM=512M`,
`INPUT="$EXIT"`, `EXPECT_FAULT=0`).

## Files
| File | What |
|---|---|
| [mac.sh](mac.sh) | Mac track M1: install the `mac` pack from the shell and run Mach-O programs (`mac-hello`, `mac-errors` (+ `-el2`, `-max`), `mac-faults`, `mac-unknown`, `mac-gate`, `mac-fat`, `mac-refused`, `mac-unload-refused`). Also run alone, under TCG or HVF, by `tools/mac/boot.sh`. |
| [win.sh](win.sh) | Windows track (W1): `win-base`, `win-run`, `win-calls`, `win-run-1cpu`, `win-gate`, `win-bad`; (W2) `win-dll`, `win-dll-1cpu`, `win-dyn`, `win-dll-bad` (DLLs at start and at run time, `DllMain` order checked line by line, memory calls, refusals); the signed Windows Support pack installed with `hub`, our ARM64 `.exe` programs run from the shell, every case ending with the page count of a plain install-and-remove. Needs a dev-key build (the pack and programs are in the initfs). See docs/modules/nt.md. |
