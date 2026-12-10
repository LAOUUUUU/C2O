# G-utm part 1 boot cases (decision 028, docs/modules/pci.md): PCI host
# bridge, enumeration, BARs. Sourced by tests/boot/run.sh after its own cases.

# The clean-room observations behind the register numbers (docs/CLEANROOM.md):
# a virtio device with capabilities, pci-testdev without, a multi-function pair.
PCI_OBS="-device virtio-rng-pci,addr=1.0 -device pci-testdev,addr=2.0 -device virtio-rng-pci,addr=3.0,multifunction=on -device virtio-rng-pci,addr=3.1"
APPEND="c2o.test=pci-observe" QEMU_EXTRA="$PCI_OBS"
run_case pci-observe "virt,gic-version=3" 1 \
  "c2o: pci-observe: capability list = Status bits 0x0010" \
  "c2o: pci-observe: more functions = header type bits 0x80" \
  "c2o: pci-observe: 00:01.0 interrupt pin byte 1, line byte 0" \
  "c2o: pci-observe: 00:01.0 writable Command bits 0x0507" \
  "c2o: pci-observe: 00:02.0 writable Command bits 0x0507" \
  "c2o: pci-observe: memory decoding = Command bits 0x0002" \
  "c2o: pci-observe: done"
APPEND= QEMU_EXTRA=

# Enumeration and BARs: a transitional block device (I/O + 32-bit + 64-bit
# BARs), the RNG, the GPU; num_queues read through pci_cap_next + pci_bar_map.
PD=$(qemu-img create -q -f raw "$OUT/pci.img" 1M && echo "$OUT/pci.img")
PCI_DEVS="-drive file=$PD,if=none,format=raw,id=pd0 -device virtio-blk-pci,addr=1.0,drive=pd0 -device virtio-rng-pci,addr=2.0 -device virtio-gpu-pci,addr=3.0"
APPEND="c2o.test=pci-enum" QEMU_EXTRA="$PCI_DEVS"
run_case pci-enum "virt,gic-version=3" 2 \
  "c2o: pci: host bridge: ECAM at 0x4010000000, buses 0-255" \
  "c2o: pci: window I/O 0x3eff0000, 64 KiB" \
  "c2o: pci: window 32-bit 0x10000000, 769984 KiB" \
  "c2o: pci: window 64-bit 0x8000000000, 512 GiB" \
  "c2o: pci: 00:00.0 1b36:0008 class 060000 pin -" \
  "c2o: pci: 00:01.0 1af4:1001 class 010000 pin A" \
  "c2o: pci: 00:01.0 BAR0 I/O 128 bytes: not used" \
  "c2o: pci: 00:01.0 BAR1 32-bit 4 KiB at 0x10000000" \
  "c2o: pci: 00:01.0 BAR4 64-bit prefetchable 16 KiB at 0x8000000000" \
  "c2o: pci: 00:02.0 BAR1 32-bit 4 KiB at 0x10001000" \
  "c2o: pci: 00:02.0 BAR4 64-bit prefetchable 16 KiB at 0x8000004000" \
  "c2o: pci: 00:03.0 1af4:1050 class 038000 pin A" \
  "c2o: pci: 00:03.0 BAR4 64-bit prefetchable 16 KiB at 0x8000008000" \
  "c2o: pci: 4 functions, 4 decoding" \
  "c2o: test: pci-enum: 00:02.0 1af4:1005 common config in BAR4, num_queues 1" \
  "c2o: test: pci-enum: 00:03.0 1af4:1050 common config in BAR4, num_queues 2" \
  "c2o: test: pci-enum: 3 virtio functions, bounds ok" \
  "c2o: powering off"
# The same at EL2 and on one CPU.
run_case pci-enum-el2 "virt,gic-version=3,virtualization=on" 1 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: pci-enum: 3 virtio functions, bounds ok"
# No PCI devices: only the host bridge's own function.
APPEND="c2o.test=pci-enum" QEMU_EXTRA=
run_case pci-none "virt,gic-version=3" 1 \
  "c2o: pci: 00:00.0 1b36:0008 class 060000 pin -" \
  "c2o: pci: 1 function, 1 decoding" \
  "c2o: test: pci-enum: 0 virtio functions, bounds ok"
# A multi-function device: function 0 says so, functions 1 and 6 are found.
QEMU_EXTRA="-device virtio-rng-pci,addr=4.0,multifunction=on -device virtio-rng-pci,addr=4.1 -device virtio-rng-pci,addr=4.6"
run_case pci-multifn "virt,gic-version=3" 1 \
  "c2o: pci: 00:04.0 1af4:1005" "c2o: pci: 00:04.1 1af4:1005" "c2o: pci: 00:04.6 1af4:1005" \
  "c2o: pci: 4 functions, 4 decoding" \
  "c2o: test: pci-enum: 3 virtio functions, bounds ok"
# A 1 GiB 64-bit BAR (pci-testdev's membar, not backed by host memory) goes
# in the 64-bit window, the largest first.
QEMU_EXTRA="-device pci-testdev,membar=1G,addr=5.0 -device virtio-rng-pci,addr=2.0"
run_case pci-64bit "virt,gic-version=3" 1 \
  "c2o: pci: 00:05.0 1b36:0005 class 00ff00 pin -" \
  "c2o: pci: 00:05.0 BAR2 64-bit prefetchable 1 GiB at 0x8000000000" \
  "c2o: pci: 00:02.0 BAR4 64-bit prefetchable 16 KiB at 0x8040000000" \
  "c2o: pci: 3 functions, 3 decoding"
# highmem=off: ECAM low with 16 buses, no 64-bit window. The 64-bit BARs go
# in the 32-bit window; a 2 GiB one finds no room and its function stays off.
QEMU_EXTRA="-device pci-testdev,membar=2G,addr=5.0 -device virtio-rng-pci,addr=2.0"
run_case pci-lowmem "virt,gic-version=3,highmem=off" 1 \
  "c2o: pci: host bridge: ECAM at 0x3f000000, buses 0-15" \
  "c2o: pci: 00:05.0 BAR2 64-bit prefetchable 2 GiB: no room, decoding off" \
  "c2o: pci: 00:02.0 BAR4 64-bit prefetchable 16 KiB at 0x10000000" \
  "c2o: pci: 00:05.0 BAR0 32-bit 4 KiB at 0x10005000" \
  "c2o: pci: 3 functions, 2 decoding" \
  "c2o: test: pci-enum: 1 virtio function, bounds ok"
# Every slot full: 31 devices, all placed without overlap.
PCI_FULL=""; for s in $(seq 1 31); do PCI_FULL="$PCI_FULL -device virtio-rng-pci,addr=$(printf %x "$s").0"; done
QEMU_EXTRA="$PCI_FULL"
run_case pci-full "virt,gic-version=3" 1 \
  "c2o: pci: 00:1f.0 BAR4 64-bit prefetchable 16 KiB at 0x8000078000" \
  "c2o: pci: 32 functions, 32 decoding" \
  "c2o: test: pci-enum: 31 virtio functions, bounds ok"
APPEND= QEMU_EXTRA=
