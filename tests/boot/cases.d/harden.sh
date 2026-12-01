# Hardening boot cases (PAN, PAuth; decision 008, docs/modules/hardening.md).
# Sourced by tests/boot/run.sh after its own cases.
# PAN: the kernel may not load user memory directly: uaccess.c reads it, a plain load faults.
APPEND="c2o.test=pan" EXPECT_FAULT=1
run_case pan "virt,gic-version=3" 4 \
  "c2o: harden: pan on" \
  "c2o: test: pan: on at EL1 on 4 cpus" \
  "c2o: test: pan: copy_from_user read the user code" \
  "data abort (read" \
  "c2o: the kernel touched user memory directly (PAN)"
# A forged return address must fault where PAuth exists (-cpu max, also
# from EL2) and goes through unchecked where it doesn't (cortex-a76).
APPEND="c2o.test=pauth-ret" CPU=max
run_case pauth-ret "virt,gic-version=3" 1 \
  "c2o: harden: pauth on" \
  "c2o: test: pauth-ret: pauth on" \
  "C2O EXCEPTION: sync from EL1h" \
  "c2o: a return address failed pointer authentication"
run_case pauth-ret-el2 "virt,gic-version=3,virtualization=on" 1 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: pauth-ret: pauth on" \
  "c2o: a return address failed pointer authentication"
# PAuth without FPAC: the failed AUTIASP poisons the address, the ret faults.
CPU=neoverse-v1
run_case pauth-ret-nofpac "virt,gic-version=3" 1 \
  "c2o: harden: pauth on (level 3)" \
  "class 0x21: instruction abort" \
  "c2o: a return address failed pointer authentication (forged or corrupted), seen at the jump (no FPAC)"
APPEND="" EXPECT_FAULT=0 CPU=cortex-a76
APPEND="c2o.test=pauth-ret"
run_case pauth-ret-none "virt,gic-version=3" 1 \
  "c2o: harden: no pointer authentication on this cpu" \
  "c2o: test: pauth-ret: forged return worked (no PAuth on this cpu)" \
  "c2o: powering off"
# One kernel key on every CPU, EL0 on its own key; threads moving between
# CPUs and user programs with keys on.
APPEND="c2o.test=pauth-cpus c2o.test=preempt c2o.test=user-all" CPU=max
run_case pauth-cpus "virt,gic-version=3" 4 \
  "c2o: test: pauth: kernel key on 4 of 4 cpus" \
  "c2o: test: pauth: EL0 signs with its own key" \
  "c2o: test: pauth: a trap from EL0 runs on the kernel's key" \
  "c2o: test: pauth-cpus: all pages back" \
  "c2o: test: preempt ok on cpu" \
  "c2o: test: user-all ok" \
  "c2o: powering off"
run_case pauth-cpus-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: pauth: kernel key on 4 of 4 cpus" \
  "c2o: test: pauth: EL0 signs with its own key" \
  "c2o: test: user-all ok" \
  "c2o: powering off"
CPU=cortex-a76 APPEND="" MEM=512M EXPECT_FAULT=0 INPUT="$EXIT"
