#!/bin/sh
# Copy the box's build/ outputs to the Mac so QEMU here can boot them.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -f "$ROOT/tools/box.conf" ] && . "$ROOT/tools/box.conf"
HOST="${C2O_BOX_HOST:?set C2O_BOX_HOST (see tools/box.conf.example)}"
KEY="${C2O_BOX_KEY:-$HOME/.ssh/id_ed25519}"
WORK="${C2O_BOX_WORK:-/root/c2o-work}"
mkdir -p "$ROOT/build"
rsync -a -e "ssh -o IdentitiesOnly=yes -i $KEY" "$HOST:$WORK/build/c2o.img" "$HOST:$WORK/build/c2o.elf" "$ROOT/build/"
