#!/bin/sh
# Local git hook body: keeps private values out of commits before they are public.
#   pre-commit, pre-merge-commit : tools/ci/check-private.sh --staged
#   commit-msg                   : tools/ci/check-private.sh --message FILE
#   pre-push                     : tools/ci/check-private.sh --history --rev <range> per pushed ref
# (a merge, cherry-pick or rebase can skip pre-commit; the pre-push check is the last stop)
# Then every executable *.sh in ~/.config/c2o/hooks.d/ (outside the repo, yours alone) runs
# with the same arguments (pre-push: `--range <range>`), so personal checks never need to be
# written into a tracked file. Install: tools/ci/install-hooks.sh
# Bypass in an emergency with `git commit --no-verify` / `git push --no-verify` (CI re-checks).
top=$(git rev-parse --show-toplevel) || exit 2
d=${C2O_HOOKS_DIR:-$HOME/.config/c2o/hooks.d}
zero=0000000000000000000000000000000000000000

run_private() {  # args for the private hooks
  [ -d "$d" ] || return 0
  for h in "$d"/*.sh; do
    [ -x "$h" ] || continue
    "$h" "$@" || { echo "private hook failed: $(basename "$h")" >&2; return 1; }
  done
}

case "$1" in
  --push)
    shift  # $1 remote name, $2 url; the refs come on stdin
    while read -r local_ref local_sha remote_ref remote_sha; do
      [ "$local_sha" = "$zero" ] && continue  # a delete
      range=$local_sha
      if [ "$remote_sha" != "$zero" ] && git cat-file -e "$remote_sha^{commit}" 2>/dev/null; then
        range="$remote_sha..$local_sha"
      fi
      # </dev/null: stdin is git's list of refs; no checker or private hook may eat it
      "$top/tools/ci/check-private.sh" --history --rev "$range" </dev/null || exit 1
      run_private --range "$range" </dev/null || exit 1
    done
    exit 0 ;;
  --message) shift; set -- --message "$1" ;;
  *) set -- --staged ;;
esac
"$top/tools/ci/check-private.sh" "$@" || exit 1
run_private "$@" || exit 1
exit 0
