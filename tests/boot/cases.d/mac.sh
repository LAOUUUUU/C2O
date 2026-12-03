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
    if [ $fails = $before ] && [ -f "$OUT/$name.log" ] && grep -E "$pat" "$OUT/$name.log" | grep -v '^c2o:/.*\$ ' | grep -qE "$pat"; then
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
  "mac 0.2 (serial 2, 33 files, kernel module loaded)"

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

mac_case mac-refused "virt,gic-version=3" 4 "$MAC_BIN/intel\r$MAC_BIN/hello-arm64e\r" \
  "c2o: darwin: Mach-O refused: Intel program: needs the x86-64 translator (not yet)" \
  "c2o: darwin: Mach-O refused: arm64e program: needs pointer authentication (not yet)" \
  "sh: $MAC_BIN/intel: not a program C2O can run" \
  "sh: $MAC_BIN/hello-arm64e: not a program C2O can run"

# The pack can't go while a Mach-O process holds its personality.
mac_case mac-unload-refused "virt,gic-version=3" 4 "$MAC_BIN/macbusy\rhub list\r" \
  "Hello from a Mach-O program" \
  "macbusy: remove refused while a Mach-O process exists" \
  "c2o: darwin: unregistered (0, 0)" \
  "macbusy: removed once the Mach-O process was reaped" \
  "hub: no packs installed"

# ---- M2: ordinary programs through our dyld and libSystem ----
MAC_EXP=tests/fixtures/mac/expected
# mac_oracle NAME [COMMAND]: the fixture prints exactly what it printed on
# macOS (every line of expected/m2-NAME.out) and exits the same way.
mac_oracle() {
  n="$1"; cmd="${2:-$MAC_BIN/m2-$n}"
  st=$(cat "$MAC_EXP/m2-$n.status")
  set --
  while IFS= read -r line || [ -n "$line" ]; do [ -n "$line" ] && set -- "$@" "$line"; done < "$MAC_EXP/m2-$n.out"
  case "$cmd" in
  *macrun*) set -- "$@" "macrun: status $st" ;;
  *) if [ "$st" != 0 ]; then set -- "$@" "exited with $st"; fi ;;
  esac
  NOT="dyld: missing|dyld: .*(not yet|can't|bad|malformed)"
  [ "$st" = 0 ] && NOT="$NOT|sh: [^ ]*m2-$n: (exited|killed)"
  mac_case "mac-m2-$n" "virt,gic-version=3" 4 "$cmd\r" "$@"
}
mac_oracle hello
mac_oracle printf
mac_oracle malloc
mac_oracle file
mac_oracle tables
mac_oracle raw
mac_oracle badptr
mac_oracle args "$MAC_BIN/macrun M2_A=one M2_B=two-words OTHER=x $MAC_BIN/m2-args x yz"

# M1's LC_MAIN fixture, refused in M1, runs now.
mac_case mac-m2-lcmain "virt,gic-version=3" 4 "$MAC_BIN/lcmain\r" "Hello from an LC_MAIN program"

# Linked with clang + ld64.lld against our own libSystem.tbd: no Apple SDK.
mac_case mac-m2-tbd "virt,gic-version=3" 4 "$MAC_BIN/m2-tbdhello one\r" \
  "tbdhello: linked against our own libSystem.tbd (36 bytes), argc 2, one" \
  "sh: $MAC_BIN/m2-tbdhello: exited with 3"

# dyld lands at a new place for each program (16 places, 16 MiB apart) and
# rebases itself; the program at the fixed M2 slide (64 MiB).
SHOW="$MAC_BIN/macrun C2O_DYLD_SHOW=1 $MAC_BIN/m2-hello\r"
mac_case mac-m2-slides "virt,gic-version=3" 4 "$SHOW$SHOW$SHOW$SHOW" \
  "dyld: dyld at 0x600000000000 (slide 0x5fff00000000)" \
  "dyld: dyld at 0x600001000000 (slide 0x5fff01000000)" \
  "dyld: dyld at 0x600002000000 (slide 0x5fff02000000)" \
  "dyld: dyld at 0x600003000000 (slide 0x5fff03000000)" \
  "dyld: /packs/mac/test/m2-hello at 0x104000000 (slide 0x4000000)" \
  "dyld: /usr/lib/libSystem.B.dylib at 0x" \
  "Hello from an ordinary Mac program"
CPU=max
mac_case mac-m2-slides-max "virt,gic-version=3,virtualization=on" 2 "$SHOW$SHOW" \
  "dyld: dyld at 0x600001000000 (slide 0x5fff01000000)" \
  "Hello from an ordinary Mac program"
CPU=cortex-a76

# Refusals: each says what is missing and stops with status 127 (dyld) or
# is refused by the kernel.
mac_case mac-m2-refusals "virt,gic-version=3" 4 \
  "$MAC_BIN/m2-needlib\r$MAC_BIN/m2-missdata\r$MAC_BIN/m2-old\r/packs/mac/usr/lib/dyld\r" \
  "dyld: library not loaded: /usr/lib/libz.1.dylib (needed by /packs/mac/test/m2-needlib; C2O's Mac pack doesn't have it)" \
  "sh: $MAC_BIN/m2-needlib: exited with 127" \
  "dyld: /packs/mac/test/m2-missdata needs data _optarg, which C2O's Mac libraries don't have yet" \
  "sh: $MAC_BIN/m2-missdata: exited with 127" \
  "dyld: /packs/mac/test/m2-old uses the classic dyld opcode tables (built for macOS 11): not yet (M3)" \
  "sh: $MAC_BIN/m2-old: exited with 127" \
  "c2o: darwin: /packs/mac/usr/lib/dyld is dyld, not a program" \
  "sh: /packs/mac/usr/lib/dyld: not a program C2O can run"

# A missing function: listed at start, the program runs until it calls it.
# A missing weak import is NULL.
mac_case mac-m2-missing "virt,gic-version=3" 4 "$MAC_BIN/m2-missfn\r$MAC_BIN/m2-weak\r" \
  "dyld: missing function _getppid (needed by /packs/mac/test/m2-missfn; calling it stops the program)" \
  "missfn: before the missing call" \
  "dyld: /packs/mac/test/m2-missfn called _getppid, which C2O's Mac libraries don't have yet" \
  "sh: $MAC_BIN/m2-missfn: exited with 127" \
  "weak: getppid is missing (NULL)"

# Back to run.sh's defaults for whatever comes next.
APPEND=""
CPU=cortex-a76
MEM=512M
INPUT="$EXIT"
EXPECT_FAULT=0
