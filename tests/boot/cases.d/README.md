# tests/boot/cases.d/

Boot cases kept by a track in a file of its own, using `run_case` from
[../run.sh](../run.sh). Until `run.sh` sources these files itself (asked of
k8 in STATUS.md), each track's runner does.

## Files
| File | What |
|---|---|
| [mac.sh](mac.sh) | Mac track M1: install the `mac` pack from the shell and run Mach-O programs (`mac-hello`, `mac-errors` (+ `-el2`, `-max`), `mac-unknown`, `mac-gate`, `mac-fat`, `mac-refused`, `mac-unload-refused`). Run by `tools/mac/boot.sh` (`make test-mac-boot`). |
