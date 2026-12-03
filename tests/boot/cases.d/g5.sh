# G5 boot cases: one program drives the display and input (decision 025,
# docs/modules/devices.md). Sourced by tests/boot/run.sh after its own
# cases, or run alone: sh tests/boot/cases.d/g5.sh build/c2o.img
# Uses the display harness (tests/boot/display/harness.py) with G5's own
# goldens (tests/boot/g5/goldens, from `make g5-goldens`: the host replay
# of the same events through the same drawing code). ONLY=regex runs the
# matching cases; DISPLAY_ACCEL=hvf runs them under Apple's hypervisor.
G5IMG="${IMG:-$1}"
G5HERE="$(dirname "$0")"
[ -f "$G5HERE/../display/harness.py" ] || G5HERE="tests/boot/cases.d"
G5HARNESS="$G5HERE/../display/harness.py"
G5DIR="$G5HERE/../g5"
g5standalone=0
if ! command -v run_case >/dev/null 2>&1; then
  g5standalone=1
  cases=0
  fails=0
fi
[ -x build/host/console_replay ] || echo "g5 cases: build/host/console_replay is missing (make test-g5-boot builds it)"

g5_case() {  # name machine smp [harness options...]
  g5name="$1"; g5machine="$2"; g5smp="$3"; shift 3
  if [ -n "$ONLY" ] && ! echo "$g5name" | grep -qE "$ONLY"; then return; fi
  if command -v shard_take >/dev/null 2>&1 && ! shard_take; then return; fi
  cases=$((cases + 1))
  if [ -n "$DISPLAY_ACCEL" ]; then
    set -- --accel "$DISPLAY_ACCEL" --cpu host "$@"
  fi
  # timeout: a harness stuck outside its own --timeout still ends (FAIL).
  if ! timeout 180 python3 -u "$G5HARNESS" --name "$g5name" --img "$G5IMG" --machine "$g5machine" --smp "$g5smp" \
       --goldens "$G5DIR/goldens" "$@"; then
    fails=$((fails + 1))
  fi
}

G5V3="virt,gic-version=3"
G5EL2="virt,gic-version=3,virtualization=on"
G5MODERN="virtio-mmio.force-legacy=false"
G5KBD=virtio-keyboard-device
G5TAB=virtio-tablet-device
PR='c2o:/$ '
# The events paint must print: the session's event lines.
G5EV="$(mktemp /tmp/c2og5.XXXXXX)"
grep '^c2o: input: ev ' "$G5DIR/paint.session" > "$G5EV"
G5PAINT="--script $G5DIR/paint.script --events $G5EV"

# paint -t 4 on the tablet's scripted path: every frame equals the host
# replay's golden, the events are exactly the session's, and once paint
# ends the screen is the console again (the replay of the serial output).
g5_case g5-paint "$G5V3" 2 --device virtio-gpu-device --device "$G5KBD" --device "$G5TAB" $G5PAINT \
  --at "C2O shell.|1|type|paint -t 4\r" --at "$PR|2|dump|g5-paint-after" --at "$PR|2|type|exit\r" \
  --expect "c2o: devices: /dev/display0, 2 input devices in /dev/input" \
  --expect "c2o: user: paint: tablet pointer, 1280x800 buffer" \
  --expect "c2o: user: paint: done, 58 events, 11 strokes" \
  --expect "all pages back"
# The same frames on ramfb, and on the modern transport at EL2 on 4 CPUs.
g5_case g5-paint-ramfb "$G5V3" 2 --device ramfb --device "$G5KBD" --device "$G5TAB" $G5PAINT \
  --append "c2o.display=1280x800" \
  --at "C2O shell.|1|type|paint -t 4\r" --at "$PR|2|dump|g5-paint-ramfb-after" --at "$PR|2|type|exit\r" \
  --expect "c2o: display: ramfb 1280x800" --expect "c2o: user: paint: done" --expect "all pages back"
g5_case g5-paint-el2 "$G5EL2" 4 --global "$G5MODERN" --device virtio-gpu-device --device "$G5KBD" \
  --device "$G5TAB" $G5PAINT \
  --at "C2O shell.|1|type|paint -t 4\r" --at "$PR|2|dump|g5-paint-el2-after" --at "$PR|2|type|exit\r" \
  --expect "c2o: entered at EL2, running at EL1" --expect "c2o: user: paint: done" --expect "all pages back"
