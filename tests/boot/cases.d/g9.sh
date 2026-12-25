# G9 boot cases: the window server (decision 035,
# docs/modules/window-server.md). Sourced by tests/boot/run.sh after its own
# cases, or run alone: sh tests/boot/cases.d/g9.sh build/c2o.img
# Uses the display harness (tests/boot/display/harness.py) with goldens from the
# host replay (tests/host/g9/ws_replay.c, the server's own code; `make
# g9-goldens`). /bin/wintest drives the cases. ONLY=regex runs the matching
# ones; DISPLAY_ACCEL=hvf runs them under Apple's hypervisor.
G9IMG="${IMG:-$1}"
G9HERE="$(dirname "$0")"
[ -f "$G9HERE/../display/harness.py" ] || G9HERE="tests/boot/cases.d"
G9HARNESS="$G9HERE/../display/harness.py"
G9DIR="$G9HERE/../g9"
g9standalone=0
if ! command -v run_case >/dev/null 2>&1; then
  g9standalone=1
  cases=0
  fails=0
fi
[ -x build/host/console_replay ] || echo "g9 cases: build/host/console_replay is missing (make test-g9-boot builds it)"

g9_case() {  # name [harness options...]
  g9name="$1"; shift
  if [ -n "$ONLY" ] && ! echo "$g9name" | grep -qE "$ONLY"; then return; fi
  if command -v shard_take >/dev/null 2>&1 && ! shard_take; then return; fi
  cases=$((cases + 1))
  if [ -n "$DISPLAY_ACCEL" ]; then
    set -- --accel "$DISPLAY_ACCEL" --cpu host "$@"
  fi
  # timeout: a harness stuck outside its own --timeout still ends (FAIL).
  if ! timeout 180 python3 -u "$G9HARNESS" --name "$g9name" --img "$G9IMG" --machine "virt,gic-version=3" \
       --goldens "$G9DIR/goldens" ${G9OUT:+--out "$G9OUT"} "$@"; then
    fails=$((fails + 1))
  fi
}

G9PR='c2o:/$ '
G9GPU="--device virtio-gpu-device --device virtio-keyboard-device"
G9CTRLC="$(printf '\003')"

# One window: a program without privileges draws it, the server shows it. The
# frame equals the host replay's golden; then the console is back.
g9_case g9-first $G9GPU \
  --at "C2O shell.|1|type|desk -i \"wintest first\"\r" --at "$G9PR|2|dump|g9-first-after" --at "$G9PR|2|type|exit\r" \
  --expect "c2o: user: wintest: done" --expect " frames, compose " --expect "c2o: user: desk: ended" \
  --expect "all pages back"
# The same on ramfb, which has no device that takes rectangles.
g9_case g9-first-ramfb --device ramfb --append "c2o.display=1280x800" \
  --at "C2O shell.|1|type|desk -i \"wintest first\"\r" --at "$G9PR|2|dump|g9-first-ramfb-after" \
  --at "$G9PR|2|type|exit\r" \
  --expect "c2o: display: ramfb 1280x800" --expect "c2o: user: wintest: done" --expect "c2o: user: desk: ended" \
  --expect "all pages back"
# Three programs' windows over each other: one lets what is below through, one is
# shown larger than its picture. Then one is raised, one moved, one changed in
# part, and one goes. Every frame equals the host's.
g9_case g9-three $G9GPU --smp 2 \
  --at "C2O shell.|1|type|desk -i \"wintest three\"\r" --at "$G9PR|2|dump|g9-three-after" --at "$G9PR|2|type|exit\r" \
  --expect "c2o: display: frame done g9-three-close" --expect "c2o: user: wintest: done" \
  --expect "c2o: user: desk: ended" --expect "all pages back"
# The pace: 120 frames, each FRAME answered once and in order, and three commits
# at once give one frame. Then the same with a thread that never rests on every
# CPU: the server's is urgent. (Under emulation nothing is said about times.)
g9_case g9-pace $G9GPU --smp 2 \
  --at "C2O shell.|1|type|desk \"wintest pace\"\r" --at "$G9PR|2|type|exit\r" \
  --expect "c2o: user: wintest: 120 frames, each told once and in order ok" --expect " frames, compose " \
  --expect "c2o: user: desk: ended" --expect "all pages back"
