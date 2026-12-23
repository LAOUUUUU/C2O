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
# The type 1 header: a root port with an rng behind it, and a second root
# port with a PCI bridge behind it and an rng behind that.
PCI_BRIDGES="-device pcie-root-port,id=rp1,chassis=1,addr=4.0 -device virtio-rng-pci,bus=rp1,addr=0.0 -device pcie-root-port,id=rp2,chassis=2,addr=5.0 -device pcie-pci-bridge,id=pb,bus=rp2,addr=0.0 -device virtio-rng-pci,bus=pb,addr=1.0"
APPEND="c2o.test=bridge-observe" QEMU_EXTRA="$PCI_BRIDGES"
run_case bridge-observe "virt,gic-version=3" 1 \
  "c2o: pci-observe: 00:04.0 id 0x000c1b36 header type byte 0x01" \
  "c2o: pci-observe: 01:00.0 id 0x000e1b36 header type byte 0x01" \
  "c2o: pci-observe: secondary bus = byte 0x19, subordinate bus = byte 0x1a" \
  "c2o: pci-observe: memory window = dword 0x20, base in bits 15:4, limit in bits 31:20, 1 MiB units, limit inclusive" \
  "c2o: pci-observe: prefetchable window = dword 0x24 like 0x20, upper address halves 0x28 (base) and 0x2c (limit), 64-bit bits 0x1" \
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

# Bridges (P2): a root port with an rng behind it; a root port with a PCI
# bridge behind it, an rng and a pci-testdev (2 MiB 64-bit prefetchable
# BAR) behind that; an empty root port. Bus numbers depth first, windows
# through both levels, num_queues read through them.
PCI_TREE="-device virtio-rng-pci,addr=1.0 -device pcie-root-port,id=rp1,chassis=1,addr=4.0 -device virtio-rng-pci,bus=rp1,addr=0.0 -device pcie-root-port,id=rp2,chassis=2,addr=5.0 -device pcie-pci-bridge,id=pb,bus=rp2,addr=0.0 -device virtio-rng-pci,bus=pb,addr=1.0 -device pci-testdev,bus=pb,addr=2.0,membar=2M -device pcie-root-port,id=rp3,chassis=3,addr=6.0"
APPEND="c2o.test=pci-enum" QEMU_EXTRA="$PCI_TREE"
run_case pci-bridge "virt,gic-version=3" 2 \
  "c2o: pci: 00:04.0 bridge to buses 1-1" \
  "c2o: pci: 00:04.0 window 32-bit 1 MiB at 0x10000000" \
  "c2o: pci: 00:04.0 window prefetchable 64-bit 1 MiB at 0x8000300000" \
  "c2o: pci: 00:05.0 bridge to buses 2-3" \
  "c2o: pci: 00:05.0 window 32-bit 2 MiB at 0x10100000" \
  "c2o: pci: 00:05.0 window prefetchable 64-bit 3 MiB at 0x8000000000" \
  "c2o: pci: 00:06.0 bridge to buses 4-4" \
  "c2o: pci: 01:00.0 BAR4 64-bit prefetchable 16 KiB at 0x8000300000" \
  "c2o: pci: 02:00.0 1b36:000e class 060400 pin A" \
  "c2o: pci: 02:00.0 BAR0 64-bit 256 bytes at 0x10200000" \
  "c2o: pci: 02:00.0 bridge to buses 3-3" \
  "c2o: pci: 03:01.0 BAR4 64-bit prefetchable 16 KiB at 0x8000200000" \
  "c2o: pci: 03:02.0 BAR2 64-bit prefetchable 2 MiB at 0x8000000000" \
  "c2o: pci: 9 functions, 9 decoding" \
  "c2o: test: pci-enum: 01:00.0 1af4:1044 common config in BAR4, num_queues 1" \
  "c2o: test: pci-enum: 03:01.0 1af4:1005 common config in BAR4, num_queues 1" \
  "c2o: test: pci-enum: 3 virtio functions, bounds ok"
# Buses run out: highmem=off gives buses 0-15; 17 root ports, each with an
# rng. The 16th and 17th get no bus number; everything else works.
PCI_PORTS=""; for s in $(seq 1 17); do PCI_PORTS="$PCI_PORTS -device pcie-root-port,id=r$s,chassis=$s,addr=$(printf %x "$s").0 -device virtio-rng-pci,bus=r$s,addr=0.0"; done
QEMU_EXTRA="$PCI_PORTS"
run_case pci-bridge-buses "virt,gic-version=3,highmem=off" 1 \
  "c2o: pci: host bridge: ECAM at 0x3f000000, buses 0-15" \
  "c2o: pci: 00:0f.0 bridge to buses 15-15" \
  "c2o: pci: 00:10.0 bridge: no bus number, nothing behind it scanned" \
  "c2o: pci: 00:11.0 bridge: no bus number, nothing behind it scanned" \
  "c2o: pci: 33 functions, 33 decoding" \
  "c2o: test: pci-enum: 0f:00.0 1af4:1044 common config in BAR4, num_queues 1" \
  "c2o: test: pci-enum: 15 virtio functions, bounds ok"
APPEND= QEMU_EXTRA=

