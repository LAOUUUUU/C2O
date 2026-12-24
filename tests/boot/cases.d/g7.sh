# G7 boot cases: /bin/textdemo puts text on the screen (c2o-text,
# docs/modules/text.md). Sourced by tests/boot/run.sh after its own cases, or
# run alone: sh tests/boot/cases.d/g7.sh build/c2o.img
# Uses the display harness (tests/boot/display/harness.py). g7-textdemo draws
# with the small fonts the build makes itself (/share/testfonts, development
# builds) and compares the screen with tests/boot/g7/goldens (the host
# replay's frame). g7-real does the same with Inter and JetBrains Mono when
# the image was built with FONT_DIR=<folder>, and is skipped otherwise.
# ONLY=regex runs the matching cases; DISPLAY_ACCEL=hvf runs them under
# Apple's hypervisor.
G7IMG="${IMG:-$1}"
G7HERE="$(dirname "$0")"
[ -f "$G7HERE/../display/harness.py" ] || G7HERE="tests/boot/cases.d"
G7HARNESS="$G7HERE/../display/harness.py"
G7DIR="$G7HERE/../g7"
G7STAMP="$(dirname "$G7IMG")/gen/fonts.stamp"
g7standalone=0
if ! command -v run_case >/dev/null 2>&1; then
  g7standalone=1
  cases=0
  fails=0
fi
[ -x build/host/console_replay ] || echo "g7 cases: build/host/console_replay is missing (make test-g7-boot builds it)"

g7_case() {  # name goldens [harness options...]
  g7name="$1"; g7goldens="$2"; shift 2
  if [ -n "$ONLY" ] && ! echo "$g7name" | grep -qE "$ONLY"; then return; fi
  if command -v shard_take >/dev/null 2>&1 && ! shard_take; then return; fi
  cases=$((cases + 1))
  if [ -n "$DISPLAY_ACCEL" ]; then
    set -- --accel "$DISPLAY_ACCEL" --cpu host "$@"
  fi
  # timeout: a harness stuck outside its own --timeout still ends (FAIL).
  if ! timeout 180 python3 -u "$G7HARNESS" --name "$g7name" --img "$G7IMG" --machine "virt,gic-version=3" \
       --smp 2 --goldens "$g7goldens" --device virtio-gpu-device --device virtio-keyboard-device "$@"; then
    fails=$((fails + 1))
  fi
}

G7PR='c2o:/$ '
G7FONTS="/share/testfonts/ui.ttf /share/testfonts/mono.ttf"

# The page with the test fonts: the frame equals the host replay's golden,
# and the console is back once the program ends.
g7_case g7-textdemo "$G7DIR/goldens" \
  --at "C2O shell.|1|type|textdemo -t $G7FONTS\r" --at "$G7PR|2|dump|g7-textdemo-after" --at "$G7PR|2|type|exit\r" \
  --expect "c2o: user: textdemo: glyph cache " --expect "c2o: user: textdemo: done" --expect "all pages back"
# Interactive: it waits, Esc ends it, the console is back.
g7_case g7-esc "$G7DIR/goldens" --script "$G7DIR/esc.script" \
  --at "C2O shell.|1|type|textdemo $G7FONTS\r" --at "Esc ends|1|keys|esc" \
  --at "$G7PR|2|dump|g7-esc-after" --at "$G7PR|2|type|exit\r" \
  --expect "c2o: user: textdemo: on 1280x800; Esc ends" --expect "c2o: user: textdemo: Esc, ending" \
  --expect "all pages back"
# A host resize while it shows: it maps the new buffer, lays the page out again
# for the new size and draws it (the frame equals the host replay's golden at
# 1024x768); after Esc the console is back at that size.
g7_case g7-resize "$G7DIR/goldens" --vnc --script "$G7DIR/esc.script" \
  --at "C2O shell.|1|type|textdemo $G7FONTS\r" --at "Esc ends|1|vnc|1024x768" \
  --at "c2o: user: textdemo: the screen is now 1024x768|1|frame|textdemo-1024x768" \
  --at "c2o: user: textdemo: the screen is now 1024x768|1|keys|esc" \
  --at "$G7PR|2|dump|g7-resize-after" --at "$G7PR|2|type|exit\r" \
  --expect "c2o: user: textdemo: Esc, ending" --expect "all pages back"
# A resize before the first flush (-w waits for one there): the flush is stale,
# and the program takes the new buffer instead of failing.
g7_case g7-resize-early "$G7DIR/goldens" --vnc --script "$G7DIR/esc.script" \
  --at "C2O shell.|1|type|textdemo -w $G7FONTS\r" --at "c2o: user: textdemo: mapped|1|vnc|1024x768" \
  --at "c2o: user: textdemo: mapped|1|type|\r" \
  --at "c2o: user: textdemo: the screen is now 1024x768|1|frame|textdemo-1024x768" \
  --at "Esc ends|1|keys|esc" --at "$G7PR|2|dump|g7-resize-early-after" --at "$G7PR|2|type|exit\r" \
  --expect "c2o: user: textdemo: Esc, ending" --expect "all pages back"
if [ -s "$G7STAMP" ]; then
  # The image holds the real fonts: the screen equals the host's frame of them.
  g7_case g7-real "$(dirname "$G7IMG")/host/g7/real-goldens" \
    --at "C2O shell.|1|type|textdemo -t\r" --at "$G7PR|2|dump|g7-real-after" --at "$G7PR|2|type|exit\r" \
    --expect "c2o: user: textdemo: done" --expect "all pages back"
else
  echo "skip g7-real: the image has no fonts (build with FONT_DIR=<folder>)"
  # Without them the program says which files it lacks.
  g7_case g7-nofonts "$G7DIR/goldens" \
    --at "C2O shell.|1|type|textdemo\r" --at "$G7PR|2|type|exit\r" \
    --expect "textdemo: missing /share/fonts/InterVariable.ttf" \
    --expect "textdemo: missing /share/fonts/JetBrainsMono[wght].ttf" --expect "all pages back"
fi

if [ $g7standalone = 1 ]; then
  echo "g7 boot tests: $cases cases, $fails failed"
  [ $fails = 0 ]
fi
