#!/bin/sh
# Boot tests: boot c2o.img in QEMU (emulated) and check the serial output.
# Usage: tests/boot/run.sh build/c2o.img   (ONLY=regex: only matching cases;
# SHARD=i/n: only every n-th case starting at case i, counting from 0, so
# CI can split the suite over n machines)
# Each case must print every expected line, power off by itself (QEMU exits
# 0 before the timeout) and never print PANIC or EXCEPTION.
IMG="$1"
[ -f "$IMG" ] || { echo "no image: $IMG"; exit 2; }
OUT=$(mktemp -d)
# Disk images live here: gone also when the run is stopped (40 stopped runs
# had left 2.3 GB).
trap 'rm -rf "$OUT"' EXIT
trap 'exit 130' INT TERM HUP
fails=0
cases=0
seen=0
shard="${SHARD:-0/1}"   # unset or empty: one shard, every case
case "$shard" in
  */*) shard_i=${shard%/*}; shard_n=${shard#*/} ;;
  *) echo "SHARD must look like i/n"; exit 2 ;;
esac
# shard_take: true when the next case belongs to this shard (SHARD=i/n).
# The case scripts in cases.d use it too.
shard_take() { seen=$((seen + 1)); [ $(((seen - 1) % shard_n)) = "$shard_i" ]; }

CPU=cortex-a76
APPEND=""
INPUT=""
# With no c2o.test= the kernel starts /bin/sh as init; typing "exit" ends
# it and the kernel powers off.
EXIT=$(printf 'exit\r')
MEM=512M
LIMIT=20
EXPECT_FAULT=0
DTB=""   # K8: a device tree file instead of QEMU's own (cases.d/k8-memory.sh)
QEMU_EXTRA=""   # K10: more QEMU arguments, e.g. "-device virtio-rng-device" (cases.d/k10.sh)
# machine_ok NAME MACHINE: false, with a skip line, when this QEMU can't make
# the machine. Older ones (10.2, CI's) have no "msi" property on virt.
qemu_msi=""
machine_ok() {
  case "$2" in *,msi=*) ;; *) return 0 ;; esac
  if [ -z "$qemu_msi" ]; then
    qemu_msi=no
    qemu-system-aarch64 -machine virt,help 2>/dev/null | grep -qE '^ *msi=' && qemu_msi=yes
  fi
  [ $qemu_msi = yes ] || { echo "skip $1: this QEMU has no msi= machine option"; return 1; }
}
# For keys that must arrive at one moment (Ctrl-C while a program runs).
# STEPS has lines "text|keys": the keys (printf escapes: \r, \003) are typed
# when the text has come out. The text must be the guest's own, not what the
# terminal echoes of the keys.
STEPS=""
type_steps() {  # log, tenths of a second to wait in all
  left=$2   # each round is 0.2 s
  printf '%s\n' "$STEPS" | while IFS='|' read -r text keys; do
    [ -n "$text" ] || continue
    until grep -qF -- "$text" "$1"; do
      left=$((left - 1)); [ $left -gt 0 ] || return 0
      sleep 0.2
    done
    printf "$keys" 2>/dev/null || return 0
  done
}
run_case() {  # name, machine options, smp, expected lines...
  name="$1"; machine="$2"; smp="$3"; shift 3
  # ONLY=regex runs just the matching cases (mutation checks).
  if [ -n "$ONLY" ] && ! echo "$name" | grep -qE "$ONLY"; then return; fi
  shard_take || return 0
  # BOOT_MAX_SMP=N skips cases with more CPUs (CI: 8 emulated CPUs on a 4-core
  # runner don't finish; the Mac runs them all).
  if [ -n "$BOOT_MAX_SMP" ] && [ "$smp" -gt "$BOOT_MAX_SMP" ]; then echo "skip $name: $smp CPUs (BOOT_MAX_SMP=$BOOT_MAX_SMP)"; return 0; fi
  machine_ok "$name" "$machine" || return 0
  cases=$((cases + 1))
  log="$OUT/$name.log"
  # BOOT_SLOW=N stretches every limit N times (CI: emulated CPUs, far slower than an M3).
  # LIMIT: seconds, for a case that needs longer (cases.d/net.sh).
  limit=$((LIMIT * ${BOOT_SLOW:-1})); [ $EXPECT_FAULT = 1 ] && limit=$((6 * ${BOOT_SLOW:-1}))
  # Input is typed repeatedly for a few seconds, so it can't be lost if
  # it arrives before the UART is set up.
  # STEPS types each line's keys once, when its text is in the log (below).
  : >"$log"
  { if [ -n "$STEPS" ]; then type_steps "$log" $((limit * 5));
    elif [ -n "$INPUT" ]; then for i in 1 2 3 4 5 6 7 8 9 10; do sleep 0.4; printf '%s' "$INPUT" 2>/dev/null || break; done; fi; } | \
  timeout $limit qemu-system-aarch64 -machine "$machine" -cpu "$CPU" -smp "$smp" -m "$MEM" \
    -nographic -monitor none -serial stdio -nic none -kernel "$IMG" ${APPEND:+-append "$APPEND"} ${DTB:+-dtb "$DTB"} $QEMU_EXTRA >"$log" 2>&1
  status=$?
  ok=1
  if [ $EXPECT_FAULT = 0 ] && [ $status -ne 0 ]; then echo "FAIL $name: qemu exit $status (124 = timed out, no power-off)"; ok=0; fi
  for want in "$@"; do
    if ! grep -qF -- "$want" "$log"; then echo "FAIL $name: missing \"$want\""; ok=0; fi
  done
  if [ $EXPECT_FAULT = 0 ] && grep -qE "PANIC|EXCEPTION" "$log"; then echo "FAIL $name: kernel reported a problem"; ok=0; fi
  if grep -q "c2o: user: .*FAIL" "$log"; then echo "FAIL $name: a user program failed a check"; ok=0; fi
  if [ $ok = 1 ]; then echo "ok   $name"; else fails=$((fails + 1)); sed 's/^/     | /' "$log"; fi
}

