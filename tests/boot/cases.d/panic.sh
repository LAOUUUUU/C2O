# Panic QR code boot cases (decision 011, docs/modules/panic.md). Sourced by
# tests/boot/run.sh after its own cases.
# The panic QR code: a deliberate panic and a kernel fault each draw one.
# An independent decoder (tools/qr-oracle.swift, macOS CoreImage) reads it
# off the serial log, and tests/boot/panic_qr_check.py compares the report
# inside with what the console printed. Elsewhere only the printed URL is
# checked (no CoreImage).
QR_ORACLE=${QR_ORACLE:-build/host/qr-oracle}
panic_qr_check() {  # name, extra checker arguments...
  name="$1"; shift
  if [ -n "$ONLY" ] && ! echo "$name" | grep -qE "$ONLY"; then return; fi
  log="$OUT/$name.log"
  [ -f "$log" ] || return 0   # the case ran in another shard (SHARD=i/n)
  if [ -x "$QR_ORACLE" ]; then
    url=$("$QR_ORACLE" serial "$log" | sed -n 's/^ok .* text=//p' | head -1)
  else
    url=$(tr -d '\r' < "$log" | sed -n 's/^c2o: panic url: //p' | head -1)
    echo "     ($name: no $QR_ORACLE here: checked the printed URL, not the drawn code)"
  fi
  if [ -z "$url" ]; then echo "FAIL $name: the QR code could not be read"; fails=$((fails + 1)); return; fi
  if out=$(python3 -I tests/boot/panic_qr_check.py "$log" "$url" "$@"); then
    echo "     $out"
  else
    echo "FAIL $name: $out"; fails=$((fails + 1))
  fi
}
no_line() {  # name, text that must not be in the log
  if [ -n "$ONLY" ] && ! echo "$1" | grep -qE "$ONLY"; then return; fi
  [ -f "$OUT/$1.log" ] || return 0   # another shard
  if grep -qF -- "$2" "$OUT/$1.log"; then echo "FAIL $1: has \"$2\""; fails=$((fails + 1)); fi
}
EXPECT_FAULT=1 INPUT=""
APPEND="c2o.test=panic"
run_case panic-qr "virt,gic-version=3" 4 \
  "c2o: test: panic" \
  "C2O PANIC: deliberate panic for the panic QR test (c2o.test=panic, 42)" \
  "c2o: panic qr: version" \
  "c2o: panic qr end" \
  "c2o: panic url: https://getc2o.com/panic#1."
panic_qr_check panic-qr
APPEND="c2o.test=null"
run_case panic-qr-fault "virt,gic-version=3" 2 \
  "c2o: test: null" \
  "C2O EXCEPTION: sync from EL1h" \
  "C2O PANIC: unhandled exception" \
  "c2o: panic qr end"
panic_qr_check panic-qr-fault --fault
APPEND="c2o.test=panic-qr-locked"
run_case panic-qr-locked "virt,gic-version=3" 2 \
  "c2o: test: panic-qr-locked" \
  "C2O PANIC: deliberate panic while holding the console lock" \
  "c2o: panic qr end"
panic_qr_check panic-qr-locked
APPEND="c2o.test=panic-qr-long"
run_case panic-qr-long "virt,gic-version=3" 1 \
  "C2O PANIC: long message: xxxxxxxxxx" \
  "c2o: panic qr end"
panic_qr_check panic-qr-long
APPEND="c2o.test=panic c2o.panic_qr=plain c2o.panic_qr_max=25"
run_case panic-qr-plain "virt,gic-version=3" 1 \
  "C2O PANIC: deliberate panic" \
  "c2o: panic qr end"
no_line panic-qr-plain "$(printf '\033[')"
panic_qr_check panic-qr-plain
APPEND="c2o.test=panic c2o.panic_qr=0"
run_case panic-qr-off "virt,gic-version=3" 1 \
  "c2o: panic qr: off (c2o.panic_qr=0)" \
  "C2O PANIC: deliberate panic"
no_line panic-qr-off "c2o: panic qr: version"
no_line panic-qr-off "c2o: panic url:"
APPEND="c2o.test=panic-qr-nested"
run_case panic-qr-nested "virt,gic-version=3" 2 \
  "C2O PANIC: deliberate panic, then a fault while making its QR code" \
  "C2O EXCEPTION: sync from EL1h" \
  "c2o: panic qr: a second panic while making the QR code; no code"
no_line panic-qr-nested "c2o: panic qr end"
# With PAuth (decision 008): a forged return address in the kernel faults
# (FPAC on -cpu max; without FPAC, at the jump) and the fault report still
# draws a code with the registers of that fault.
APPEND="c2o.test=pauth-ret" CPU=max
run_case panic-qr-pauth "virt,gic-version=3" 2 \
  "c2o: a return address failed pointer authentication" \
  "C2O PANIC: unhandled exception" \
  "c2o: panic qr end"
panic_qr_check panic-qr-pauth --fault
CPU=neoverse-v1
run_case panic-qr-pauth-nofpac "virt,gic-version=3" 1 \
  "seen at the jump (no FPAC)" \
  "C2O PANIC: unhandled exception" \
  "c2o: panic qr end"
panic_qr_check panic-qr-pauth-nofpac --fault
APPEND="" CPU=cortex-a76 MEM=512M EXPECT_FAULT=0 INPUT="$EXIT"
