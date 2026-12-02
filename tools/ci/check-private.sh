#!/bin/sh
# C2O privacy check (see check_private.py for what it looks for and how to
# allowlist). Usage: tools/ci/check-private.sh [--history] [--tree] [--staged] [--show]
# No arguments: --tree --history. Needs python3 and git.
here=$(dirname "$0")
exec python3 -I "$here/check_private.py" "$@"