g9_case g9-hog $G9GPU --smp 2 \
  --at "C2O shell.|1|type|desk \"wintest pace 2\"\r" --at "$G9PR|2|type|exit\r" \
  --expect "c2o: user: wintest: 120 frames, each told once and in order ok" --expect " frames, compose " \
  --expect "c2o: user: desk: ended" --expect "all pages back"
# Every way to end: winhello until Ctrl-C; then the program, the server and
# desk killed and desk asked to end, three times each. Each time the screen is
# free, nobody is left, and at the end every page is back. Once more desk is
# asked with a program that ignores it and a server that is stuck. The server isn't
# ended by Ctrl-C itself but by desk, in order: so it prints its line.
g9_case g9-after $G9GPU --smp 4 \
  --at "C2O shell.|1|type|desk winhello\r" --at "winhello: on the screen|1|frame|g9-first" \
  --at "winhello: on the screen|1|type|$G9CTRLC" --at "$G9PR|2|dump|g9-hello-after" \
  --at "$G9PR|2|type|wintest ends\r" --at "$G9PR|3|dump|g9-after" --at "$G9PR|3|type|exit\r" \
  --expect " frames, compose " --expect "c2o: user: desk: ended by a signal" \
  --expect "c2o: user: wintest: the program killed: all gone ok" \
  --expect "c2o: user: wintest: the server killed: all gone ok" \
  --expect "c2o: user: wintest: desk killed: all gone ok" \
  --expect "c2o: user: wintest: desk asked to end: all gone ok" \
  --expect "c2o: user: wintest: desk asked to end, nobody listens: all gone ok" \
  --expect "all pages back"
# Who may do what: the program can't open the screen or a keyboard, can't have
# an urgent thread, can't end the server, got no descriptor it wasn't meant to
# have, and can't read what is typed (this one runs without -i). The server has
# URGENT and nothing else, and doesn't start with a log it could read. Without a server, or with the
# screen taken away, the programs say so.
g9_case g9-nopriv $G9GPU --smp 2 \
  --at "C2O shell.|1|type|desk \"wintest nopriv\"\r" --at "$G9PR|2|type|winhello\r" \
  --at "$G9PR|3|type|winserver\r" --at "$G9PR|4|type|desk nothing\r" --at "$G9PR|5|type|exit\r" \
  --expect "c2o: user: wintest: no privileges ok" --expect "c2o: user: wintest: done" \
  --expect "winhello: there is no window server" --expect "winserver: start it with desk" \
  --expect "desk: can't start nothing (-5)" --expect "all pages back"

# Programs that misbehave (G9.2), next to one that goes on showing its window:
# that has to come back in time all along, and its frame has to be the golden
# one. They have an image of their own with /bin/winbad in it (mk/winserver.mk).
G9BADIMG="$(dirname "$G9IMG")/g9test/c2o.img"
g9_bad() {  # name CPUs attacks...
  g9bad="$1"; g9smp="$2"; shift 2
  g9_case "$g9bad" $G9GPU --img "$G9BADIMG" --smp "$g9smp" --timeout 150 \
    --at "C2O shell.|1|type|desk -i \"winbad good\" \"winbad bad $*\"\r" --at "winbad: bad: done|1|type|\r" \
    --at "$G9PR|2|dump|$g9bad-after" --at "$G9PR|2|type|exit\r" \
    --expect "c2o: user: winbad: bad: done, $# attacks" --expect "c2o: user: winbad: good: done" \
    --expect " frames, compose " --expect "c2o: user: desk: ended" --expect "all pages back"
}
g9_bad g9-bad-garbage 2 garbage huge
g9_bad g9-bad-flood 2 flood hang pixels
g9_bad g9-bad-fds 1 fds
g9_bad g9-bad-kill 4 kill forkhold hoard

if [ $g9standalone = 1 ]; then
  echo "g9 boot tests: $cases cases, $fails failed"
  [ $fails = 0 ]
fi
