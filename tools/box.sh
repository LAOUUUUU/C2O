#!/bin/sh
# Build and test on the minipc, never on the Mac.
# Usage: tools/box.sh [make targets...]   (default: all)
# C2O_BOX_WORK picks the work folder on the box (one per parallel session).
set -e
HOST=root@your-build-box
KEY="$HOME/.ssh/id_ed25519"
WORK="${C2O_BOX_WORK:-/root/c2o-work}"
SSH="ssh -o ConnectTimeout=10 -o IdentitiesOnly=yes -i $KEY"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
rsync -a --delete --exclude .git --exclude /build --exclude /dist -e "$SSH" "$ROOT/" "$HOST:$WORK/"
$SSH "$HOST" "cd '$WORK' && make $*"
