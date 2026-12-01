#!/bin/sh
# Copy the box's build/ outputs to the Mac so QEMU here can boot them.
set -e
HOST=root@your-build-box
KEY="$HOME/.ssh/id_ed25519"
WORK="${C2O_BOX_WORK:-/root/c2o-work}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$ROOT/build"
rsync -a -e "ssh -o IdentitiesOnly=yes -i $KEY" "$HOST:$WORK/build/c2o.img" "$HOST:$WORK/build/c2o.elf" "$ROOT/build/"
