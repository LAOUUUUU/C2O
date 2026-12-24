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
  timeout $((20 * ${BOOT_SLOW:-1})) qemu-system-aarch64 -machine "virt,gic-version=3" -cpu "$CPU" -smp 4 -m "$MEM" \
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
MEM=10M INPUT="$EXIT" APPEND="" QEMU_EXTRA=$(disk_dev "$D" d0)
run_case disk-small-ram "virt,gic-version=3" 1 \
  "c2o: disk: /dev/vd0: virtio-blk (legacy), 64 MiB" \
  "c2o: init: /bin/sh started" \
  "c2o: powering off"
MEM=512M INPUT="" APPEND="" QEMU_EXTRA=""

# D3: the buffer cache over vd0 (8 threads, 32 buffers), over the crash
# disk (pins, power cuts with lost, kept and torn writes), and a request
# the device never sees (the timeout).
D3=$(disk_img cache 64M)
APPEND="c2o.test=disk-cache" QEMU_EXTRA=$(disk_dev "$D3" d0)
run_case disk-cache "virt,gic-version=3" 4 \
  "c2o: test: disk-cache: 8 threads x 3000 operations through 32 buffers" \
  "every block on the disk is the last written" \
  "c2o: test: disk-cache: all pages back"
run_case disk-cache-1cpu "virt,gic-version=3" 1 \
  "every block on the disk is the last written" \
  "c2o: test: disk-cache: all pages back"
APPEND="c2o.test=disk-crash" QEMU_EXTRA=""
run_case disk-crash "virt,gic-version=3" 4 \
  "c2o: test: disk-crash: power cut 1" \
  "c2o: test: disk-crash: power cut 3" \
  "c2o: test: disk-crash: a pinned block never reached the disk before its unpin" \
  "c2o: test: disk-crash: all pages back"
APPEND="c2o.test=disk-timeout" QEMU_EXTRA=$(disk_dev "$D3" d0)
run_case disk-timeout "virt,gic-version=3" 2 \
  "c2o: disk: vd0: the device didn't answer in time; the device is reset and every request fails" \
  "c2o: test: disk-timeout: a request the device never saw ended with EIO after" \
  "c2o: test: disk-timeout: all pages back, and the queue's"
APPEND="" QEMU_EXTRA=""

# D2: GPT partitions from tools/mkdisk.py --layout test (bootctl, sys-a,
# sys-b, data, xfer). The table's own copies are damaged with dd.
mkdisk() {  # name [--block 4096]: a fresh 64 MiB test-layout image, its path on stdout
  n=$1; shift
  python3 "$(dirname "$0")/../../tools/mkdisk.py" "$OUT/$n.img" --size 64M --layout test --seed 2 "$@" && echo "$OUT/$n.img"
}
wipe_block() {  # image lba: zero one 512-byte block
  dd if=/dev/zero of="$1" bs=512 seek="$2" count=1 conv=notrunc 2>/dev/null
}
G=$(mkdisk gpt)
APPEND="c2o.test=disk-gpt-ok" QEMU_EXTRA=$(disk_dev "$G" d0)
run_case disk-gpt-ok "virt,gic-version=3" 4 \
  "c2o: disk: vd0: GPT, 5 partitions" \
  "c2o: disk: /dev/vd0p4: c2o-data \"c2o-data\", 16 MiB" \
  "c2o: disk: /dev/vd0p5: basic-data \"c2o-xfer\"" \
  "c2o: test: disk-gpt: 5 partitions with the right places, sizes and types; each keeps to its own blocks" \
  "c2o: test: disk-gpt-ok: all pages back"
