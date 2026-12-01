#!/bin/sh
# Build and test on the minipc, never on the Mac.
# Usage: tools/box.sh [make targets...]   (default: all)
# C2O_BOX_WORK picks the work folder on the box (one per parallel session).
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -f "$ROOT/tools/box.conf" ] && . "$ROOT/tools/box.conf"
HOST="${C2O_BOX_HOST:?set C2O_BOX_HOST (see tools/box.conf.example)}"
KEY="${C2O_BOX_KEY:-$HOME/.ssh/id_ed25519}"
WORK="${C2O_BOX_WORK:-/root/c2o-work}"
SSH="ssh -o ConnectTimeout=10 -o IdentitiesOnly=yes -i $KEY"
rsync -a --delete --exclude .git --exclude /build --exclude /dist --exclude /tools/box.conf --exclude node_modules --exclude .wrangler -e "$SSH" "$ROOT/" "$HOST:$WORK/"
$SSH "$HOST" "cd '$WORK' && nice -n 10 make $*"
