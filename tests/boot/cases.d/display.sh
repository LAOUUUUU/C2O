# Display and input boot cases (G1-G3), sourced by tests/boot/run.sh after
# its own cases, or run alone: sh tests/boot/cases.d/display.sh build/c2o.img
# Each case runs tests/boot/display/harness.py, which screendumps on the
# guest's "frame done" markers (compared with tests/boot/display/goldens by
# SHA-256), plays QMP input scripts and asks QEMU's VNC server for resizes.
# ONLY=regex runs the matching cases. DISPLAY_ACCEL=hvf runs them under
# Apple's hypervisor (CPU host) instead of TCG.
DIMG="${IMG:-$1}"
DHERE="$(dirname "$0")"
[ -f "$DHERE/../display/harness.py" ] || DHERE="tests/boot/cases.d"
DHARNESS="$DHERE/../display/harness.py"
DSCRIPTS="$DHERE/../display"
dstandalone=0
if ! command -v run_case >/dev/null 2>&1; then
  dstandalone=1
  cases=0
  fails=0
fi

display_case() {  # name machine smp [harness options...]
  dname="$1"; dmachine="$2"; dsmp="$3"; shift 3
  if [ -n "$ONLY" ] && ! echo "$dname" | grep -qE "$ONLY"; then return; fi
  cases=$((cases + 1))
  if [ -n "$DISPLAY_ACCEL" ]; then
    set -- --accel "$DISPLAY_ACCEL" --cpu host "$@"
  fi
  if ! python3 "$DHARNESS" --name "$dname" --img "$DIMG" --machine "$dmachine" --smp "$dsmp" "$@"; then
    fails=$((fails + 1))
  fi
}

V3="virt,gic-version=3"
V3EL2="virt,gic-version=3,virtualization=on"

# ---- G1: ramfb through fw_cfg DMA ----
for size in 640x480 1280x800 1920x1080; do
  display_case "ramfb-$size" "$V3" 2 --device ramfb --append "c2o.test=display-boot c2o.display=$size" \
    --expect "c2o: fw_cfg at 0x0000000009020000 (dma)" \
    --expect "c2o: display: ramfb $size at " \
    --expect "boot frame shown" \
    --expect "c2o: test: display-boot ok"
done
display_case ramfb-el2 "$V3EL2" 4 --device ramfb --append "c2o.test=display-boot c2o.display=1920x1080" \
  --expect "c2o: entered at EL2, running at EL1" \
  --expect "c2o: test: display-boot ok"
display_case ramfb-modes "$V3" 2 --device ramfb --append "c2o.test=display-modes c2o.display=640x480" \
  --expect "c2o: display: frame done boot-640x480" \
  --expect "c2o: display: frame done boot-1280x800" \
  --expect "c2o: display: frame done boot-1920x1080" \
  --expect "c2o: test: display-modes ok"
# No display device: the kernel says so and boots on.
display_case display-none "$V3" 1 --append "c2o.test=display-boot" \
  --expect "c2o: display: none (no virtio-gpu, no ramfb)"
display_case display-off "$V3" 1 --device ramfb --append "c2o.display=off c2o.test=display-boot" \
  --expect "c2o: display: off (c2o.display=off)"

