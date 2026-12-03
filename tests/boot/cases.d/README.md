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
| [k11b.sh](k11b.sh) | K11b: `k11b-deadlines` (+ `-1cpu`, `-8cpu`, `-el2`): sleeps between ticks (`kernel/core/ktest_k11b.c`). On several CPUs the old kernel could pass by luck (staggered ticks), so `-1cpu` is the real check. `k11b-timers-{1,4,8}cpu`: timer descriptors (`user/timertest.c`). `k11b-wait-{1,4,8}cpu`: `wait_many` (`user/waittest.c`). `k11b-channels-{1,4,8}cpu`: channels (`user/chantest.c`). `k11b-urgent-{1,4,8}cpu`: the urgent class (incl. two urgent threads woken at once). `k11b-devices-{1,4}cpu`: `wait_many` on the console and an owned virtio keyboard (g5.sh's harness). With `K11B_HVF=1` on a Mac: `k11b-strict-{deadlines,timers,urgent}-{1,4,8}cpu`, the timing limits under Apple's hypervisor. |
| [k11a.sh](k11a.sh) | K11a: `k11a-shm` (+ `-1cpu`), `k11a-stress` (+ `-1cpu`, `-8cpu`), `k11a-all-el2` (shared-memory objects; see `kernel/core/ktest_k11a.c`). |
| [display.sh](display.sh) | G1-G4: 39 display, input and console cases through `tests/boot/display/harness.py` (ramfb and virtio-gpu frames by golden hash at three sizes, EL1/EL2, legacy and modern transports, damage, hot resize, panic takeover, cursor; virtio-input event logs; G4: the console screen equal to a replay of the serial output, every printable key, a resize, panic screens whose QR code decodes). Also runs alone: `sh tests/boot/cases.d/display.sh build/c2o.img` (`make test-display-boot`); `DISPLAY_ACCEL=hvf` runs it under Apple's hypervisor. Keeps its own temporary files (`run.sh` removes its log folder before sourcing `cases.d`). |
| [g5.sh](g5.sh) | G5: `g5-paint` (+ `-ramfb`, `-el2`: paint's frames by golden hash along a scripted tablet path, its event log, the console back after it ends), `g5-rules` (g5test: devctl checks, a second opener refused, crash and kill give the screen back), `g5-mouse` (interactive paint, keys to paint, Esc), `g5-panic` (+ `-ramfb`: the panic screen over a program, its QR decoded), `g5-no-display`. Through the display harness with `tests/boot/g5/goldens`; `make test-g5-boot`; `DISPLAY_ACCEL=hvf`. |
| [k10.sh](k10.sh) | K10: `k10-all` (4 CPUs, 1 CPU, EL2: `k10test` fs/time/random, 8 random placements, the case-insensitive mount and the overlay), and each entropy source alone: `k10-rndr`, `k10-jitter`, `k10-virtio-rng`, `k10-virtio-rng-only`, `k10-unseeded` (uses `QEMU_EXTRA` for the virtio-rng device). See docs/modules/vfs-time-random.md. |
| [disk.sh](disk.sh) | Disk lane D1: `disk-rw` (+ `-1cpu`, `-el2`), `disk-pressure`, `disk-dead`, `disk-ioerr` (blkdebug), `disk-modern`, `disk-4k`, `disk-persist` (two boots on one image, one shard), `disk-ro`, `disk-two`, `disk-none`, `disk-small-ram` (raw images in the log folder; see docs/modules/disk.md). |
