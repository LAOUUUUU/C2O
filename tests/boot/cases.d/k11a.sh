# K11a boot cases: shared-memory objects between processes (decision 023,
# docs/modules/shm.md). Sourced by tests/boot/run.sh after its own cases.
APPEND="c2o.test=shm-objects"
run_case k11a-shm "virt,gic-version=3" 4 \
  "c2o: test: a driver's pages as an object: released once, never freed by it" \
  "c2o: user: shmtest: create, map, views, read-only fds, counters, refusals ok" \
  "c2o: user: shmtest: two processes see each other's writes" \
  "c2o: user: shmtest: read-only fds and mappings fault on write" \
  "c2o: user: shmtest: an object lives while any process holds it, then goes" \
  "c2o: user: shmtest: partial unmaps, FIXED over shared pages, a full fd table, exec with shared mappings ok" \
  "c2o: user: shmtest: racing creates stop at the per-process limit" \
  "c2o: test: shm-objects: all pages back" \
  "c2o: powering off"
# One CPU: the shm-free thread can't run ahead of the program, so counts
# that need shm_flush are checked for real.
run_case k11a-shm-1cpu "virt,gic-version=3" 1 \
  "c2o: user: shmtest: racing creates stop at the per-process limit" \
  "c2o: test: shm-objects: all pages back"
# Races: 5 processes x 4 threads mapping, touching, protecting and
# unmapping one object; one process killed in the middle; on 1, 4 and 8 CPUs.
APPEND="c2o.test=shm-stress"
run_case k11a-stress "virt,gic-version=3" 4 \
  "c2o: user: shmtest: stress ok" \
  "c2o: test: shm-stress: all pages back" \
  "c2o: powering off"
run_case k11a-stress-1cpu "virt,gic-version=3" 1 \
  "c2o: user: shmtest: stress ok" \
  "c2o: test: shm-stress: all pages back"
run_case k11a-stress-8cpu "virt,gic-version=3" 8 \
  "c2o: user: shmtest: stress ok" \
  "c2o: test: shm-stress: all pages back"
APPEND="c2o.test=k11a-all"
run_case k11a-all-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: k11a-all ok" \
  "c2o: powering off (psci smc)"
APPEND=""