# The same on a disk of 4 KiB logical blocks (the table counts in them).
G=$(mkdisk gpt-4k --block 4096)
APPEND="c2o.test=disk-gpt-ok"
QEMU_EXTRA="-drive file=$G,if=none,format=raw,id=d0 -device virtio-blk-device,drive=d0,logical_block_size=4096,physical_block_size=4096"
run_case disk-gpt-4k "virt,gic-version=3" 2 \
  "c2o: disk: /dev/vd0: virtio-blk (legacy), 64 MiB, 4096-byte blocks" \
  "c2o: disk: /dev/vd0p4: c2o-data \"c2o-data\", 16 MiB" \
  "c2o: test: disk-gpt: 5 partitions with the right places, sizes and types; each keeps to its own blocks" \
  "c2o: test: disk-gpt-ok: all pages back"
G=$(mkdisk gpt-backup)
wipe_block "$G" 1
APPEND="c2o.test=disk-gpt-backup" QEMU_EXTRA=$(disk_dev "$G" d0)
run_case disk-gpt-backup "virt,gic-version=3" 2 \
  "c2o: disk: vd0: GPT, 5 partitions, from the backup copy (the primary is damaged)" \
  "c2o: test: disk-gpt: 5 partitions with the right places, sizes and types; each keeps to its own blocks" \
  "c2o: test: disk-gpt-backup: all pages back"
python3 "$(dirname "$0")/../../tools/mkdisk.py" "$OUT/gpt-gap.img" --size 32M --seed 4 \
  --part one:c2o-data:4M --part gap:empty:0 --part three:basic-data:4M
APPEND="c2o.test=disk-gpt-gap" QEMU_EXTRA=$(disk_dev "$OUT/gpt-gap.img" d0)
run_case disk-gpt-gap "virt,gic-version=3" 2 \
  "c2o: disk: vd0: GPT, 2 partitions" \
  "c2o: test: disk-gpt-gap: an empty slot keeps the numbers after it" \
  "c2o: test: disk-gpt-gap: all pages back"
G=$(mkdisk gpt-ro)
APPEND="c2o.test=disk-gpt-ro" QEMU_EXTRA=$(disk_dev "$G" d0 readonly=on)
run_case disk-gpt-ro "virt,gic-version=3" 2 \
  "c2o: test: disk-gpt-ro: partitions of a read-only disk are read-only" \
  "c2o: test: disk-gpt-ro: all pages back"
G=$(mkdisk gpt-bad)
wipe_block "$G" 1; wipe_block "$G" $((64 * 2048 - 1))
printf 'EFI PART' | dd of="$G" bs=1 seek=512 conv=notrunc 2>/dev/null   # a signature, nothing valid behind it
APPEND="c2o.test=disk-gpt-bad" QEMU_EXTRA=$(disk_dev "$G" d0)
run_case disk-gpt-bad "virt,gic-version=3" 2 \
  "c2o: disk: vd0: its partition table is damaged (both copies" \
  "c2o: test: disk-gpt-bad: a damaged table gives the whole disk only" \
  "c2o: test: disk-gpt-bad: all pages back"