# Bus mastering and INTx through bridges (P3), before any driver: rngs on
# the first bus, behind a root port, at slots 1-4 behind a PCI bridge
# under a root port, at slot 5 behind a second pair (docs/CLEANROOM.md).
INTX_TREE="-device virtio-rng-pci,addr=2.0 -device virtio-rng-pci,addr=3.0 -device pcie-root-port,id=rp1,chassis=1,addr=4.0 -device virtio-rng-pci,bus=rp1,addr=0.0 -device pcie-root-port,id=rp2,chassis=2,addr=5.0 -device pcie-pci-bridge,id=pb,bus=rp2,addr=0.0 -device virtio-rng-pci,bus=pb,addr=1.0 -device virtio-rng-pci,bus=pb,addr=2.0 -device virtio-rng-pci,bus=pb,addr=3.0 -device virtio-rng-pci,bus=pb,addr=4.0 -device pcie-root-port,id=rp3,chassis=3,addr=7.0 -device pcie-pci-bridge,id=pb2,bus=rp3,addr=0.0 -device virtio-rng-pci,bus=pb2,addr=5.0"
APPEND="c2o.test=intx-observe" QEMU_EXTRA="$INTX_TREE"
run_case intx-observe "virt,gic-version=3" 1 \
  "c2o: intx-observe: 00:02.0 (0 bridges above, their bit 2 off): bit 2 never written: done 1, status 0x0f; written off: status 0x0b, done 0; on before the start: done 1, status 0x0f" \
  "c2o: intx-observe: 03:01.0 (2 bridges above, their bit 2 off): bit 2 never written: done 1, status 0x0f; written off: status 0x0b, done 0; on before the start: done 1, status 0x0f" \
  "c2o: intx-observe: 00:02.0 pin A: pending SPI 37; bit 10 on: 0; off again: 37; ISR 0x01, then: 0; status bit 3: on, with bit 10 on, after the ISR read off" \
  "c2o: intx-observe: 00:02.0: first-bus device 02: interrupt-map A 37 B 38 C 35 D 36" \
  "c2o: intx-observe: 00:03.0 pin A: pending SPI 38;" \
  "c2o: intx-observe: 01:00.0 pin A: pending SPI 35;" \
  "c2o: intx-observe: 01:00.0: first-bus device 04: interrupt-map A 35 B 36 C 37 D 38" \
  "c2o: intx-observe: 03:01.0 pin A: pending SPI 37;" \
  "c2o: intx-observe: 03:02.0 pin A: pending SPI 38;" \
  "c2o: intx-observe: 03:03.0 pin A: pending SPI 35;" \
  "c2o: intx-observe: 03:04.0 pin A: pending SPI 36;" \
  "c2o: intx-observe: 03:04.0: first-bus device 05: interrupt-map A 36 B 37 C 38 D 35" \
  "c2o: intx-observe: 05:05.0 pin A: pending SPI 35;" \
  "c2o: intx-observe: 05:05.0: first-bus device 07: interrupt-map A 38 B 35 C 36 D 37" \
  "c2o: intx-observe: done"
APPEND= QEMU_EXTRA=

# MSI-X and the GICv2m frame (P4), before any driver: which capability comes
# with vectors, its count, enable and hold-back bits, the table and the
# pending bits, and the frame's two registers (docs/CLEANROOM.md).
APPEND="c2o.test=msix-observe" QEMU_EXTRA="-device virtio-rng-pci,addr=2.0,vectors=3 -device virtio-rng-pci,addr=3.0,vectors=0 -device virtio-rng-pci,addr=4.0,vectors=2048 -device e1000e,addr=5.0 -device qemu-xhci,addr=6.0 -device vmxnet3,addr=7.0"
run_case msix-observe "virt,gic-version=3,msi=gicv2m" 1 \
  "c2o: msix-observe: capability 0x11 comes with vectors (1 such)" \
  "c2o: msix-observe: upper half with 3 vectors 0x0002, with more 0x07ff" \
  "c2o: msix-observe: 8086:10d3 dword +4 0x00000003: BAR3 +0x0, entry 0 masked and writable" \
  "c2o: msix-observe: 15ad:07b0 dword +4 0x00000002: BAR2 +0x0, entry 0 masked and writable" \
  "c2o: msix-observe: writable bits of its first dword 0xc0000000" \
  "c2o: msix-observe: dword +4 0x00000001: BAR1 +0x0, 3 of 3 entries masked and writable" \
  "c2o: msix-observe: dword +8 0x00000801: BAR1 +0x800, 0 of 3 entries masked and writable" \
  "c2o: msix-observe: no bit on: request 1, message 0x00000000" \
  "c2o: msix-observe: bit 31 alone: request 1, message 0x0c20c0de, ISR 0x01" \
  "c2o: msix-observe: enable = bits 0x80000000 of the first dword" \
  "c2o: msix-observe: enable and bit 30: request 1, message 0x00000000, pending bits 0x1; bit 30 off again: message 0x0c20c0de, pending bits 0x0" \
  "c2o: msix-observe: entry 0 masked: request 1, message 0x00000000, pending bits 0x1; unmasked: message 0x0c20c0de, pending bits 0x0" \
  "c2o: msix-observe: config vector 2 reads back 0x0002, vector 3 of 3 0xffff" \
  "c2o: msix-observe: frame +0x040 raises the SPI written to it: 80-143, 64 of them" \
  "c2o: msix-observe: frame +0x008 = first SPI << 16 | count << 0" \
  "c2o: msix-observe: entry 0 aimed at the frame with 143: request 1, pending SPI 143" \
  "c2o: msix-observe: done"
APPEND= QEMU_EXTRA=
