# Windows track boot cases (W1): the Windows Support pack installed with
# hub, then our ARM64 test programs run from the shell. Sourced by
# tests/boot/run.sh (run_case, INPUT, APPEND as there). The pack and the
# programs are in the initial file system: /share/packs/windows-support.c2pack
# and /win/w1/. Our own code.
W1=/win/w1
# run.sh removes its log folder before sourcing cases.d: make our own and
# remove it at the end.
OUT=$(mktemp -d)
win_input() {  # commands... -> INPUT that installs the pack, runs them, removes it, exits
  INPUT=$(printf 'hub install /share/packs/windows-support.c2pack\r'; for c in "$@"; do printf '%s\r' "$c"; done
          printf 'hub remove windows-support\rexit\r')
}

# Page accounting: installing and removing any pack keeps a few pages for
# good (the module window's tables, made on first use). Measure that once;
# every case below must end with the same count, so programs that ran
# gave back everything (their address spaces, the PEB block, ntdll's copy
# and the personality's data).
win_input
run_case win-base "virt,gic-version=3" 4 \
  "hub: installed /share/packs/windows-support.c2pack" \
  "hub: removed windows-support" \
  "c2o: init: ended with status 0"
WIN_PAGES=$(grep -o "c2o: init: ended with status 0, .*" "$OUT/win-base.log" 2>/dev/null | tr -d '\r')
WIN_PAGES=${WIN_PAGES:-c2o: init: ended with status 0}   # win-base skipped (ONLY=...)

APPEND=""
win_input "$W1/w1-hello.exe" "$W1/w1-exit.exe" "$W1/w1-tls.exe" "$W1/w1-x18.exe" "$W1/w1-stack.exe" \
  "$W1/w1-reloc-nt.exe" "$W1/w1-reloc-zero.exe"
run_case win-run "virt,gic-version=3" 4 \
  "hub: installed /share/packs/windows-support.c2pack" \
  "win: hello from an ARM64 .exe" \
  "win: exit with 0xC0000005" \
  "sh: $W1/w1-exit.exe: exited with 5" \
  "win: tls ok" \
  "win: x18 ok" \
  "win: stack ok" \
  "win: reloc ok, base kept" \
  "win: reloc ok, base moved" \
  "hub: removed windows-support" \
  "$WIN_PAGES"
run_case win-run-1cpu "virt,gic-version=3" 1 \
  "win: hello from an ARM64 .exe" \
  "win: tls ok" \
  "win: x18 ok" \
  "win: stack ok" \
  "$WIN_PAGES"

# Programs that call the kernel themselves are killed; a bystander isn't.
win_input "$W1/w1-gate-nt.exe" "$W1/w1-gate-native.exe" "$W1/w1-hello.exe"
run_case win-gate "virt,gic-version=3" 4 \
  "win: gate: calling the kernel directly" \
  "sh: $W1/w1-gate-nt.exe: killed (wrong system call gate)" \
  "sh: $W1/w1-gate-native.exe: killed (wrong system call gate)" \
  "win: hello from an ARM64 .exe" \
  "$WIN_PAGES"

# Damaged images are refused; before the pack is installed (and after it is
# removed) no .exe is a program at all.
INPUT=$(printf '%s\r' "$W1/w1-hello.exe" "hub install /share/packs/windows-support.c2pack" \
  "$W1/bad-trunc.exe" "$W1/bad-wx.exe" "$W1/bad-x64.exe" "$W1/bad-reloc.exe" "$W1/w1-hello.exe" \
  "hub remove windows-support" "$W1/w1-hello.exe" "exit")
run_case win-bad "virt,gic-version=3" 4 \
  "sh: $W1/w1-hello.exe: not a program C2O can run" \
  "sh: $W1/bad-trunc.exe: not a program C2O can run" \
  "sh: $W1/bad-wx.exe: not a program C2O can run" \
  "sh: $W1/bad-x64.exe: not a program C2O can run" \
  "sh: $W1/bad-reloc.exe: not a program C2O can run" \
  "win: hello from an ARM64 .exe" \
  "hub: removed windows-support" \
  "$WIN_PAGES"
INPUT="$EXIT"
rm -rf "$OUT"
