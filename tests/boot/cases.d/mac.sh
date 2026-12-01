# Mac track M1 boot cases: the signed mac pack installed through the hub
# from the shell (typed over the serial line), then Mach-O programs run.
# Sourced by tests/boot/run.sh after its own cases (K8), or alone by
# tools/mac/boot.sh (HVF=1 for Apple's hypervisor). Expected lines never
# appear in the typed commands (the console echoes them).
# run.sh removes its log folder before sourcing cases.d: make it again.
mkdir -p "$OUT"
APPEND=""
CPU=cortex-a76
MAC_INSTALL='hub install /share/packs/mac.c2pack\r'
MAC_BIN=/packs/mac/test
NOT_ALWAYS='FAIL|PANIC|EXCEPTION|exit left'   # exit left: the module forgot to unregister

# mac_case NAME MACHINE SMP COMMANDS EXPECTED... (NOT: a pattern that must
# not appear, besides NOT_ALWAYS)
mac_case() {
  name="$1"; machine="$2"; smp="$3"; cmds="$4"; shift 4
  INPUT=$(printf "${MAC_INSTALL}${cmds}exit 0\\r")
  before=$fails
  run_case "$name" "$machine" "$smp" "$@" "hub: installed /share/packs/mac.c2pack" \
    "c2o: darwin: Mach-O format and darwin personality (svc #0x80, x16) registered" \
    "c2o: init: ended with status 0" "c2o: powering off"
  if [ -z "$ONLY" ] || echo "$name" | grep -qE "$ONLY"; then
    pat="$NOT_ALWAYS${NOT:+|$NOT}"
    if [ $fails = $before ] && grep -E "$pat" "$OUT/$name.log" | grep -v '^c2o:/.*\$ ' | grep -qE "$pat"; then
      echo "FAIL $name: the log shows /$pat/:"
      grep -E "$pat" "$OUT/$name.log" | sed 's/^/     | /'
      fails=$((fails + 1))
    fi
  fi
  NOT=""
  INPUT=""
}

mac_case mac-hello "virt,gic-version=3" 4 "$MAC_BIN/hello\rhub list\r" \
  "Hello from a Mach-O program" \
  "mac 0.1 (serial 1, 15 files, kernel module loaded)"

mac_case mac-errors "virt,gic-version=3" 4 "$MAC_BIN/errors\r" \
  "mac-errors: write works" \
  "mac-errors: indirect write works" \
  "mac-errors: all checks passed"
mac_case mac-errors-el2 "virt,gic-version=3,virtualization=on" 4 "$MAC_BIN/errors\r" \
  "mac-errors: all checks passed"
CPU=max
mac_case mac-errors-max "virt,gic-version=3" 2 "$MAC_BIN/errors\r" \
  "mac-errors: all checks passed"
CPU=cortex-a76

# Faults kill only the Mach-O process; an exit code comes through.
mac_case mac-faults "virt,gic-version=3" 4 "$MAC_BIN/fault\r$MAC_BIN/fault a\r$MAC_BIN/fault a b\r" \
  "mac-fault: reading page zero" \
  "mac-fault: writing __TEXT" \
  "sh: $MAC_BIN/fault: killed (fault)" \
  "mac-fault: exiting with 7" \
  "sh: $MAC_BIN/fault: exited with 7"

mac_case mac-unknown "virt,gic-version=3" 4 "$MAC_BIN/unknown\r" \
  "mac-unknown: calling 9999" \
  "killed: no Darwin system call 9999 (x16 = 0x270f)"

# A Darwin program on the native gate, and a native one on the Darwin gate:
# both killed by the kernel's gate check, the darwin module loaded or not.
mac_case mac-gate "virt,gic-version=3" 4 "$MAC_BIN/gate\r$MAC_BIN/natgate\r" \
  "mac-gate: using the native gate" \
  "svc #0xc2 is not the gate of its personality 'darwin' (svc #0x80)" \
  "sh: $MAC_BIN/gate: killed (wrong system call gate)" \
  "natgate: using the Darwin gate" \
  "svc #0x80 is not the gate of its personality 'c2o' (svc #0xc2)" \
  "sh: $MAC_BIN/natgate: killed (wrong system call gate)"

# Fat files run their arm64 slice; a signed file runs; the refusals say why.
NOT='refused: (fat|two arm64|a fat|shorter)|sh: /packs/mac/test/hello-(fat|fat64|signed): '
mac_case mac-fat "virt,gic-version=3" 4 \
  "$MAC_BIN/hello-fat\r$MAC_BIN/hello-fat64\r$MAC_BIN/hello-signed\r$MAC_BIN/intel-arm64e-fat\r" \
  "Hello from a Mach-O program" \
  "c2o: darwin: Mach-O refused: arm64e program: needs pointer authentication (not yet)" \
  "sh: $MAC_BIN/intel-arm64e-fat: not a program C2O can run"

mac_case mac-refused "virt,gic-version=3" 4 "$MAC_BIN/lcmain\r$MAC_BIN/intel\r$MAC_BIN/hello-arm64e\r" \
  "c2o: darwin: Mach-O refused: needs dyld (LC_MAIN, libraries or fixups): not yet" \
  "c2o: darwin: Mach-O refused: Intel program: needs the x86-64 translator (not yet)" \
  "c2o: darwin: Mach-O refused: arm64e program: needs pointer authentication (not yet)" \
  "sh: $MAC_BIN/lcmain: not a program C2O can run" \
  "sh: $MAC_BIN/intel: not a program C2O can run" \
  "sh: $MAC_BIN/hello-arm64e: not a program C2O can run"

# The pack can't go while a Mach-O process holds its personality.
mac_case mac-unload-refused "virt,gic-version=3" 4 "$MAC_BIN/macbusy\rhub list\r" \
  "Hello from a Mach-O program" \
  "macbusy: remove refused while a Mach-O process exists" \
  "c2o: darwin: unregistered (0, 0)" \
  "macbusy: removed once the Mach-O process was reaped" \
  "hub: no packs installed"

# Back to run.sh's defaults for whatever comes next.
APPEND=""
CPU=cortex-a76
MEM=512M
INPUT="$EXIT"
EXPECT_FAULT=0
