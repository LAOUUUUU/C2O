# Windows track boot cases (W1, W2): the Windows Support pack installed
# with hub, then our ARM64 test programs (and, since W2, their DLLs) run
# from the shell. Sourced by
# tests/boot/run.sh (run_case, INPUT, APPEND as there). The pack and the
# programs are in the initial file system: /share/packs/windows-support.c2pack
# /share/win/w1/ and /share/win/w2/ (DLLs beside their programs, one in
# w2/sub/). Our own code.
W1=/share/win/w1
W2=/share/win/w2
# run.sh removes its log folder before sourcing cases.d: make our own and
# remove it at the end.
OUT=$(mktemp -d)
# run_case types INPUT ten times over 4 seconds (so a slow boot loses
# nothing); the console echoes every copy. Under HVF the programs would
# already be printing, and the echo lands inside their lines: sleep first,
# so all typing is over before anything prints.
win_input() {  # commands... -> INPUT that installs the pack, runs them, removes it, exits
  INPUT=$(printf 'sleep 4500\rhub install /share/packs/windows-support.c2pack\r'; for c in "$@"; do printf '%s\r' "$c"; done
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
win_input "$W1/w1-hello.exe" "$W1/w1-exit.exe" "$W1/w1-tls.exe" "$W1/w1-tlsbig.exe" "$W1/w1-x18.exe" "$W1/w1-stack.exe"
run_case win-run "virt,gic-version=3" 4 \
  "hub: installed /share/packs/windows-support.c2pack" \
  "win: hello from an ARM64 .exe" \
  "win: exit with 0xC0000005" \
  "sh: $W1/w1-exit.exe: exited with 5" \
  "win: tls ok" \
  "win: tlsbig ok" \
  "win: x18 ok" \
  "win: stack ok" \
  "hub: removed windows-support" \
  "$WIN_PAGES"
# Moved images, the call table, the process parameters.
win_input "$W1/w1-reloc-nt.exe" "$W1/w1-reloc-zero.exe" "$W1/w1-calls.exe one \"two three\" \"\" a\\\\b"
run_case win-calls "virt,gic-version=3" 4 \
  "win: reloc ok, base kept, ntdll moved" \
  "win: reloc ok, base moved, ntdll kept" \
  "win: image [$W1/w1-calls.exe]" \
  "win: cmdline [$W1/w1-calls.exe one \"two three\" \"\" a\\\\b]" \
  "win: calls ok" \
  "sh: $W1/w1-calls.exe: exited with 42" \
  "hub: removed windows-support" \
  "$WIN_PAGES"
# And what must not appear: a write whose status block is bad.
if [ -f "$OUT/win-calls.log" ] && grep -qF "written despite a bad iosb" "$OUT/win-calls.log"; then
  echo "FAIL win-calls: a write with a bad status block reached the console"; fails=$((fails + 1))
fi
win_input "$W1/w1-hello.exe" "$W1/w1-tls.exe" "$W1/w1-x18.exe" "$W1/w1-stack.exe"
run_case win-run-1cpu "virt,gic-version=3" 1 \
  "win: hello from an ARM64 .exe" \
  "win: tls ok" \
  "win: x18 ok" \
  "win: stack ok" \
  "$WIN_PAGES"

# Programs that call the kernel themselves are killed; a bystander isn't.
win_input "$W1/w1-gate-nt.exe" "$W1/w1-gate-high.exe" "$W1/w1-gate-native.exe" "$W1/w1-hello.exe"
run_case win-gate "virt,gic-version=3" 4 \
  "win: gate: calling the kernel directly" \
  "sh: $W1/w1-gate-nt.exe: killed (wrong system call gate)" \
  "sh: $W1/w1-gate-high.exe: killed (wrong system call gate)" \
  "sh: $W1/w1-gate-native.exe: killed (wrong system call gate)" \
  "win: hello from an ARM64 .exe" \
  "$WIN_PAGES"

# Damaged images are refused by the kernel; a program importing what isn't
# there is ended by ntdll (since W2, which binds imports) before main;
# before the pack is installed (and after it is removed) no .exe is a
# program at all.
INPUT=$(printf '%s\r' "sleep 4500" "$W1/w1-hello.exe" "hub install /share/packs/windows-support.c2pack" \
  "$W1/bad-trunc.exe" "$W1/bad-wx.exe" "$W1/bad-x64.exe" "$W1/bad-reloc.exe" "$W1/bad-dll.exe" "$W1/bad-sym.exe" "$W1/bad-noreloc.exe" "$W1/w1-hello.exe" \
  "hub remove windows-support" "$W1/w1-hello.exe" "exit")
run_case win-bad "virt,gic-version=3" 4 \
  "sh: $W1/w1-hello.exe: not a program C2O can run" \
  "sh: $W1/bad-trunc.exe: not a program C2O can run" \
  "sh: $W1/bad-wx.exe: not a program C2O can run" \
  "sh: $W1/bad-x64.exe: not a program C2O can run" \
  "sh: $W1/bad-reloc.exe: not a program C2O can run" \
  "ntdll: $W1/bad-dll.exe: ntxyz.dll: DLL not found (0xC0000135)" \
  "sh: $W1/bad-dll.exe: exited with 53" \
  "ntdll: $W1/bad-sym.exe: ntdll.dll!NtWriteFilx: no such entry point (0xC0000139)" \
  "sh: $W1/bad-sym.exe: exited with 57" \
  "sh: $W1/bad-noreloc.exe: not a program C2O can run" \
  "win: hello from an ARM64 .exe" \
  "hub: removed windows-support" \
  "$WIN_PAGES"
# ---- W2: DLLs ----
# Lines must appear in this order in a case's log (DllMain order).
win_order() {  # case, lines...
  c="$1"; shift
  [ -f "$OUT/$c.log" ] || return 0
  prev=0
  for l in "$@"; do
    n=$(grep -nF -- "$l" "$OUT/$c.log" | head -1 | cut -d: -f1)
    if [ -z "$n" ] || [ "$n" -le "$prev" ]; then
      echo "FAIL $c: \"$l\" out of order"; fails=$((fails + 1)); return
    fi
    prev=$n
  done
}
# Start-up DLLs: a diamond attached dependencies first, static TLS in a
# DLL, forwarders (name, ordinal, two hops, to an API set), an API set
# import, a DLL moved off the program's base, delay-loading.
win_input "$W2/w2-load.exe" "$W2/w2-fwd.exe" "$W2/w2-apiset.exe" "$W2/w2-base.exe" "$W2/w2-delay.exe"
run_case win-dll "virt,gic-version=3" 4 \
  "win: dll w2d attach static" \
  "win: tls-callback w2tls attach static" \
  "win: load a=38 ord=5 counter=40 tls=77,78 etls=11" \
  "win: modules w2-load.exe ntdll.dll" \
  "win: load ok" \
  "win: dll w2d detach exit" \
  "win: fwd ok" \
  "win: dll w2e attach static" \
  "win: apiset ok" \
  "win: dll w2-apihost attach static" \
  "win: base ok, dll moved" \
  "win: delay before (not loaded)" \
  "win: dll w2d attach dynamic" \
  "win: delay ok" \
  "hub: removed windows-support" \
  "$WIN_PAGES"
win_order win-dll "win: dll w2d attach static" "win: dll w2b attach static" "win: dll w2c attach static" \
  "win: dll w2a attach static" "win: tls-callback w2tls attach static" "win: dll w2tls attach static" \
  "win: load ok" "win: dll w2tls detach exit" "win: tls-callback w2tls detach static" "win: dll w2a detach exit" \
  "win: dll w2c detach exit" "win: dll w2b detach exit" "win: dll w2d detach exit" "win: fwd ok"
win_order win-dll "win: delay before (not loaded)" "win: dll w2d attach dynamic" "win: delay ok"
win_input "$W2/w2-load.exe" "$W2/w2-delay.exe"
run_case win-dll-1cpu "virt,gic-version=3" 1 \
  "win: load ok" \
  "win: delay ok" \
  "$WIN_PAGES"

# Loading at run time, and VirtualAlloc-style memory.
win_input "$W2/w2-dyn.exe" "$W2/w2-vm.exe"
run_case win-dyn "virt,gic-version=3" 4 \
  "win: dyn load b" \
  "win: dll w2d attach dynamic" \
  "win: dll w2b attach dynamic" \
  "win: dyn unload b twice" \
  "win: dll w2b detach free" \
  "win: dll w2fail attach dynamic" \
  "win: dll w2fail detach free" \
  "win: dll w2tls2 attach dynamic" \
  "win: dll w2sub attach dynamic" \
  "win: dll w2cyc1 attach dynamic" \
  "win: tls-callback w2tls attach dynamic" \
  "win: dll w2nest attach dynamic" \
  "win: dyn ok" \
  "win: vm ok" \
  "$WIN_PAGES"
win_order win-dyn "win: dll w2d attach dynamic" "win: dll w2b attach dynamic" "win: dyn unload b once" \
  "win: dyn unload b twice" "win: dll w2b detach free" "win: dll w2d detach free" "win: dll w2fail attach dynamic" \
  "win: dll w2fail detach free" "win: dyn ok"
win_order win-dyn "win: tls-callback w2tls attach dynamic" "win: dll w2tls attach dynamic" "win: dll w2nest attach dynamic" \
  "win: dyn ok"
# Unloading once must not detach (the count was two).
if [ -f "$OUT/win-dyn.log" ] && sed -n '/dyn unload b once/,/dyn unload b twice/p' "$OUT/win-dyn.log" | grep -q "detach"; then
  echo "FAIL win-dyn: detached while still loaded"; fails=$((fails + 1))
fi

# Imports that can't be satisfied: ntdll names what is missing and ends
# the program with Windows' status (the shell sees its low byte) before
# main; a delay-load failing only at its first call.
win_input "$W2/w2-missdll.exe" "$W2/w2-misssym.exe" "$W2/w2-missord.exe" "$W2/w2-initfail.exe" "$W2/w2-baddll.exe" \
  "$W2/w2-apimiss.exe" "$W2/w2-delaymiss.exe" "$W1/w1-hello.exe"
run_case win-dll-bad "virt,gic-version=3" 4 \
  "ntdll: $W2/w2-missdll.exe: w2missing.dll: DLL not found (0xC0000135)" \
  "sh: $W2/w2-missdll.exe: exited with 53" \
  "ntdll: $W2/w2-misssym.exe: w2d.dll!d_nope: no such entry point (0xC0000139)" \
  "sh: $W2/w2-misssym.exe: exited with 57" \
  "ntdll: $W2/w2-missord.exe: w2d.dll!#99: no such ordinal (0xC0000138)" \
  "sh: $W2/w2-missord.exe: exited with 56" \
  "win: dll w2fail attach static" \
  "ntdll: $W2/w2-initfail.exe: w2fail.dll: its DllMain failed (0xC0000142)" \
  "sh: $W2/w2-initfail.exe: exited with 66" \
  "ntdll: $W2/w2-baddll.exe: w2bad.dll: not a valid ARM64 DLL (0xC000007B)" \
  "sh: $W2/w2-baddll.exe: exited with 123" \
  "ntdll: $W2/w2-apimiss.exe: ext-c2o-nothere-l1-1-0.dll: DLL not found (0xC0000135)" \
  "sh: $W2/w2-apimiss.exe: exited with 53" \
  "win: delaymiss before" \
  "ntdll: $W2/w2-delaymiss.exe: w2missing.dll: DLL not found (0xC0000135)" \
  "sh: $W2/w2-delaymiss.exe: exited with 53" \
  "win: hello from an ARM64 .exe" \
  "$WIN_PAGES"
for l in "win: imports FAIL" "win: delaymiss FAIL"; do
  if [ -f "$OUT/win-dll-bad.log" ] && grep -qF "$l" "$OUT/win-dll-bad.log"; then
    echo "FAIL win-dll-bad: $l"; fails=$((fails + 1))
  fi
done

INPUT="$EXIT"
rm -rf "$OUT"