# D7: the host's folder at /host through virtio-9p (QEMU's 9P server,
# security_model=mapped-xattr: owners and modes live in extended
# attributes, so the Mac user running QEMU owns every file). Each case gets
# a fresh folder; after a writing boot the files it left are checked here,
# on the host's side.
host_dir() {  # name: a fresh folder with what hosttest expects, its path on stdout
  hd="$OUT/host-$1"
  rm -rf "$hd" && mkdir -p "$hd/many" &&
  printf 'hello from the Mac\n' >"$hd/hello.txt" &&
  python3 -c 'import sys; sys.stdout.buffer.write(bytes(((i * 7 + (i >> 11)) & 255) for i in range(1 << 20)))' >"$hd/big.bin" &&
  for i in $(seq 0 299); do : >"$hd/many/f$(printf %03d "$i")"; done &&
  mkdir -p "$hd/long" "$hd/special" && : >"$hd/long/$(python3 -c 'print("n" * 251 + ".txt")')" &&
  mkfifo "$hd/special/fifo" && echo "$hd"
}
host_share() {  # path [readonly]: QEMU arguments for the share
  echo "-fsdev local,id=h0,path=$1,security_model=mapped-xattr${2:+,readonly=on} -device virtio-9p-device,fsdev=h0,mount_tag=host"
}
host_check() {  # name folder: what a writing boot must leave on the Mac
  python3 - "$2" <<'PY' || { echo "FAIL $1: the files on the Mac aren't right"; fails=$((fails + 1)); }
import os, sys
d = sys.argv[1] + "/out"
def data(p): return open(os.path.join(d, p), "rb").read()
bad = []
if data("result.txt") != b"written by C2O\n": bad.append("result.txt")
if data("big.out") != bytes(((i * 13 + 5) & 255) for i in range(512 * 1024)): bad.append("big.out")
if data("final") != b"k": bad.append("final")
for gone in ("tmp", "keep", "gone", "d"):
    if os.path.lexists(os.path.join(d, gone)): bad.append(gone + " still there")
if data("app") != b"abcd": bad.append("app")
if os.path.getsize(os.path.join(d, "trunc")) != 10: bad.append("trunc")
for i in (0, 1):
    if data("t%d" % i) != bytes(((k * 3 + i) & 255) for k in range(256 * 1024)): bad.append("t%d" % i)
if bad: print("     | wrong on the Mac:", ", ".join(bad)); sys.exit(1)
PY
}
host_case() {  # name smp machine extra-qemu-args...
  name=$1 smp=$2 machine=$3; shift 3
  HD=$(host_dir "$name")
  before=$cases
  APPEND="c2o.test=disk-9p-rw" QEMU_EXTRA="$* $(host_share "$HD")"
  run_case "$name" "$machine" "$smp" \
    "c2o: host: /host is the host's folder tagged \"host\" (9P2000.L" \
    "c2o: user: hosttest: read the Mac's files: hello.txt, 1 MiB, 300 names, statx, statfs ok" \
    "c2o: test: disk-9p-rw: 2 threads appending 200 records each, every record whole and once" \
    "c2o: user: hosttest: wrote to the Mac: files, 512 KiB, exclusive create, rename, links, removes, modes, sizes, appends ok" \
    "c2o: test: disk-9p-rw: 4 threads reading 1 MiB and 2 writing 256 KiB at once, all data right" \
    "c2o: test: disk-9p-rw: all pages back" \
    "c2o: powering off"
  [ "$cases" != "$before" ] && host_check "$name" "$HD"
  QEMU_EXTRA=""
}
host_case disk-9p-rw 4 "virt,gic-version=3"
host_case disk-9p-rw-1cpu 1 "virt,gic-version=3"
host_case disk-9p-rw-modern 4 "virt,gic-version=3" -global virtio-mmio.force-legacy=false
HD=$(host_dir ro)
APPEND="c2o.test=disk-9p-ro" QEMU_EXTRA=$(host_share "$HD" ro)
run_case disk-9p-ro "virt,gic-version=3" 2 \
  "c2o: user: hosttest: read-only share: reads work, changes are EROFS ok" \
  "c2o: test: disk-9p-ro: all pages back"
# Two shares: /host and /host1.
H1=$(host_dir two-a) H2=$(host_dir two-b)
printf 'the other one\n' >"$H2/other.txt"
APPEND="c2o.test=disk-9p-two"
QEMU_EXTRA="-fsdev local,id=h0,path=$H1,security_model=mapped-xattr -device virtio-9p-device,fsdev=h0,mount_tag=host -fsdev local,id=h1,path=$H2,security_model=mapped-xattr -device virtio-9p-device,fsdev=h1,mount_tag=other"
run_case disk-9p-two "virt,gic-version=3" 2 \
  "c2o: host: /host1 is the host's folder tagged" \
  "c2o: test: disk-9p-two: /host and /host1 are two folders" \
  "c2o: test: disk-9p-two: all pages back"
APPEND="c2o.test=disk-9p-none" QEMU_EXTRA=""
run_case disk-9p-none "virt,gic-version=3" 2 \
  "c2o: test: disk-9p-none: no share, no /host" \
  "c2o: test: disk-9p-none: all pages back"
APPEND="" QEMU_EXTRA=""

