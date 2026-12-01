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
INPUT=""
MEM=512M
EXPECT_FAULT=0
run_case() {  # name, machine options, smp, expected lines...
  name="$1"; machine="$2"; smp="$3"; shift 3
  cases=$((cases + 1))
  log="$OUT/$name.log"
  limit=20; [ $EXPECT_FAULT = 1 ] && limit=6
  # Input is typed repeatedly for a few seconds, so it can't be lost if
  # it arrives before the UART is set up.
  { [ -n "$INPUT" ] && for i in 1 2 3 4 5 6 7 8 9 10; do sleep 0.4; printf '%s' "$INPUT" 2>/dev/null || break; done; } | \
  timeout $limit qemu-system-aarch64 -machine "$machine" -cpu "$CPU" -smp "$smp" -m "$MEM" \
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
  "c2o: memory: 512 MiB RAM" \
  "c2o: pmm ok" \
  "c2o: kernel at 0xffff000040200000" \
  "c2o: mmu: kernel tables on" \
  "c2o: c++ constructors ran, 3 drivers registered" \
  "c2o: gicv3: distributor 0x0000000008000000, 288 interrupt lines" \
  "c2o: gicv3: cpu 0 redistributor 0x00000000080a0000" \
  "c2o: psci 1.1 (hvc)" \
  "c2o: timer ok" \
  "c2o: powering off (psci hvc)"

run_case el2-drop "virt,gic-version=3,virtualization=on" 4 \
  "Hello from C2O" \
  "c2o: entered at EL2, running at EL1" \
  "c2o: timer ok" \
  "c2o: powering off (psci smc)"

run_case one-cpu "virt,gic-version=3" 1 \
  "Hello from C2O" \
  "c2o: powering off (psci hvc)"

# -cpu max has VHE, PAuth, SVE, SME and HCX: EL2 state the drop must reset.
CPU=max
run_case el2-max "virt,gic-version=3,virtualization=on" 2 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: cpu id" \
  "c2o: timer ok" \
  "c2o: powering off (psci smc)"
CPU=cortex-a76

# A deliberate fault must be reported, not hang silently.
APPEND="c2o.test=brk" EXPECT_FAULT=1
run_case fault-report "virt,gic-version=3" 1 \
  "c2o: test: brk" \
  "C2O EXCEPTION: sync from EL1h" \
  "ESR 0x00000000f20003e8"
APPEND="c2o.test=udf"
run_case fault-udf "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "unknown reason (undefined instruction)"

APPEND="c2o.test=abort"
run_case fault-abort "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort" \
  "FAR 0x0000ff0000000000"
APPEND="c2o.test=null"
run_case fault-null "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (read" \
  "FAR 0x0000000000000000"

APPEND="c2o.test=wx-text"
run_case wx-text "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (write"

APPEND="c2o.test=wx-rodata"
run_case wx-rodata "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (write"

APPEND="c2o.test=wx-data"
run_case wx-data "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "instruction abort"

APPEND="c2o.test=stack-guard"
run_case stack-guard "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (read"
APPEND="" EXPECT_FAULT=0

# Every general register must survive an exception round trip.
APPEND="c2o.test=frame"
run_case trap-frame "virt,gic-version=3" 1 \
  "c2o: test: trap frame ok" \
  "c2o: powering off"

# A byte typed on the serial line must arrive through the GIC (SPI 33).
APPEND="c2o.test=uart-irq" INPUT="x"
run_case uart-irq "virt,gic-version=3" 1 \
  "c2o: test: uart interrupt got 'x'" \
  "c2o: powering off"
APPEND="" INPUT=""

# A tiny machine: the allocator and its self-test must cope without a free
# 4 MiB block.
MEM=8M
run_case small-ram "virt,gic-version=3" 1 \
  "c2o: memory: 8 MiB RAM" \
  "c2o: pmm ok" \
  "c2o: powering off"
# More RAM than the boot tables map (they cover 1-2 GiB): the rest joins
# the allocator after the full linear map exists.
MEM=4G
run_case big-ram "virt,gic-version=3" 2 \
  "c2o: memory: 4096 MiB RAM" \
  "c2o: memory: added 3072 MiB above the boot map" \
  "c2o: pmm ok" \
  "c2o: powering off"
MEM=512M

rm -rf "$OUT"
echo "boot tests: $cases cases, $fails failed"
[ $fails = 0 ]