# The rules from user space: devctl's checks, a second opener refused (same
# process, a child, a dup), a crash and a kill give the screen back; then
# the screen is the console again.
g5_case g5-rules "$G5V3" 2 --device virtio-gpu-device --device "$G5KBD" --device "$G5TAB" \
  --at "C2O shell.|1|type|g5test calls\r" --at "$PR|2|type|g5test second\r" \
  --at "$PR|3|type|g5test crash\r" --at "$PR|4|type|g5test kill\r" \
  --at "$PR|5|dump|g5-rules-after" --at "$PR|5|type|exit\r" \
  --expect "c2o: user: g5test: devctl calls on the display ok" \
  --expect "c2o: user: g5test: devctl calls on input ok" \
  --expect "c2o: user: g5test: second opener refused ok" \
  --expect "c2o: user: g5test: a crash gives the screen back ok" \
  --expect "c2o: user: g5test: kill gives the screen back ok" \
  --expect "all pages back"
# Interactive paint on a relative mouse with the keyboard: drawing paced by
# WAIT, keys go to paint (none reach the shell), Esc ends it, console back.
g5_case g5-mouse "$G5V3" 2 --device virtio-gpu-device --device "$G5KBD" --device virtio-mouse-device \
  --script "$G5DIR/interactive.script" \
  --at "C2O shell.|1|type|paint\r" --at "Esc ends|1|keys|mouse" \
  --at "$PR|2|dump|g5-mouse-after" --at "$PR|2|type|exit\r" \
  --expect "c2o: user: paint: drawing on 1280x800 with the mouse; Esc ends" \
  --expect "c2o: user: paint: Esc, ending" \
  --expect "c2o:/$ exit" \
  --expect "all pages back"
# A host resize while paint owns the screen: FLUSH says C2O_ESTALE, paint
# maps a buffer for the new mode and redraws; after Esc the console is back
# at the new size.
g5_case g5-resize "$G5V3" 2 --vnc --device virtio-gpu-device --device "$G5KBD" --device "$G5TAB" \
  --script "$G5DIR/interactive.script" \
  --at "C2O shell.|1|type|paint\r" --at "Esc ends|1|vnc|1024x768" \
  --at "c2o: user: paint: the screen is now 1024x768|1|keys|esc" \
  --at "$PR|2|dump|g5-resize-after" --at "$PR|2|type|exit\r" \
  --expect "c2o: display: host asked for 1024x768, now 1024x768 (was 1280x800)" \
  --expect "c2o: user: paint: the screen is now 1024x768" \
  --expect "c2o: user: paint: Esc, ending" --expect "all pages back"
# A panic while a program owns the screen: the panic screen still takes
# over, and its QR code holds the printed URL.
g5_case g5-panic "$G5V3" 2 --fault --device virtio-gpu-device --device "$G5KBD" --device "$G5TAB" \
  --append "c2o.g5=panic" \
  --at "C2O shell.|1|type|paint -panic\r" --at "c2o: panic url: |1|panic|g5-panic" \
  --expect "c2o: user: paint: first frame shown, now the deliberate panic" \
  --expect "C2O PANIC: deliberate panic from /dev/display0"
g5_case g5-panic-ramfb "$G5V3" 2 --fault --device ramfb --device "$G5KBD" --device "$G5TAB" \
  --append "c2o.g5=panic" \
  --at "C2O shell.|1|type|paint -panic\r" --at "c2o: panic url: |1|panic|g5-panic-ramfb" \
  --expect "C2O PANIC: deliberate panic from /dev/display0"
# No display: no /dev/display0, paint says so and the shell goes on.
g5_case g5-no-display "$G5V3" 1 --device "$G5KBD" --device "$G5TAB" \
  --at "C2O shell.|1|type|paint\r" --at "$PR|2|type|exit\r" \
  --expect "c2o: devices: no display, 2 input devices in /dev/input" \
  --expect "paint: no /dev/display0" --expect "all pages back"
rm -f "$G5EV"

if [ $g5standalone = 1 ]; then
  echo "g5 boot tests: $cases cases, $fails failed"
  [ $fails = 0 ]
fi