# D4: c2fs, read-only. A host folder (the /host one's contents, a link,
# a mode) made into the c2o-data partition's volume with tools/c2fs.py,
# mounted at /data; user/c2fstest reads it all and is refused every change.
c2fs_img() {  # name [c2fs.py mkfs options...] (mkdisk.py options after --block if any): the image's path
  n=$1; shift
  blk=512; [ "$1" = "--block" ] && { blk=$2; shift 2; }
  CD=$(host_dir "c2fs-$n") && ln -s hello.txt "$CD/ln" && chmod 0640 "$CD/hello.txt" &&
  python3 "$(dirname "$0")/../../tools/mkdisk.py" "$OUT/c2fs-$n.img" --size 64M --layout test --seed 6 --block "$blk" &&
  python3 "$(dirname "$0")/../../tools/c2fs.py" mkfs "$OUT/c2fs-$n.img" --part 4 --block "$blk" --from "$CD" \
    --label "c2fs-$n" --seed 7 "$@" >/dev/null 2>&1 &&
  python3 "$(dirname "$0")/../../tools/c2fs.py" fsck "$OUT/c2fs-$n.img" --part 4 --block "$blk" >/dev/null 2>&1 &&
  echo "$OUT/c2fs-$n.img"
}
I=$(c2fs_img ro)
APPEND="c2o.test=disk-c2fs-ro" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-ro "virt,gic-version=3" 4 \
  "c2o: c2fs: /data is /dev/vd0p4, read-only (\"c2fs-ro\", 16 MiB, 1 group)" \
  "c2o: user: c2fstest: read the volume: hello.txt, 1 MiB, 300 names, a 255-byte name, a link, statx, statfs; changes are EROFS ok" \
  "c2o: test: disk-c2fs-ro: all pages back"
I=$(c2fs_img fold --fold)
APPEND="c2o.test=disk-c2fs-fold" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-fold "virt,gic-version=3" 2 \
  "c2o: user: c2fstest: a folding volume: other spellings find the names ok" \
  "c2o: user: c2fstest: read the volume" \
  "c2o: test: disk-c2fs-fold: all pages back"
# On a disk of 4 KiB blocks.
I=$(c2fs_img 4k --block 4096)
APPEND="c2o.test=disk-c2fs-ro"
QEMU_EXTRA="-drive file=$I,if=none,format=raw,id=d0 -device virtio-blk-device,drive=d0,logical_block_size=4096,physical_block_size=4096"
run_case disk-c2fs-4k "virt,gic-version=3" 2 \
  "c2o: c2fs: /data is /dev/vd0p4, read-only" \
  "c2o: user: c2fstest: read the volume" \
  "c2o: test: disk-c2fs-ro: all pages back"
# The primary superblock wiped: the backup is used.
I=$(c2fs_img backup)
dd if=/dev/zero of="$I" bs=512 seek=$((36864 + 8)) count=8 conv=notrunc 2>/dev/null   # partition 4 starts at LBA 36864; its block 1
APPEND="c2o.test=disk-c2fs-ro" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-backup "virt,gic-version=3" 2 \
  "c2o: c2fs: /data is /dev/vd0p4, read-only (\"c2fs-backup\", 16 MiB, 1 group, from the backup superblock)" \
  "c2o: user: c2fstest: read the volume" \
  "c2o: test: disk-c2fs-ro: all pages back"
# One file's inode damaged (its checksum): listed with size 0, the rest as before.
I=$(c2fs_img badino) && python3 - "$(dirname "$0")/../../tools" "$I" <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
import c2fs
f, base, n = c2fs.open_volume(sys.argv[2], 4, write=True)
ino = c2fs.Volume(f, base, n).lookup("/hello.txt")["ino"]
_, blk, off = c2fs.Layout(n).inode_place(ino)
at = base + blk * c2fs.BS + off + 16
f.seek(at)
b = f.read(1)[0]
f.seek(at)
f.write(bytes([b ^ 0xff]))
PY
APPEND="c2o.test=disk-c2fs-badino" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-badino "virt,gic-version=3" 2 \
  "c2o: user: c2fstest: a damaged inode: listed with size 0, the listing went on ok" \
  "c2o: test: disk-c2fs-badino: all pages back"
