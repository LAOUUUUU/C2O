# Disk lane boot cases (decision 027, docs/modules/disk.md): virtio-blk,
# /dev/vdN, data surviving a reboot. Images are raw files in $OUT made
# with qemu-img; never cache=unsafe (it drops flushes). Sourced by
# tests/boot/run.sh after its own cases.
disk_img() {  # name size: a fresh raw image, its path on stdout
  rm -f "$OUT/$1.img"
  qemu-img create -q -f raw "$OUT/$1.img" "$2" && echo "$OUT/$1.img"
}
disk_dev() {  # path id [extra drive options]: QEMU arguments for one disk
  echo "-drive file=$1,if=none,format=raw,id=$2${3:+,$3} -device virtio-blk-device,drive=$2"
}

D=$(disk_img rw 64M)
APPEND="c2o.test=disk-rw" QEMU_EXTRA=$(disk_dev "$D" d0)
run_case disk-rw "virt,gic-version=3" 4 \
  "c2o: disk: /dev/vd0: virtio-blk (legacy), 64 MiB, 512-byte blocks, write-back cache, flush, 64 KiB per request" \
  "c2o: test: disk-rw: 33 round trips (1-1000 sectors, 3 alignments), bounds ok" \
  "c2o: test: disk-stress: 8 threads x 40 rounds, every block back" \
  "c2o: test: disk-rw: two threads on one open file: 300 blocks, each in a place of its own" \
  "c2o: test: disk-rw: devctl FLUSH sent a flush" \
  "c2o: user: disktest: info, seek, round trips, whole blocks, the end, flush ok" \
  "c2o: test: disk-rw: all pages back" \
  "c2o: powering off"
run_case disk-rw-1cpu "virt,gic-version=3" 1 \
  "c2o: test: disk-stress: 8 threads x 40 rounds, every block back" \
  "c2o: test: disk-rw: all pages back"
run_case disk-rw-el2 "virt,gic-version=3,virtualization=on" 4 \
  "c2o: entered at EL2, running at EL1" \
  "c2o: test: disk-rw: all pages back"
# The modern MMIO transport (version 2) and VIRTIO_F_VERSION_1.
QEMU_EXTRA="-global virtio-mmio.force-legacy=false $(disk_dev "$D" d0)"
run_case disk-modern "virt,gic-version=3" 4 \
  "c2o: disk: /dev/vd0: virtio-blk (modern), 64 MiB" \
  "c2o: test: disk-rw: all pages back"
# 40 threads on an 8-entry queue: every slot busy, the queue full, waits.
QEMU_EXTRA="-drive file=$D,if=none,format=raw,id=d0 -device virtio-blk-device,drive=d0,queue-size=8"
APPEND="c2o.test=disk-pressure"
run_case disk-pressure "virt,gic-version=3" 4 \
  "c2o: test: disk-pressure: 40 threads x 40 rounds, every block back" \
  "c2o: test: disk-pressure: all pages back"
# The device dies while 8 threads use it.
QEMU_EXTRA=$(disk_dev "$D" d0) APPEND="c2o.test=disk-dead"
run_case disk-dead "virt,gic-version=3" 4 \
  "c2o: disk: vd0: killed by a test; the device is reset and every request fails" \
  "c2o: test: disk-dead: 8 threads each got EIO, nobody hung, later requests fail" \
  "c2o: test: disk-dead: all pages back, and the queue's"
# The host fails one sector's reads and another's writes (QEMU's blkdebug;
# rerror/werror=report hand the error to the guest instead of stopping).
DE=$(disk_img ioerr 64M)
printf '[inject-error]\nevent = "read_aio"\nerrno = "5"\nsector = "4096"\n\n[inject-error]\nevent = "write_aio"\nerrno = "5"\nsector = "8192"\n' >"$OUT/ioerr.conf"
QEMU_EXTRA="-drive file=blkdebug:$OUT/ioerr.conf:$DE,if=none,format=raw,id=d0,werror=report,rerror=report -device virtio-blk-device,drive=d0"
APPEND="c2o.test=disk-ioerr"
run_case disk-ioerr "virt,gic-version=3" 2 \
  "c2o: test: disk-ioerr: failed sectors give EIO, their neighbours and the disk still work" \
  "c2o: test: disk-ioerr: all pages back"
