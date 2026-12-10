# virtio over PCI (G-utm P3, decision 028): every driver over the PCI
# transport, INTx lines shared and routed through bridges. Sourced by
# tests/boot/run.sh after disk.sh and display.sh (it uses their helpers).

# Entropy: one rng on the first bus (pin A of device 2: INTID 37) and one at
# slot 1 behind a root port and a PCI bridge (pin B at device 5: also 37):
# one shared line, each device taking its own interrupts.
PCI_RNG2="-device virtio-rng-pci,addr=2.0 -device pcie-root-port,id=rp2,chassis=2,addr=5.0 -device pcie-pci-bridge,id=pb,bus=rp2,addr=0.0 -device virtio-rng-pci,bus=pb,addr=1.0"
APPEND="c2o.test=k10-random c2o.test=virtio-pci c2o.jitter=off" CPU=neoverse-v1 QEMU_EXTRA="$PCI_RNG2"
run_case pci-rng-shared "virt,gic-version=3,dtb-randomness=off" 2 \
  "c2o: virtio: pci 00:02.0: type 4" \
  "c2o: virtio: pci 02:01.0: type 4" \
  "c2o: virtio: 2 devices on pci" \
  "c2o: pci: 00:02.0 INTx: pin A at 00:02.0, irq 37 (level)" \
  "c2o: pci: 02:01.0 INTx: pin B at 00:05.0, irq 37 (level)" \
  "c2o: random: 2 virtio-rng devices, " \
  "c2o: random: seeded from rndr virtio-rng" \
  "c2o: test: virtio-pci: 00:02.0 type 4 #0: started, irq 37, interrupts yes" \
  "c2o: test: virtio-pci: 02:01.0 type 4 #1: started, irq 37, interrupts yes" \
  "c2o: test: k10-random: all pages back"
# MMIO devices come first: the PCI rng is #1.
CPU=cortex-a76 QEMU_EXTRA="-device virtio-rng-device -device virtio-rng-pci,addr=2.0"
run_case pci-rng-after-mmio "virt,gic-version=3,dtb-randomness=off" 2 \
  "c2o: virtio: 1 device on mmio" \
  "c2o: virtio: 1 device on pci" \
  "c2o: random: 2 virtio-rng devices, " \
  "c2o: test: virtio-pci: 00:02.0 type 4 #1: started, irq 37, interrupts yes" \
  "c2o: test: k10-random: all pages back"
APPEND= CPU=cortex-a76 QEMU_EXTRA=

# Block: the whole disk-rw run over PCI, on the first bus and behind a root
# port (pin A at device 4: INTID 35); the device dying while in use (the
# abandon path turns bus mastering off again).
D=$(disk_img pcirw 64M)
APPEND="c2o.test=disk-rw c2o.test=virtio-pci" QEMU_EXTRA="-drive file=$D,if=none,format=raw,id=d0 -device virtio-blk-pci,drive=d0,addr=3.0"
run_case pci-disk-rw "virt,gic-version=3" 4 \
  "c2o: disk: /dev/vd0: virtio-blk (pci), 64 MiB, 512-byte blocks, write-back cache, flush, 64 KiB per request" \
  "c2o: test: disk-rw: 33 round trips (1-1000 sectors, 3 alignments), bounds ok" \
  "c2o: test: disk-stress: 8 threads x 40 rounds, every block back" \
  "c2o: user: disktest: info, seek, round trips, whole blocks, the end, flush ok" \
  "c2o: test: disk-rw: all pages back" \
  "c2o: test: virtio-pci: 00:03.0 type 2 #0: started, irq 38, interrupts yes" \
  "c2o: powering off"
QEMU_EXTRA="-drive file=$D,if=none,format=raw,id=d0 -device pcie-root-port,id=rp1,chassis=1,addr=4.0 -device virtio-blk-pci,bus=rp1,drive=d0"
run_case pci-disk-bridge "virt,gic-version=3" 2 \
  "c2o: pci: 01:00.0 INTx: pin A at 00:04.0, irq 35 (level)" \
  "c2o: disk: /dev/vd0: virtio-blk (pci), 64 MiB" \
  "c2o: test: disk-rw: all pages back" \
  "c2o: test: virtio-pci: 01:00.0 type 2 #0: started, irq 35, interrupts yes"