# ---- G2: virtio-gpu 2D over virtio-mmio ----
# The host's preferred size (xres/yres) is the mode; QEMU's mmio transport
# is legacy unless told otherwise, so both are checked.
MODERN="virtio-mmio.force-legacy=false"
for size in 640x480 1280x800 1920x1080; do
  w=${size%x*}; h=${size#*x}
  display_case "gpu-$size" "$V3" 2 --device "virtio-gpu-device,xres=$w,yres=$h" --append "c2o.test=display-boot" \
    --expect "c2o: virtio-gpu at 0x" --expect ": legacy transport, 1 scanout" \
    --expect "c2o: display: virtio-gpu $size at " \
    --expect "c2o: test: display-boot ok"
  display_case "gpu-modern-$size" "$V3" 2 --global "$MODERN" --device "virtio-gpu-device,xres=$w,yres=$h" \
    --append "c2o.test=display-boot" \
    --expect ": modern transport, 1 scanout" \
    --expect "c2o: test: display-boot ok"
done
display_case gpu-el2 "$V3EL2" 4 --global "$MODERN" --device virtio-gpu-device --append "c2o.test=display-boot" \
  --expect "c2o: entered at EL2, running at EL1" \
  --expect "c2o: test: display-boot ok"
display_case gpu-modes "$V3" 2 --device virtio-gpu-device --append "c2o.test=display-modes" \
  --expect "c2o: display: frame done boot-1920x1080" \
  --expect "c2o: test: display-modes ok"
# Only the flushed rectangles reach the screen (one batch of three).
display_case gpu-damage "$V3" 2 --device virtio-gpu-device --append "c2o.test=display-damage" \
  --expect "c2o: display: frame done damage-1280x800" \
  --expect "c2o: test: display-damage ok"
display_case gpu-damage-modern "$V3" 1 --global "$MODERN" --device virtio-gpu-device \
  --append "c2o.test=display-damage" \
  --expect "c2o: test: display-damage ok"
# Hot resize: the host changes size (a VNC client asks, as a window resize
# would); the display event makes the kernel follow, the second time into
# a bigger frame than it has.
display_case gpu-resize "$V3" 2 --vnc --device virtio-gpu-device --append "c2o.test=display-resize" \
  --expect "c2o: display: host asked for 1024x768, now 1024x768 (was 1280x800)" \
  --expect "c2o: display: host asked for 1920x1080, now 1920x1080 (was 1024x768)" \
  --expect "c2o: display: drawer thread drew " \
  --expect "c2o: test: display-resize ok"
display_case gpu-resize-modern "$V3EL2" 4 --vnc --global "$MODERN" --device virtio-gpu-device \
  --append "c2o.test=display-resize" \
  --expect "c2o: test: display-resize ok"
# The panic path: device reset and redraw by polling, lock held, interrupts off.
display_case gpu-panic "$V3" 2 --device virtio-gpu-device --append "c2o.test=display-panic" \
  --expect "c2o: display: frame done pattern-1280x800" \
  --expect "c2o: test: display-panic ok"
display_case gpu-panic-modern "$V3" 2 --global "$MODERN" --device virtio-gpu-device \
  --append "c2o.test=display-panic" \
  --expect "c2o: test: display-panic ok"
display_case gpu-cursor "$V3" 2 --device virtio-gpu-device --append "c2o.test=display-cursor" \
  --expect "c2o: display: cursor set, moved 20 times, hidden" \
  --expect "c2o: test: display-cursor ok"
# virtio-gpu wins over ramfb; ramfb stays the fallback.
display_case gpu-and-ramfb "$V3" 2 --device ramfb --device virtio-gpu-device,id=gpu --dump-device gpu \
  --append "c2o.test=display-boot" \
  --expect "c2o: display: virtio-gpu 1280x800" \
  --expect "c2o: test: display-boot ok"
# A normal boot with a display: the shell still runs and every page comes back.
display_case gpu-shell "$V3" 2 --device virtio-gpu-device --type-on "C2O shell." --type 'exit\r' \
  --expect "boot frame shown" \
  --expect "c2o: init: ended with status 0, 0 orphans reaped, all pages back"

# ---- G3: virtio-input (QMP input-send-event scripts -> exact event logs) ----
KBD=virtio-keyboard-device
display_case input-keys "$V3" 2 --device "$KBD" --append "c2o.test=input-log c2o.input_steps=2" \
  --script "$DSCRIPTS/input-keys.script" --events "$DSCRIPTS/input-keys.expect" \
  --expect 'c2o: input: device 0 "QEMU Virtio Keyboard": keyboard (leds)' \
  --expect "c2o: input: step 1 done, leds 0x2, 4 status events taken, 0 dropped" \
  --expect "c2o: input: step 2 done, leds 0x1, 12 status events taken, 0 dropped" \
  --expect "c2o: test: input-log ok"
display_case input-keys-modern "$V3EL2" 4 --global "$MODERN" --device "$KBD" \
  --append "c2o.test=input-log c2o.input_steps=2" \
  --script "$DSCRIPTS/input-keys.script" --events "$DSCRIPTS/input-keys.expect" \
  --expect "c2o: input: step 2 done, leds 0x1, 12 status events taken, 0 dropped"
display_case input-mouse "$V3" 2 --device "$KBD" --device virtio-mouse-device --append "c2o.test=input-log" \
  --script "$DSCRIPTS/input-mouse.script" --events "$DSCRIPTS/input-mouse.expect" \
  --expect 'c2o: input: device 0 "QEMU Virtio Mouse": mouse' \
  --expect "c2o: test: input-log ok"
display_case input-tablet "$V3" 2 --device "$KBD" --device virtio-tablet-device --append "c2o.test=input-log" \
  --script "$DSCRIPTS/input-tablet.script" --events "$DSCRIPTS/input-tablet.expect" \
  --expect 'c2o: input: device 0 "QEMU Virtio Tablet": tablet' \
  --expect "c2o: test: input-log ok"
display_case input-tablet-modern "$V3" 1 --global "$MODERN" --device "$KBD" --device virtio-tablet-device \
  --append "c2o.test=input-log" \
  --script "$DSCRIPTS/input-tablet.script" --events "$DSCRIPTS/input-tablet.expect"
# Everything at once: display and input share the virtio core and its slots.
display_case desktop-devices "$V3" 4 --device virtio-gpu-device --device "$KBD" --device virtio-tablet-device \
  --append "c2o.test=input-log" \
  --script "$DSCRIPTS/input-tablet.script" --events "$DSCRIPTS/input-tablet.expect" \
  --expect "c2o: virtio: 3 devices on mmio" \
  --expect "c2o: display: virtio-gpu 1280x800" \
  --expect "c2o: test: input-log ok"

if [ $dstandalone = 1 ]; then
  echo "display boot tests: $cases cases, $fails failed"
  [ $fails = 0 ]
fi
