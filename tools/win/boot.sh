#!/bin/sh
# The Windows track's boot cases (tests/boot/cases.d/win.sh) alone on IMG (a
# development image: its initfs holds the signed Windows pack and the test
# programs). run.sh runs
# them too, after its own cases; this runner exists for HVF=1 (Apple's
# hypervisor on the Mac, where missing cache maintenance shows) and quick
# reruns. run_case is taken from tests/boot/run.sh as it is.
IMG="$1"
[ -f "$IMG" ] || { echo "no image: $IMG"; exit 2; }
IMG="$(cd "$(dirname "$IMG")" && pwd)/$(basename "$IMG")"
cd "$(dirname "$0")/../.." || exit 2
OUT=$(mktemp -d)
fails=0
cases=0
CPU=cortex-a76
APPEND=""
INPUT=""
MEM=512M
EXPECT_FAULT=0
EXIT=$(printf 'exit\r')
# HVF=1: the same cases under Apple's hypervisor on the Mac (real CPU and
# caches: missing I-cache syncs only show there).
ACCEL=""; CPUOVR=""
[ "${HVF:-0}" = 1 ] && { ACCEL=",accel=hvf"; CPUOVR=host; }
eval "$(sed -n '/^run_case() {/,/^}/p' tests/boot/run.sh | \
  sed 's/-machine "\$machine"/-machine "$machine$ACCEL"/; s/-cpu "\$CPU"/-cpu "${CPUOVR:-$CPU}"/')"
type run_case >/dev/null 2>&1 || { echo "run_case not found in tests/boot/run.sh"; exit 2; }
type run_case | grep -q 'machine\$ACCEL' || { echo "run.sh's run_case changed: HVF can't be applied"; exit 2; }
. tests/boot/cases.d/win.sh
rm -rf "$OUT"
echo "win boot tests: $cases cases, $fails failed"
[ $fails = 0 ]