APPEND="c2o.test=disk-dead" QEMU_EXTRA="-drive file=$D,if=none,format=raw,id=d0 -device virtio-blk-pci,drive=d0,addr=3.0"
run_case pci-disk-dead "virt,gic-version=3" 4 \
  "c2o: disk: vd0: killed by a test; the device is reset and every request fails" \
  "c2o: test: disk-dead: 8 threads each got EIO, nobody hung, later requests fail" \
  "c2o: test: disk-dead: all pages back, and the queue's"
APPEND= QEMU_EXTRA=

# 9P: the host's folder over PCI, the whole read-write run.
HD=$(host_dir pci-9p-rw)
before=$cases
APPEND="c2o.test=disk-9p-rw c2o.test=virtio-pci" QEMU_EXTRA="-fsdev local,id=h0,path=$HD,security_model=mapped-xattr -device virtio-9p-pci,fsdev=h0,mount_tag=host,addr=4.0"
run_case pci-9p-rw "virt,gic-version=3" 4 \
  "c2o: host: /host is the host's folder tagged \"host\" (9P2000.L" \
  "c2o: user: hosttest: read the Mac's files: hello.txt, 1 MiB, 300 names, statx, statfs ok" \
  "c2o: user: hosttest: wrote to the Mac: files, 512 KiB, exclusive create, rename, links, removes, modes, sizes, appends ok" \
  "c2o: test: disk-9p-rw: all pages back" \
  "c2o: test: virtio-pci: 00:04.0 type 9 #0: started, irq 35, interrupts yes"
[ "$cases" != "$before" ] && host_check pci-9p-rw "$HD"
APPEND= QEMU_EXTRA=

# Display and input over PCI: the GPU's 2D path, its panic path (reset and
# redraw by polling through the PCI notify), the keyboard's event log, and
# all three at once with the keyboard (device 2) and tablet (device 6)
# sharing INTID 37.
display_case gpu-pci "$V3" 2 --device "virtio-gpu-pci,xres=1280,yres=800" --append "c2o.test=display-boot" \
  --expect ": pci transport, 1 scanout" \
  --expect "c2o: display: virtio-gpu 1280x800 at " \
  --expect "c2o: test: display-boot ok"
display_case gpu-panic-pci "$V3" 2 --device virtio-gpu-pci --append "c2o.test=display-panic" \
  --expect "c2o: display: frame done pattern-1280x800" \
  --expect "c2o: test: display-panic ok"
display_case input-keys-pci "$V3" 2 --device virtio-keyboard-pci --append "c2o.test=input-log c2o.input_steps=2" \
  --script "$DSCRIPTS/input-keys.script" --events "$DSCRIPTS/input-keys.expect" \
  --expect 'c2o: input: device 0 "QEMU Virtio Keyboard": keyboard (leds)' \
  --expect "c2o: input: step 2 done, leds 0x1, 12 status events taken, 0 dropped" \
  --expect "c2o: test: input-log ok"
display_case desktop-pci "$V3" 4 --device virtio-gpu-pci,addr=3.0 --device virtio-keyboard-pci,addr=2.0 \
  --device virtio-tablet-pci,addr=6.0 --append "c2o.test=input-log c2o.test=virtio-pci" \
  --script "$DSCRIPTS/input-tablet.script" --events "$DSCRIPTS/input-tablet.expect" \
  --expect "c2o: virtio: 3 devices on pci" \
  --expect "c2o: display: virtio-gpu 1280x800" \
  --expect "c2o: pci: 00:02.0 INTx: pin A at 00:02.0, irq 37 (level)" \
  --expect "c2o: pci: 00:06.0 INTx: pin A at 00:06.0, irq 37 (level)" \
  --expect "c2o: test: input-log ok"