INPUT="$EXIT"
run_case el1 "virt,gic-version=3" 4 \
  "Hello from C2O" \
  "c2o: entered at EL1, running at EL1" \
  "c2o: cpu id" \
  "c2o: console pl011 at 0x0000000009000000 (from the device tree)" \
  "c2o: memory: 512 MiB RAM" \
  "c2o: pmm ok" \
  "c2o: kernel at 0xffff000040200000" \
  "c2o: mmu: kernel tables on" \
  "c2o: c++ constructors ran, 4 drivers registered" \
  "c2o: gicv3: distributor 0x0000000008000000, 288 interrupt lines" \
  "c2o: gicv3: cpu 0 redistributor 0x00000000080a0000" \
  "c2o: psci 1.1 (hvc)" \
  "c2o: timer ok" \
  "c2o: sched: on (20 ms slices)" \
  "c2o: smp: cpu 3 up (mpidr 0x3)" \
  "c2o: smp: 4 cpus online" \
  "c2o: vfs: ramfs at /, " \
  "entries from the initfs" \
  "of the kernel image given back" \
  "devfs at /dev" \
  "c2o: init: /bin/sh started (pid 1)" \
  "C2O shell. Type help for the commands." \
  "c2o:/$ " \
  "c2o: init: ended with status 0, 0 orphans reaped, all pages back" \
  "c2o: powering off (psci hvc)"

run_case el2-drop "virt,gic-version=3,virtualization=on" 4 \
  "Hello from C2O" \
  "c2o: entered at EL2, running at EL1" \
  "c2o: timer ok" \
  "c2o: smp: 4 cpus online" \
  "c2o: powering off (psci smc)"

