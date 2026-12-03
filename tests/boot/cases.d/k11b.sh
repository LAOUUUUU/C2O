# K11b boot cases. Sourced by tests/boot/run.sh after its own cases.
APPEND="c2o.test=deadlines"
run_case k11b-deadlines "virt,gic-version=3" 4 \
  "c2o: test: deadlines ok" \
  "c2o: powering off"
run_case k11b-deadlines-1cpu "virt,gic-version=3" 1 \
  "c2o: test: deadlines ok" \
  "c2o: powering off"
run_case k11b-deadlines-8cpu "virt,gic-version=3" 8 \
  "c2o: test: deadlines ok" \
  "c2o: powering off"
run_case k11b-deadlines-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: deadlines ok" \
  "c2o: powering off (psci smc)"
APPEND="c2o.test=timer-fds"
for n in 1 4 8; do
run_case k11b-timers-${n}cpu "virt,gic-version=3" $n \
  "c2o: user: timertest: once, relative and absolute ok" \
  "c2o: user: timertest: periodic ok" \
  "c2o: user: timertest: set wakes a reader, disarm ok" \
  "c2o: user: timertest: limits, close while armed, many at once ok" \
  "c2o: test: /bin/timertest: all pages back" \
  "c2o: powering off"
done
APPEND="c2o.test=urgent"
for n in 1 4 8; do
run_case k11b-urgent-${n}cpu "virt,gic-version=3" $n \
  "c2o: test: urgent ok" \
  "c2o: powering off"
done
APPEND="c2o.test=channels"
for n in 1 4 8; do
run_case k11b-channels-${n}cpu "virt,gic-version=3" $n \
  "c2o: user: chantest: messages, refusals, limits, close ok" \
  "c2o: user: chantest: descriptors ok" \
  "c2o: user: chantest: no cycles ok" \
  "c2o: user: chantest: quotas ok" \
  "c2o: user: chantest: processes, credentials, shared memory, 2000 echoes ok" \
  "c2o: user: chantest: stress ok" \
  "c2o: test: /bin/chantest: all pages back" \
  "c2o: powering off"
done
APPEND="c2o.test=wait-many"
for n in 1 4 8; do
run_case k11b-wait-${n}cpu "virt,gic-version=3" $n \
  "c2o: user: waittest: pipes, files, timers, deadlines ok" \
  "c2o: user: waittest: refusals ok" \
  "c2o: user: waittest: futex items ok" \
  "c2o: user: waittest: children ok" \
  "c2o: user: waittest: 3000 rounds, no wakeup lost" \
  "c2o: user: waittest: classes ok" \
  "c2o: user: waittest: close during a wait ok" \
  "c2o: test: /bin/waittest: all pages back" \
  "c2o: powering off"
done
APPEND=""
# wait_many on real devices: the console (typed on the serial line) and a
# virtio keyboard a program owns (QMP key events). g5.sh's harness.
for n in 1 4; do
g5_case k11b-devices-${n}cpu "$G5V3" $n --device virtio-gpu-device --device "$G5KBD" --script "$G5DIR/interactive.script" \
  --at "C2O shell.|1|type|waittest devices\r" \
  --at "waittest: type a line|1|type|hi\r" \
  --at "waittest: press a key|1|keys|esc" \
  --at "console and input items ok|1|type|exit\r" \
  --expect "c2o: user: waittest: console and input items ok" \
  --expect "all pages back"
done
# Timing limits (c2o.timing=strict) under Apple's hypervisor, where they
# mean something: K11B_HVF=1 sh tests/boot/run.sh build/c2o.img, on a Mac.
# The emulated cases above print their timings but don't judge them.
if [ "${K11B_HVF:-0}" = 1 ]; then
  k11b_cpu="$CPU"; k11b_extra="$QEMU_EXTRA"
  CPU=host; QEMU_EXTRA="-accel hvf"
  for n in 1 4 8; do
    APPEND="c2o.test=deadlines c2o.timing=strict"
    run_case k11b-strict-deadlines-${n}cpu "virt,gic-version=3" $n "c2o: test: deadlines ok"
    APPEND="c2o.test=timer-fds c2o.timing=strict"
    run_case k11b-strict-timers-${n}cpu "virt,gic-version=3" $n "c2o: test: /bin/timertest: all pages back"
    APPEND="c2o.test=urgent c2o.timing=strict"
    run_case k11b-strict-urgent-${n}cpu "virt,gic-version=3" $n "c2o: test: urgent ok"
  done
  CPU="$k11b_cpu"; QEMU_EXTRA="$k11b_extra"; APPEND=""
fi
