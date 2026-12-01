#!/bin/sh
# Boot tests: boot c2o.img in QEMU (emulated) and check the serial output.
# Usage: tests/boot/run.sh build/c2o.img
# Each case must print every expected line, power off by itself (QEMU exits
# 0 before the timeout) and never print PANIC or EXCEPTION.
IMG="$1"
[ -f "$IMG" ] || { echo "no image: $IMG"; exit 2; }
OUT=$(mktemp -d)
fails=0
cases=0

CPU=cortex-a76
APPEND=""
EXPECT_FAULT=0
run_case() {  # name, machine options, smp, expected lines...
  name="$1"; machine="$2"; smp="$3"; shift 3
  cases=$((cases + 1))
  log="$OUT/$name.log"
  timeout 20 qemu-system-aarch64 -machine "$machine" -cpu "$CPU" -smp "$smp" -m 512M \
    -nographic -monitor none -serial stdio -nic none -kernel "$IMG" ${APPEND:+-append "$APPEND"} >"$log" 2>&1
  status=$?
  ok=1
  if [ $EXPECT_FAULT = 0 ] && [ $status -ne 0 ]; then echo "FAIL $name: qemu exit $status (124 = timed out, no power-off)"; ok=0; fi
  for want in "$@"; do
    if ! grep -qF -- "$want" "$log"; then echo "FAIL $name: missing \"$want\""; ok=0; fi
  done
  if [ $EXPECT_FAULT = 0 ] && grep -qE "PANIC|EXCEPTION" "$log"; then echo "FAIL $name: kernel reported a problem"; ok=0; fi
  if [ $ok = 1 ]; then echo "ok   $name"; else fails=$((fails + 1)); sed 's/^/     | /' "$log"; fi
}

run_case el1 "virt,gic-version=3" 4 \
  "Hello from C2O" \
  "c2o: entered at EL1, running at EL1" \
  "c2o: cpu id" \
  "c2o: console pl011 at 0x0000000009000000 (from the device tree)" \
  "c2o: memory 0x0000000040000000 + 512 MiB" \
  "c2o: c++ constructors ran, 1 driver registered" \
  "c2o: powering off (psci hvc)"

run_case el2-drop "virt,gic-version=3,virtualization=on" 4 \
  "Hello from C2O" \
  "c2o: entered at EL2, running at EL1" \
  "c2o: powering off (psci smc)"

run_case one-cpu "virt,gic-version=3" 1 \
  "Hello from C2O" \
  "c2o: powering off (psci hvc)"

# -cpu max has VHE, PAuth, SVE, SME and HCX: EL2 state the drop must reset.
CPU=max
run_case el2-max "virt,gic-version=3,virtualization=on" 2 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: cpu id" \
  "c2o: powering off (psci smc)"
CPU=cortex-a76

# A deliberate fault must be reported, not hang silently.
APPEND="c2o.test=brk" EXPECT_FAULT=1
run_case fault-report "virt,gic-version=3" 1 \
  "c2o: test: brk" \
  "C2O EXCEPTION: sync from EL1h" \
  "ESR 0x00000000f20003e8"
APPEND="" EXPECT_FAULT=0

rm -rf "$OUT"
echo "boot tests: $cases cases, $fails failed"
[ $fails = 0 ]