APPEND="" QEMU_EXTRA=""

# D5: c2fs read-write. Two boots on one image are one case (shards keep
# the pair together; seen moves by 2 in every shard either way), with
# tools/c2fs.py fsck between them. c2fs_two name image append1 wants1
# unwanted1 append2 wants2...: wants1 is a |-separated list; unwanted1 a
# line boot 1 must not print ("" for none).
c2fs_pre() {  # name image append wants nots boot-number: one boot before the case's last, then fsck; 1 if it failed
  log1="$OUT/$1-boot$6.log"
  timeout $((20 * ${BOOT_SLOW:-1})) qemu-system-aarch64 -machine "virt,gic-version=3" -cpu "$CPU" -smp 4 -m "$MEM" \
    -nographic -monitor none -serial stdio -nic none -kernel "$IMG" -append "$3" \
    $(disk_dev "$2" d0) </dev/null >"$log1" 2>&1
  st=$? bad=0
  [ $st -ne 0 ] && { echo "FAIL $1: boot $6: qemu exit (124 = timed out)"; bad=1; }
  oifs=$IFS; IFS='|'
  for w in $4; do grep -qF -- "$w" "$log1" || { echo "FAIL $1: boot $6 missing \"$w\""; bad=1; }; done
  IFS=$oifs
  [ -n "$5" ] && grep -qF -- "$5" "$log1" && { echo "FAIL $1: boot $6 printed \"$5\""; bad=1; }
  grep -qE "PANIC|EXCEPTION" "$log1" && { echo "FAIL $1: boot $6: the kernel reported a problem"; bad=1; }
  grep -q "c2o: user: .*FAIL" "$log1" && { echo "FAIL $1: boot $6: a user program failed a check"; bad=1; }
  if ! python3 "$(dirname "$0")/../../tools/c2fs.py" fsck "$2" --part 4 >"$OUT/$1-fsck.log" 2>&1; then
    echo "FAIL $1: tools/c2fs.py fsck after boot $6"; sed 's/^/     | /' "$OUT/$1-fsck.log"; bad=1
  fi
  if [ $bad = 1 ]; then fails=$((fails + 1)); cases=$((cases + 1)); sed 's/^/     | /' "$log1"; fi
  return $bad
}
c2fs_last() {  # name append expected...: the case's last boot, on $I, in this shard
  name=$1 a=$2; shift 2
  si=$shard_i sn=$shard_n; shard_i=0 shard_n=1
  APPEND="$a" QEMU_EXTRA=$(disk_dev "$I" d0)
  run_case "$name" "virt,gic-version=3" 4 "$@"
  shard_i=$si shard_n=$sn
}
c2fs_two() {
  name=$1 I=$2 a1=$3 w1=$4 n1=$5 a2=$6; shift 6
  if [ -n "$ONLY" ] && ! echo "$name" | grep -qE "$ONLY"; then return; fi
  if ! shard_take; then seen=$((seen + 1)); return; fi
  c2fs_pre "$name" "$I" "$a1" "$w1" "$n1" 1 || { seen=$((seen + 1)); return; }
  c2fs_last "$name" "$a2" "$@"
}
# Every change, a clean power-off, the next boot finds it all.
I=$(c2fs_img rw)
c2fs_two disk-c2fs-persist "$I" "c2o.test=disk-c2fs-rw" \
  "c2o: c2fs: /data is /dev/vd0p4, read-write (\"c2fs-rw\", 16 MiB, 1 group)|c2o: user: c2fsrw: files of 0-300000 bytes, overwrite, append, truncate, a sparse file, rename, link, an open removed file, 400 names, fsync, sync ok|c2o: test: disk-c2fs-rw: the volume checks clean|c2o: test: disk-c2fs-rw: all pages back|c2o: c2fs: /dev/vd0p4 closed cleanly" \
  "" "c2o.test=disk-c2fs-again" \
  "c2o: user: c2fsrw: the last boot's files are all here ok" \
  "c2o: test: disk-c2fs-again: the volume checks clean" \
  "c2o: test: disk-c2fs-again: all pages back" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
