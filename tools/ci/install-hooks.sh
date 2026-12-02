#!/bin/sh
# Install the local privacy hooks into this clone (and every worktree of it, which
# share one hooks folder): pre-commit, pre-merge-commit, commit-msg and pre-push, all
# calling tools/ci/pre-commit-private.sh. Refuses to replace a hook of yours that it did
# not write (use --force). A worktree whose branch has no such script yet skips the check
# with a warning instead of blocking the commit.
force=0; [ "$1" = "--force" ] && force=1
dir=$(git rev-parse --git-path hooks) || exit 2
mkdir -p "$dir"
mark='# installed by tools/ci/install-hooks.sh'
for name in pre-commit pre-merge-commit commit-msg pre-push; do
  f="$dir/$name"
  if [ -e "$f" ] && ! grep -qF "$mark" "$f" && [ $force = 0 ]; then
    echo "$f exists and is not ours; not touching it (--force to replace)" >&2; continue
  fi
  case "$name" in
    commit-msg) arg=' --message "$1"' ;;
    pre-push)   arg=' --push "$@"' ;;
    *)          arg='' ;;
  esac
  cat > "$f" <<HOOK
#!/bin/sh
$mark
s="\$(git rev-parse --show-toplevel)/tools/ci/pre-commit-private.sh"
[ -x "\$s" ] || { echo "$name: tools/ci/pre-commit-private.sh is not on this branch; privacy check skipped" >&2; exit 0; }
exec "\$s"$arg
HOOK
  chmod +x "$f"
  echo "installed $f"
done