run_case one-cpu "virt,gic-version=3" 1 \
  "Hello from C2O" \
  "c2o: smp: 1 cpu online" \
  "c2o: powering off (psci hvc)"

# -cpu max has VHE, PAuth, SVE, SME and HCX: EL2 state the drop must reset.
CPU=max
run_case el2-max "virt,gic-version=3,virtualization=on" 2 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: cpu id" \
  "c2o: timer ok" \
  "c2o: smp: 2 cpus online" \
  "c2o: init: ended with status 0" \
  "c2o: powering off (psci smc)"
CPU=cortex-a76
INPUT=""

# A deliberate fault must be reported, not hang silently.
APPEND="c2o.test=brk" EXPECT_FAULT=1
run_case fault-report "virt,gic-version=3" 1 \
  "c2o: test: brk" \
  "C2O EXCEPTION: sync from EL1h" \
  "ESR 0x00000000f20003e8"
APPEND="c2o.test=udf"
run_case fault-udf "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "unknown reason (undefined instruction)"

APPEND="c2o.test=abort"
run_case fault-abort "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort" \
  "FAR 0x0000ff0000000000"
APPEND="c2o.test=null"
run_case fault-null "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (read" \
  "FAR 0x0000000000000000"

APPEND="c2o.test=wx-text"
run_case wx-text "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (write"

APPEND="c2o.test=wx-rodata"
run_case wx-rodata "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (write"

APPEND="c2o.test=wx-data"
run_case wx-data "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "instruction abort"