# A 4 KiB logical block: the device takes whole 4 KiB blocks only.
D4=$(disk_img blk4k 32M)
QEMU_EXTRA="-drive file=$D4,if=none,format=raw,id=d0 -device virtio-blk-device,drive=d0,logical_block_size=4096,physical_block_size=4096"
APPEND="c2o.test=disk-write"
run_case disk-4k "virt,gic-version=3" 2 \
  "c2o: disk: /dev/vd0: virtio-blk (legacy), 32 MiB, 4096-byte blocks" \
  "c2o: test: disk-write: first MiB and last 64 KiB written and flushed" \
  "c2o: test: disk-write: all pages back"

# Data survives a reboot: boot 1 writes and flushes, boot 2 (a new QEMU
# on the same image) reads it back. One case, so shards keep the pair
# together; seen moves by 2 in every shard either way.
disk_persist() {
  name=disk-persist
  if [ -n "$ONLY" ] && ! echo "$name" | grep -qE "$ONLY"; then return; fi
  if ! shard_take; then seen=$((seen + 1)); return; fi
  P=$(disk_img persist 64M)
  log1="$OUT/$name-boot1.log"
  timeout 20 qemu-system-aarch64 -machine "virt,gic-version=3" -cpu "$CPU" -smp 4 -m "$MEM" \
    -nographic -monitor none -serial stdio -nic none -kernel "$IMG" -append "c2o.test=disk-write" \
    $(disk_dev "$P" d0) </dev/null >"$log1" 2>&1
  if [ $? -ne 0 ] || ! grep -qF "c2o: test: disk-write: first MiB and last 64 KiB written and flushed" "$log1" ||
     grep -qE "PANIC|EXCEPTION" "$log1"; then
    echo "FAIL $name: the first boot didn't write"; fails=$((fails + 1)); cases=$((cases + 1))
    sed 's/^/     | /' "$log1"; seen=$((seen + 1)); return
  fi
  si=$shard_i sn=$shard_n; shard_i=0 shard_n=1
  APPEND="c2o.test=disk-read" QEMU_EXTRA=$(disk_dev "$P" d0)
  run_case "$name" "virt,gic-version=3" 4 \
    "c2o: test: disk-read: the last boot's pattern is intact" \
    "c2o: test: disk-read: all pages back"
  shard_i=$si shard_n=$sn
}
disk_persist

# A read-only disk.
QEMU_EXTRA=$(disk_dev "$D" d0 readonly=on) APPEND="c2o.test=disk-ro"
run_case disk-ro "virt,gic-version=3" 4 \
  "c2o: disk: /dev/vd0: virtio-blk (legacy), 64 MiB, 512-byte blocks, read-only" \
  "c2o: user: disktest: read-only disk: info, reads, EROFS on write ok" \
  "c2o: test: disk-ro: writes refused, reads work" \
  "c2o: test: disk-ro: all pages back"
# Two disks of different sizes. Device order is the device tree's (QEMU's
# virt lists the last -device first), so only the names are checked.
D2=$(disk_img second 16M)
QEMU_EXTRA="$(disk_dev "$D" d0) $(disk_dev "$D2" d1)" APPEND="c2o.test=disk-two"
run_case disk-two "virt,gic-version=3" 4 \
  "c2o: disk: /dev/vd1: virtio-blk (legacy)" \
  "c2o: test: disk-two: vd0 and vd1 keep their own data" \
  "c2o: test: disk-two: all pages back"
# No disk at all.
QEMU_EXTRA="" APPEND="c2o.test=disk-none"
run_case disk-none "virt,gic-version=3" 4 \
  "c2o: test: disk-none: no block devices, no /dev/vd0" \
  "c2o: test: disk-none: all pages back"
# The smallest machine with a disk: it costs one page and a 64 KiB buffer.
MEM=9M INPUT="$EXIT" APPEND="" QEMU_EXTRA=$(disk_dev "$D" d0)
run_case disk-small-ram "virt,gic-version=3" 1 \
  "c2o: disk: /dev/vd0: virtio-blk (legacy), 64 MiB" \
  "c2o: init: /bin/sh started" \
  "c2o: powering off"
MEM=512M INPUT="" APPEND="" QEMU_EXTRA=""