# The power goes off without the volume being closed: the next mount
# replays the journal; what was synced is whole.
I=$(c2fs_img dirty)
c2fs_two disk-c2fs-replay "$I" "c2o.test=disk-c2fs-dirty" \
  "c2o: user: c2fsrw: one file synced, one not ok|c2o: test: disk-c2fs-dirty: powering off without closing the volume" \
  "closed cleanly" "c2o.test=disk-c2fs-replayed" \
  "transaction" "replayed" \
  "c2o: user: c2fsrw: the synced file came back whole; the volume takes changes ok" \
  "c2o: test: disk-c2fs-replayed: the volume checks clean" \
  "c2o: test: disk-c2fs-replayed: all pages back" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
# 8 threads on 4 CPUs through the VFS.
I=$(c2fs_img stress)
APPEND="c2o.test=disk-c2fs-stress" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-stress "virt,gic-version=3" 4 \
  "c2o: test: disk-c2fs-stress: 8 threads" \
  "c2o: test: disk-c2fs-stress: the volume checks clean" \
  "c2o: test: disk-c2fs-stress: all pages back" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
# The volume filled up.
I=$(c2fs_img full)
APPEND="c2o.test=disk-c2fs-full" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-full "virt,gic-version=3" 2 \
  "then ENOSPC; still read-write; all the space back after removing" \
  "c2o: test: disk-c2fs-full: the volume checks clean" \
  "c2o: test: disk-c2fs-full: all pages back" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
