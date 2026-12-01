#!/bin/sh
# Boot build/c2o.img on the Mac. Build on the box first (tools/box.sh), then
# tools/fetch-build.sh.
#   --hvf   use Apple's hypervisor (real Apple CPU) instead of emulation
#   --el2   start the kernel at EL2 (emulated: virtualization=on; HVF needs
#           QEMU 11.1+ and an M3 or later)
#   --smp N number of CPUs (default 4)
#   --mem M RAM size (default 512M)
#   --append ARGS kernel command line (e.g. "c2o.test=threads")
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ACCEL="-accel tcg -cpu cortex-a76"
MACHINE="virt,gic-version=3"
SMP=4
MEM=512M
while [ $# -gt 0 ]; do
  case "$1" in
    --hvf) ACCEL="-accel hvf -cpu host" ;;
    --el2) EL2=1 ;;
    --smp) shift; SMP="$1" ;;
    --mem) shift; MEM="$1" ;;
    --append) shift; APPEND="$1" ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
  shift
done
if [ -n "$EL2" ]; then MACHINE="$MACHINE,virtualization=on"; fi
exec qemu-system-aarch64 -machine "$MACHINE" $ACCEL -smp "$SMP" -m "$MEM" \
  -nographic -monitor none -serial stdio -nic none \
  -kernel "$ROOT/build/c2o.img" ${APPEND:+-append "$APPEND"}
