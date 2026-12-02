# K9 boot cases: threads in a process, futex waits, signals and user
# exceptions, pipes, kill from outside (decision 018, docs/modules/threads.md).
# Sourced by tests/boot/run.sh after its own cases.
APPEND="c2o.test=uthreads"
run_case k9-uthreads "virt,gic-version=3" 4 \
  "c2o: user: thrtest: create, join, detach, ids ok" \
  "c2o: user: thrtest: per-thread TPIDR, FP and registers kept" \
  "c2o: user: thrtest: clear_tid wakes a waiter" \
  "c2o: user: thrtest: 64 threads, then EAGAIN" \
  "c2o: test: exit, fault and exec with threads running" \
  "c2o: process" \
  "ended by signal 9" \
  "c2o: test: kill from outside ends a process blocked in every kind of wait" \
  "c2o: test: uthreads: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=futex"
run_case k9-futex "virt,gic-version=3" 4 \
  "c2o: user: futextest: compare, sizes, timeouts ok" \
  "c2o: user: futextest: a mutex and a condition variable over 8 threads ok" \
  "c2o: test: futex: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=signals"
run_case k9-signals "virt,gic-version=3" 4 \
  "c2o: user: sigtest: handlers, masks, ignore, KILL rules ok" \
  "c2o: user: sigtest: FP, flags and sanitised contexts ok" \
  "c2o: user: sigtest: fault, BRK, UDF, alignment and guard page handlers ok" \
  "c2o: user: sigtest: sleep, futex, pipe, join and wait interrupted; tkill and kill reach threads" \
  "c2o: user: sigtest: TERM, SIGPIPE and EPIPE ok" \
  "ended by signal 15" \
  "ended by signal 13" \
  "(stack overflow)" \
  "c2o: test: stack overflow handled on the alternate stack; bad frames refused" \
  "c2o: test: signals: all pages back" \
  "c2o: powering off"
APPEND="c2o.test=pipes"
run_case k9-pipes "virt,gic-version=3" 4 \
  "c2o: user: pipetest: read, write, end of data, EPIPE, dup2 ok" \
  "c2o: user: pipetest: 4 writers, records never mixed" \
  "c2o: user: pipetest: 1 MiB through a child's fd 0 and 1" \
  "c2o: test: pipes: all pages back" \
  "c2o: powering off"
# A personality module with version 2 hooks (tests/boot/packs/k9test_mod.c):
# exceptions to the program's handler and back, its own signal frame, a
# forged SPSR cleaned, a kernel pc killed, per-thread data in x18.
APPEND="c2o.test=k9-hooks"
run_case k9-hooks "virt,gic-version=3" 4 \
  "c2o: k9test module: registering k9test (svc #0x7b), pers_ops v2" \
  "c2o: test: k9test: BRK and a data abort went to the program's handler and back (frame_restore)" \
  "c2o: test: k9test: a refused fault and a kernel pc from the hook were killed" \
  "its personality's exception frame has a kernel pc" \
  "c2o: test: k9test: its own signal frame, frame_capture, per-thread data in x18, guard hits" \
  "c2o: test: k9-hooks: all pages back" \
  "c2o: powering off"
# Races: children with 9 busy threads each, killed at random moments, on 1, 4 and 8 CPUs.
APPEND="c2o.test=k9-stress"
run_case k9-stress "virt,gic-version=3" 4 \
  "c2o: user: k9stress ok" \
  "c2o: test: k9-stress: all pages back" \
  "c2o: powering off"
run_case k9-stress-1cpu "virt,gic-version=3" 1 \
  "c2o: user: k9stress ok" \
  "c2o: test: k9-stress: all pages back"
run_case k9-stress-8cpu "virt,gic-version=3" 8 \
  "c2o: user: k9stress ok" \
  "c2o: test: k9-stress: all pages back"
# Everything on 1 and 8 CPUs, from EL2, and on -cpu max (PAuth: every new
# EL0 frame and every signal frame leaves with EL0's key).
APPEND="c2o.test=k9-all"
run_case k9-all-1cpu "virt,gic-version=3" 1 \
  "c2o: test: k9-all ok" \
  "c2o: powering off"
run_case k9-all-8cpu "virt,gic-version=3" 8 \
  "c2o: test: k9-all ok" \
  "c2o: powering off"
run_case k9-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: k9-all ok" \
  "c2o: powering off (psci smc)"
CPU=max
run_case k9-all-max "virt,gic-version=3" 2 \
  "c2o: harden: pauth on" \
  "c2o: test: k9-all ok" \
  "c2o: powering off"
APPEND="" CPU=cortex-a76
