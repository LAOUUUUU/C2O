# U1 boot cases: two people on one system, each kept out of the other's
# files and programs and out of what needs a privilege (decision 033,
# docs/modules/permissions.md). Sourced by tests/boot/run.sh.
APPEND="c2o.test=permissions" CPU=max
run_case permissions "virt,gic-version=3" 4 \
  "c2o: user: permtest: two people kept apart: files, programs, devices, packs, mounts ok" \
  "c2o: test: permissions: services refuse a person without privileges" \
  "c2o: test: permissions: all pages back" \
  "c2o: powering off"
run_case permissions-1cpu "virt,gic-version=3" 1 \
  "c2o: test: permissions: all pages back" \
  "c2o: powering off"