# K7: a loaded module's text and rodata can't be written, its data can't run.
APPEND="c2o.test=module-wx-text"
run_case module-wx-text "virt,gic-version=3" 1 \
  "c2o: test: module-wx-text" \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (write" \
  "FAR 0xffff6000000"
APPEND="c2o.test=module-wx-rodata"
run_case module-wx-rodata "virt,gic-version=3" 1 \
  "c2o: test: module-wx-rodata" \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (write" \
  "FAR 0xffff6000000"
APPEND="c2o.test=module-wx-data"
run_case module-wx-data "virt,gic-version=3" 1 \
  "c2o: test: module-wx-data" \
  "C2O EXCEPTION: sync from EL1h" \
  "instruction abort" \
  "FAR 0xffff6000000"

APPEND="c2o.test=stack-guard"
run_case stack-guard "virt,gic-version=3" 1 \
  "C2O EXCEPTION: sync from EL1h" \
  "data abort (read"
APPEND="" EXPECT_FAULT=0

# Every general register must survive an exception round trip.
APPEND="c2o.test=frame"
run_case trap-frame "virt,gic-version=3" 1 \
  "c2o: test: trap frame ok" \
  "c2o: powering off"

# Threads on every CPU: pinned ones stay put, the rest spread out, sleep
# lasts as long as asked, joins free every stack.
APPEND="c2o.test=threads"
run_case threads "virt,gic-version=3" 4 \
  "c2o: test: sleep 50 ms took" \
  "c2o: test: threads ran on 4 of 4 cpus, 13 joined" \
  "c2o: test: unpinned threads used" \
  "c2o: test: wake ipis" \
  "c2o: test: thread stacks freed" \
  "c2o: powering off"
run_case threads-1cpu "virt,gic-version=3" 1 \
  "c2o: test: threads ran on 1 of 1 cpus, 10 joined" \
  "c2o: test: thread stacks freed" \
  "c2o: powering off"
# Threads that never give the CPU up still share it (timer preemption).
APPEND="c2o.test=preempt"
run_case preempt "virt,gic-version=3" 4 \
  "c2o: test: registers kept across preemption and yields" \
  "c2o: test: preempt ok on cpu 1" \
  "c2o: powering off"
run_case preempt-1cpu "virt,gic-version=3" 1 \
  "c2o: test: registers kept across preemption and yields" \
  "c2o: test: preempt ok on cpu 0" \
  "c2o: powering off"
# One lock and the page allocator hammered from all CPUs at once.
APPEND="c2o.test=smp-lock"
run_case smp-lock "virt,gic-version=3" 4 \
  "c2o: test: smp lock ok (80000 increments on 4 cpus)" \
  "c2o: test: smp pmm ok" \
  "c2o: powering off"
# Starting at EL2, every CPU drops to EL1 and runs threads.
APPEND="c2o.test=threads"
run_case threads-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: test: threads ran on 4 of 4 cpus, 13 joined" \
  "c2o: powering off (psci smc)"
APPEND=""

# Taking locks against their ranks panics, naming both.
APPEND="c2o.test=lock-order" EXPECT_FAULT=1
run_case lock-order "virt,gic-version=3" 4 \
  "c2o: test: lock order: taking test-low inside test-high" \
  "C2O PANIC: lock order violation: cpu 0 takes test-low (rank 1) while holding test-high (rank 2)"
# A thread overflowing its stack is reported from the exception stack.
APPEND="c2o.test=stack-overflow"
run_case stack-overflow "virt,gic-version=3" 4 \
  "c2o: test: stack overflow in a thread" \
  "C2O EXCEPTION: kernel stack overflow on cpu 1 in thread 'overflow'" \
  "bytes into the guard (first frame)" \
  "C2O EXCEPTION: sync from EL1h" \
  "C2O PANIC: unhandled exception"
APPEND="" EXPECT_FAULT=0

# A byte typed on the serial line must arrive through the GIC (SPI 33).
APPEND="c2o.test=uart-irq" INPUT=$(printf 'x\r')
run_case uart-irq "virt,gic-version=3" 1 \
  "c2o: test: uart interrupt got 'x'" \
  "c2o: powering off"
APPEND="" INPUT=""

# User processes (K5): EL0 programs loaded from ELF through the binfmt
# registry, native system calls, personalities. A process that faults or
# uses another ABI's gate is killed and reported; the kernel and the other
# processes carry on, and every page comes back.
APPEND="c2o.test=user-hello"
run_case user-hello "virt,gic-version=3" 4 \
  "c2o: proc: formats elf; personalities c2o (svc #0xc2), test (svc #0x7e)" \
  "c2o: user: hello from EL0, pid 1" \
  "c2o: test: user hello exit 0" \
  "c2o: test: user-hello: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-syscalls"
run_case user-syscalls "virt,gic-version=3" 4 \
  "c2o: user: syscalls: write" \
  "c2o: user: syscalls: stderr" \
  "c2o: user: syscalls ok" \
  "c2o: test: user syscalls ok" \
  "c2o: test: user-syscalls: all pages back (orphans reaped)" \
  "c2o: powering off"
APPEND="c2o.test=user-gate"
run_case user-gate "virt,gic-version=3" 4 \
  "killed: svc #0x80 is not the gate of its personality 'c2o' (svc #0xc2)" \
  "killed: svc #0x0 is not the gate of its personality 'c2o'" \
  "killed: svc #0x7e is not the gate of its personality 'c2o'" \
  "c2o: test: wrong gates killed only their processes" \
  "c2o: test: user-gate: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-fault"
run_case user-fault "virt,gic-version=3" 4 \
  "killed: data abort (read" \
  "address 0x0000000000000000" \
  "killed: data abort (write" \
  "killed: instruction abort (fetch" \
  "address 0xffff000040200000" \
  "killed: undefined instruction" \
  "killed: BRK instruction" \
  "killed: system register access" \
  "address 0x00007fffffeef" \
  "(stack overflow)" \
  "c2o: test: 12 user faults killed only their processes" \
  "c2o: test: user-fault: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-badptr"
run_case user-badptr "virt,gic-version=3" 4 \
  "c2o: user: bad pointers refused" \
  "c2o: test: user bad pointers refused" \
  "c2o: test: user-badptr: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-fp"
run_case user-fp "virt,gic-version=3" 4 \
  "c2o: user: fp ok (seed 1)" \
  "c2o: user: fp ok (seed 3)" \
  "c2o: test: fp state kept across switches (3 processes)" \
  "c2o: powering off"
run_case user-fp-1cpu "virt,gic-version=3" 1 \
  "c2o: user: fp ok (seed 2)" \
  "c2o: test: fp state kept across switches (3 processes)" \
  "c2o: test: user-fp: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-two"
run_case user-two "virt,gic-version=3" 4 \
  "c2o: test: 2 processes ran at once (cpus" \
  "c2o: test: user-two: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-pers"
run_case user-pers "virt,gic-version=3" 4 \
  "c2o: user: hello from the test personality" \
  "c2o: user: hello from EL0" \
  "killed: svc #0xc2 is not the gate of its personality 'test' (svc #0x7e)" \
  "killed: svc #0x7e is not the gate of its personality 'c2o'" \
  "c2o: test: two personalities side by side" \
  "c2o: powering off"
APPEND="c2o.test=user-repeat"
run_case user-repeat "virt,gic-version=3" 4 \
  "c2o: test: 30 processes in a row" \
  "c2o: test: user-repeat: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-preempt"
run_case user-preempt-1cpu "virt,gic-version=3" 1 \
  "c2o: test: a busy process was preempted" \
  "c2o: test: user-preempt: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-regs"
run_case user-regs-1cpu "virt,gic-version=3" 1 \
  "c2o: user: registers kept across system calls and preemption" \
  "c2o: test: user registers kept" \
  "c2o: test: user-regs: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-limit"
run_case user-limit "virt,gic-version=3" 4 \
  "c2o: test: process table full at 64, then ENOMEM" \
  "c2o: test: user-limit: all pages back" \
  "c2o: powering off"
# Everything at once from EL2, and on -cpu max (SVE, PAuth, ...).
APPEND="c2o.test=user-all"
run_case user-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: test: user-all ok" \
  "c2o: powering off (psci smc)"
CPU=max
run_case user-all-max "virt,gic-version=3" 2 \
  "c2o: test: user-all ok" \
  "c2o: powering off"
CPU=cortex-a76

# exec, arguments, orphans going to init (K6).
APPEND="c2o.test=user-exec"
run_case user-exec "virt,gic-version=3" 4 \
  "c2o: user: hello from EL0" \
  "c2o: user: exectest: failed execs left the program alone" \
  "c2o: user: hello from the test personality" \
  "c2o: test: exec replaced programs, kept pids, failed cleanly" \
  "c2o: test: user-exec: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-args"
run_case user-args "virt,gic-version=3" 4 \
  "c2o: user: args: 4 strings ok" \
  "c2o: user: args: 32 strings ok" \
  "c2o: test: arguments passed, limits kept" \
  "c2o: test: user-args: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-orphans"
run_case user-orphans "virt,gic-version=3" 4 \
  "c2o: user: orphan: reaped my child and its 3 orphans" \
  "c2o: test: orphans reaped by init" \
  "c2o: test: user-orphans: all pages back" \
  "c2o: powering off"

# Files (K6): the VFS from kernel threads, every file call from user
# space, console lines with edits, and the shell as init driven by typed
# commands (fed through the same path as the UART's interrupt).
APPEND="c2o.test=fs-kernel"
run_case fs-kernel "virt,gic-version=3" 4 \
  "c2o: test: a wakeup before the wait is kept" \
  "c2o: test: vfs from 4 threads at once ok" \
  "c2o: test: fs-kernel ok" \
  "c2o: test: fs-kernel: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-fs"
run_case user-fs "virt,gic-version=3" 4 \
  "c2o: user: fstest: console through open()" \
  "c2o: user: fstest ok" \
  "c2o: test: user file calls ok" \
  "c2o: test: user-fs: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=user-tty"
run_case user-tty "virt,gic-version=3" 4 \
  "c2o: user: ttytest ok" \
  "c2o: test: console lines read with edits, blocking and end of input" \
  "c2o: test: user-tty: all pages back" \
  "c2o: powering off"
SHELL_LINES='"c2o: init: /bin/sh started (pid" "shell works" "c2o:/tmp$ mkdir d" "-        6 f" "Welcome to C2O." "exectest" "sh: hello: exited with 3" "sh: reaped orphan pid" "sh: nosuch: not found" "sh: cd: /nope: no such file or directory" "c2o: init: ended with status 0, 0 orphans reaped, all pages back" "c2o: test: shell ok" "c2o: powering off"'
APPEND="c2o.test=shell"
eval run_case shell '"virt,gic-version=3"' 4 "$SHELL_LINES"
eval run_case shell-1cpu '"virt,gic-version=3"' 1 "$SHELL_LINES"
APPEND="c2o.test=fs-all"
run_case fs-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: test: fs-all ok" \
  "c2o: powering off (psci smc)"
CPU=max
run_case fs-all-max "virt,gic-version=3" 2 \
  "c2o: test: fs-all ok" \
  "c2o: powering off"
CPU=cortex-a76
APPEND=""
# K7: loadable kernel modules and signed support packs (the packs and the
# raw test module are in /share, signed with the build's key).
INPUT=""
APPEND="c2o.test=module-kernel"
run_case module-kernel "virt,gic-version=3" 4 \
  "c2o: pktest module: init, registering personality pktest (svc #0x7d)" \
  "c2o: test: module pktest loaded in the window" \
  "pktest: hello through the pack's personality" \
  "c2o: test: module refused to unload while in use" \
  "c2o: pktest module: exit after" \
  "c2o: test: module-kernel ok" \
  "c2o: test: module-kernel: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=pack-kernel"
run_case pack-kernel "virt,gic-version=3" 4 \
  "c2o: pack: /share/packs/pktest-unsigned.c2pack: not signed by a trusted key" \
  "c2o: pktest module: init refuses to load" \
  "c2o: module: 'other' isn't the module its pack names" \
  "c2o: pack: pkdep needs pktest (serial 2 or later)" \
  "c2o: test: unsigned, foreign-key, tampered, mismatched and failing packs refused" \
  "c2o: pack: installed pktest 2.0 (serial 2, 3 files, module loaded)" \
  "c2o: test: remove refused while used or needed" \
  "c2o: pack: pktest serial 1 is older than 2" \
  "c2o: test: removed packs leave no files; older serials stay refused" \
  "c2o: test: pack-kernel ok" \
  "c2o: test: pack-kernel: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=pack-shell"
run_case pack-shell "virt,gic-version=3" 4 \
  "hub: no packs installed" \
  "hub: installed /share/packs/pktest-2.c2pack" \
  "pktest 2.0 (serial 2, 3 files, kernel module loaded)" \
  "pktest: hello through the pack's personality" \
  "hub: /share/packs/pktest-unsigned.c2pack: not signed by a key this system trusts" \
  "hub: /share/packs/pktest-1.c2pack: already installed (remove it first)" \
  "hub: removed pktest" \
  "usage: hub list | hub install FILE | hub remove NAME" \
  "c2o: init: ended with status 0, 0 orphans reaped, all pages back" \
  "c2o: test: pack-shell ok" \
  "c2o: powering off"
APPEND="c2o.test=pack-stress"
run_case pack-stress "virt,gic-version=3" 4 \
  "c2o: test: pack-stress ok" \
  "c2o: test: pack-stress: all pages back"
APPEND="c2o.test=pack-all"
run_case pack-all-1cpu "virt,gic-version=3" 1 \
  "c2o: test: module-kernel ok" \
  "c2o: test: pack-kernel ok" \
  "c2o: test: pack-all ok"
run_case pack-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: test: pack-all ok" \
  "c2o: powering off (psci smc)"
CPU=max
run_case pack-all-max "virt,gic-version=3" 2 \
  "c2o: test: pack-all ok"
CPU=cortex-a76

# Personality services v2 (K8): environments and big argument blocks
# through spawnx/execx, native static PIE programs at a slide, and the
# k8test module using every hook through the service table (interpreter
# with a slide, extra pages, its own stack and registers, carry-flag
# errors, TPIDRRO = CPU, exit hooks, 32-bit exit values, the SPSR rule).
APPEND="c2o.test=user-env"
run_case user-env "virt,gic-version=3" 4 \
  "c2o: user: envtest: environment and x2 = envp ok" \
  "c2o: user: envtest: 4096 strings passed, limits kept" \
  "c2o: user: envtest: bad requests refused" \
  "c2o: user: envtest ok" \
  "c2o: test: environments, big arguments and exit values passed" \
  "c2o: test: user-env: all pages back"
APPEND="c2o.test=user-pie"
run_case user-pie "virt,gic-version=3" 4 \
  "c2o: user: pie: relocated, running at a slide" \
  "c2o: test: static PIE programs ran at a slide" \
  "c2o: test: user-pie: all pages back"
APPEND="c2o.test=k8-hooks"
run_case k8-hooks "virt,gic-version=3" 4 \
  "c2o: k8test module: services v1" \
  "c2o: k8test: interpreter at 0x20000000-" \
  "c2o: user: k8interp: started, handing over to the program" \
  "c2o: user: k8main: registers, stack and start-up block as the personality built them" \
  "c2o: user: k8main: errors come back as carry + errno" \
  "c2o: user: k8main: count, tpidrro = cpu, x18 and the spsr rule ok" \
  "c2o: user: k8main: a failed exec kept the program" \
  "why 1 data ok" \
  "why 2 data ok" \
  "c2o: k8test: unknown call 77" \
  "c2o: k8test module: exit after 11 setups, 9 thread exits; exit hooks process 8 exec 1 abort 2 (unregister 0)" \
  "why 0 data ok count 1" \
  "start address 0x000000007e000000 isn't executable" \
  "c2o: test: k8-hooks ok" \
  "c2o: user: k8main: reserve, commit, guard page growth, query, decommit through the services" \
  "c2o: test: k8-hooks: all pages back"
# K8 part b: the user VM (mmap/munmap/mprotect, pages on first touch, guard
# pages, private file mappings, RW <-> RX with the I-cache sync, bad accesses
# killed, 1 GiB mapped lazily in 512 MiB, a 6 MiB program over the old
# 4 MiB exec limit).
APPEND="c2o.test=user-vm"
run_case user-vm "virt,gic-version=3" 4 \
  "c2o: user: vmtest: anonymous memory, holes, fixed and hinted maps ok" \
  "c2o: user: vmtest: RW <-> RX 64 times, never W+X" \
  "c2o: user: vmtest: reserve, commit, decommit, guard pages, no access" \
  "c2o: user: vmtest: private file mappings, read() into fresh pages" \
  "c2o: user: vmtest: bad accesses killed, 1 GiB mapped lazily" \
  "c2o: user: bigprog: started from a file over 6 MiB" \
  "c2o: test: user-vm: all pages back"
run_case user-vm-1cpu "virt,gic-version=3" 1 \
  "c2o: user: vmtest ok" \
  "c2o: test: user-vm: all pages back"
APPEND="c2o.test=k8-all"
run_case k8-all-1cpu "virt,gic-version=3" 1 \
  "c2o: test: k8-all ok"
run_case k8-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: test: k8-all ok" \
  "c2o: powering off (psci smc)"
CPU=max
run_case k8-all-max "virt,gic-version=3" 2 \
  "c2o: test: k8-all ok"
CPU=cortex-a76
APPEND=""

# The shell over the real serial line (UART interrupts).
INPUT=$(printf 'echo "ua"rt" sh"ell\rls /bin\rexit 0\r')
run_case uart-shell "virt,gic-version=3" 2 \
  "uart shell" \
  "exectest" \
  "c2o: init: ended with status 0" \
  "c2o: powering off"

# Ctrl-C (0x03) ends the program in front. The keys are typed again and
# again, so the ones that count arrive while the program runs: hog never
# makes a system call, and its 900,000 million turns outlast the test. The
# lines typed at it are dropped with it: "exit 7" never runs.
INPUT=$(printf 'hog 900000\rexit 7\r\003exit 0\r')
run_case ctrl-c "virt,gic-version=3" 2 \
  "'hog' ended by signal 2" \
  "c2o: init: ended with status 0, 0 orphans reaped, all pages back" \
  "c2o: powering off"
# A shell in a shell: only the program goes, both shells stay.
INPUT=$(printf 'sh\rhog 900000\r\003exit 5\rexit 0\r')
run_case ctrl-c-nested "virt,gic-version=3" 2 \
  "'hog' ended by signal 2" \
  "sh: sh: exited with 5" \
  "c2o: init: ended with status 0" \
  "c2o: powering off"
# The program's child goes with it; a program may catch it instead.
# Typed step by step: blind keys hit the wrong moment about every other time.
STEPS="C2O shell. Type help|sigtest front-child\r
sigtest: front-child started|\003
'hog' ended by signal 2|sigtest front-catch\r
sigtest: front-busy: ok|\003
front-catch: Ctrl-C caught|exit 0\r"
run_case ctrl-c-child "virt,gic-version=3" 4 \
  "'sigtest' ended by signal 2" \
  "'hog' ended by signal 2" \
  "c2o: user: sigtest: front-busy: ok" \
  "c2o: user: sigtest: front-catch: Ctrl-C caught" \
  "c2o: init: ended with status 0" \
  "c2o: powering off"
STEPS=""
# So does a grandchild whose own parent has ended.
INPUT=$(printf 'sigtest front-orphan\r\003exit 0\r')
run_case ctrl-c-orphan "virt,gic-version=3" 4 \
  "'sigtest' ended by signal 2" \
  "'hog' ended by signal 2" \
  "c2o: init: ended with status 0" \
  "c2o: powering off"
# A program that took the shell's place (here init's: its end is the end).
INPUT=$(printf 'exec hog 900000\r\003')
run_case ctrl-c-exec "virt,gic-version=3" 2 \
  "'hog' ended by signal 2" \
  "c2o: init: ended with status -258" \
  "c2o: powering off"
INPUT=""

# A tiny machine: the allocator and its self-test must cope without a free
# 4 MiB block. 10 MiB since G7 T6: the archive in the kernel image and the
# files unpacked from it are both in memory for a moment, before the archive's
# pages are given back.
MEM=10M INPUT="$EXIT"
run_case small-ram "virt,gic-version=3" 1 \
  "c2o: memory: 10 MiB RAM" \
  "c2o: pmm ok" \
  "c2o: powering off"
# More RAM than the boot tables map (they cover 1-2 GiB): the rest joins
# the allocator after the full linear map exists.
MEM=4G
run_case big-ram "virt,gic-version=3" 2 \
  "c2o: memory: 4096 MiB RAM" \
  "c2o: memory: added 3072 MiB above the boot map" \
  "c2o: pmm ok" \
  "c2o: powering off"
MEM=512M INPUT=""

# K8: tracks keep their own boot cases in tests/boot/cases.d/*.sh (sourced
# here, with run_case and the variables above), so they never edit this file.
for extra in "$(dirname "$0")"/cases.d/*.sh; do
  [ -f "$extra" ] && . "$extra"
done
rm -rf "$OUT"   # after the extra cases: they write their logs there too

echo "boot tests: $cases cases, $fails failed${SHARD:+ (shard $SHARD of $seen)}"
[ $fails = 0 ]
