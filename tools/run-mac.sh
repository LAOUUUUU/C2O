#!/bin/sh
# Boot build/c2o.img on the Mac. Build on the box first (tools/box.sh), then
# tools/fetch-build.sh.
#   --hvf   use Apple's hypervisor (real Apple CPU) instead of emulation
#   --el2   start the kernel at EL2 (emulated: virtualization=on; HVF needs
#           QEMU 11.1+ and an M3 or later)
#   --smp N number of CPUs (default 4)
#   --mem M RAM size (default 512M)
#   --append ARGS kernel command line (e.g. "c2o.test=threads")
#   --disk FILE   a raw disk image as /dev/vdN (repeat for more; made with
#           `qemu-img create -f raw FILE 1G`; the first --disk is the last vdN)
#   --host DIR    share a folder of the Mac as /host (9P; read-write)
#   --pci         put the virtio devices on PCI, not virtio-mmio (the order of
#           the disks turns around: the first --disk is vd0)
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ACCEL="-accel tcg -cpu cortex-a76"
MACHINE="virt,gic-version=3"
SMP=4
MEM=512M
DISKS=""
NDISK=0
HOST=""
PCI=""
while [ $# -gt 0 ]; do
  case "$1" in
    --hvf) ACCEL="-accel hvf -cpu host" ;;
    --el2) EL2=1 ;;
    --pci) PCI=1 ;;
    --smp) shift; SMP="$1" ;;
    --mem) shift; MEM="$1" ;;
    --append) shift; APPEND="$1" ;;
    --host) shift
      # QEMU splits -fsdev at commas, and the shell at spaces: refuse both.
      case "$1" in *,*|*" "*|*"	"*|"") echo "--host: the folder's path may not be empty or hold a comma or a space" >&2; exit 2 ;; esac
      [ -d "$1" ] || { echo "--host: $1 is not a folder" >&2; exit 2; }
      HOST="-fsdev local,id=host0,path=$1,security_model=mapped-xattr -device virtio-9p-device,fsdev=host0,mount_tag=host" ;;
    --disk) shift; DISKS="$DISKS -drive file=$1,if=none,format=raw,id=disk$NDISK -device virtio-blk-device,drive=disk$NDISK"; NDISK=$((NDISK + 1)) ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
  shift
done
if [ -n "$EL2" ]; then MACHINE="$MACHINE,virtualization=on"; fi
# Here, not in the loop: --pci may come after --disk or --host.
if [ -n "$PCI" ]; then
  DISKS=$(printf %s "$DISKS" | sed 's/-device virtio-blk-device,/-device virtio-blk-pci,/g')
  HOST=$(printf %s "$HOST" | sed 's/-device virtio-9p-device,/-device virtio-9p-pci,/')
fi
exec qemu-system-aarch64 -machine "$MACHINE" $ACCEL -smp "$SMP" -m "$MEM" \
  -nographic -monitor none -serial stdio -nic none \
  -kernel "$ROOT/build/c2o.img" ${APPEND:+-append "$APPEND"} $DISKS $HOST