# 20 power cuts on the crash disk: a copy of a 2 MiB volume (vd0, no table).
CD=$(host_dir c2fs-crash-src) && rm -rf "$CD"/* && I="$OUT/c2fs-crash.img" &&
  python3 "$(dirname "$0")/../../tools/c2fs.py" mkfs "$I" --from "$CD" --size 2M --seed 21 >/dev/null 2>&1
APPEND="c2o.test=disk-c2fs-crash" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-c2fs-crash "virt,gic-version=3" 2 \
  "c2o: test: disk-c2fs-crash: 20 power cuts: every volume replayed clean" \
  "c2o: test: disk-c2fs-crash: all pages back"
APPEND="" QEMU_EXTRA=""

# D6: /data mounted at boot from the c2o-data partition, /packs on it,
# mount/umount/df/sync, packs that survive reboots. The shell runs as
# init with lines typed into it (no INPUT from here).
INPUT=""
I=$(c2fs_img mnt-df)
APPEND="c2o.test=disk-mnt-df" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-mnt-df "virt,gic-version=3" 4 \
  "c2o: c2fs: /data is /dev/vd0p4, read-write (\"c2fs-mnt-df\", 16 MiB, 1 group)" \
  "c2o: pack: packs live in /data/packs (0 reloaded)" \
  "Mounted on       Kind          KiB        Used        Free  Use" \
  "/data            c2fs        16384" \
  "/dev/vd0p4 on /data (c2fs, rw)" \
  "ram on / (ram, rw)" \
  "df: /nope: no such file or directory" \
  "c2o: test: disk-mnt-df: /data mounted at boot, /packs on it, df and mount show it" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
I=$(c2fs_img mnt-busy)
APPEND="c2o.test=disk-mnt-busy c2o.data=vd0p4" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-mnt-busy "virt,gic-version=3" 4 \
  "c2o: c2fs: /data is /dev/vd0p4, read-write" \
  "c2o: c2fs: /data unmounted (/dev/vd0p4 closed cleanly)" \
  "c2o: c2fs: /data is /dev/vd0p4, read-only" \
  "c2o: test: disk-mnt-busy: a mount and unmount give every page back" \
  "c2o: test: disk-mnt-busy: the volume checks clean" \
  "c2o: test: disk-mnt-busy: open files and mounts below keep a mount; / and devfs stay" \
  "c2o: test: disk-mnt-busy: all pages back" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
I=$(c2fs_img mnt-cmds)
APPEND="c2o.test=disk-mnt-cmds c2o.data=none" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-mnt-cmds "virt,gic-version=3" 4 \
  "c2o: disk: c2o.data=none: /data not mounted" \
  "c2o: c2fs: /data is /dev/vd0p4, read-write (" \
  "mount: /dev/vd0p4 on /data: in use" \
  "c2o: c2fs: /data unmounted (/dev/vd0p4 closed cleanly)" \
  "c2o: c2fs: /data is /dev/vd0p4, read-only (" \
  "mount: /dev/vd0p4 on /data (read-only)" \
  "c2o: test: disk-mnt-cmds: the note came back" \
  "sh: echo: /data/n2: read-only file system" \
  "umount: /: in use" \
  "/data            c2fs" \
  "usage: mount | mount [-r] DEVICE DIR" \
  "c2o: test: disk-mnt-cmds ok"
# A plain boot (no test hook) with a disk: init's shell sees /data.
I=$(c2fs_img boot)
INPUT=$(printf 'df /data\rexit\r') APPEND="" QEMU_EXTRA=$(disk_dev "$I" d0)
run_case disk-boot-data "virt,gic-version=3" 4 \
  "c2o: c2fs: /data is /dev/vd0p4, read-write (\"c2fs-boot\", 16 MiB, 1 group)" \
  "c2o: pack: packs live in /data/packs (0 reloaded)" \
  "/data            c2fs        16384" \
  "c2o: init: ended with status 0" \
  "c2o: c2fs: /dev/vd0p4 closed cleanly"
INPUT=""
# Packs on /data across three boots: installed; reloaded (pkdep after the
# pack it needs), pkdep removed; only pktest back, pkdep's serial kept.
pk_three() {
  name=disk-packs
  if [ -n "$ONLY" ] && ! echo "$name" | grep -qE "$ONLY"; then return; fi
  if ! shard_take; then seen=$((seen + 1)); return; fi
  I=$(c2fs_img packs)
  c2fs_pre $name "$I" "c2o.test=disk-pk-1" \
    "hub: installed /share/packs/pktest-2.c2pack|hub: installed /share/packs/pkdep.c2pack|pktest: hello through the pack's personality|c2o: test: disk-pk-1: two packs saved on /data|c2o: c2fs: /dev/vd0p4 closed cleanly" \
    "" 1 || { seen=$((seen + 1)); return; }
  c2fs_pre $name "$I" "c2o.test=disk-pk-2" \
    "c2o: pack: reloaded pktest 2.0 (serial 2, 3 files, module loaded)|c2o: pack: reloaded pkdep 1.0 (serial 1, 1 file)|c2o: pack: packs live in /data/packs (2 reloaded)|pkdep 1.0 (serial 1, 1 file)|pktest: hello through the pack's personality|hub: removed pkdep|c2o: test: disk-pk-2: both packs came back; pkdep removed" \
    "" 2 || { seen=$((seen + 1)); return; }
  c2fs_last $name "c2o.test=disk-pk-3" \
    "c2o: pack: packs live in /data/packs (1 reloaded)" \
    "c2o: pack: /data/packs/ghost isn't a kept pack's: removed" \
    "c2o: pack: other not reloaded (" \
    "set aside as .refused" \
    "c2o: test: disk-pk-3: pkdep's serial 1 is remembered though it was removed" \
    "hub: removed pktest" \
    "hub: /share/packs/pktest-1.c2pack: this pack or a newer one was installed before (no going back)" \
    "c2o: test: disk-pk-3: an older pack stays refused after a reboot" \
    "c2o: c2fs: /dev/vd0p4 closed cleanly"
}
pk_three
APPEND="" QEMU_EXTRA=""
