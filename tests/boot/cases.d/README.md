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
| [display.sh](display.sh) | G1-G3: 30 display and input cases through `tests/boot/display/harness.py` (ramfb and virtio-gpu frames by golden hash at three sizes, EL1/EL2, legacy and modern transports, damage, hot resize, panic takeover, cursor; virtio-input event logs). Also runs alone: `sh tests/boot/cases.d/display.sh build/c2o.img` (`make test-display-boot`); `DISPLAY_ACCEL=hvf` runs it under Apple's hypervisor. Keeps its own temporary files (`run.sh` removes its log folder before sourcing `cases.d`). |
