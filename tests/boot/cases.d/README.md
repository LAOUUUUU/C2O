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
| [win.sh](win.sh) | Windows track (W1): `win-base`, `win-run`, `win-calls`, `win-run-1cpu`, `win-gate`, `win-bad`; the signed Windows Support pack installed with `hub`, our ARM64 `.exe` programs run from the shell, every case ending with the page count of a plain install-and-remove. Needs a dev-key build (the pack and programs are in the initfs). See docs/modules/nt.md. |
