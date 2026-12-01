#!/bin/sh
# Self-test for lint-workflows.py and check-wrangler.py: each bad fixture must
# be rejected, the good one accepted. Usage: tools/ci/test-tools.sh
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d) || exit 2
trap 'rm -rf "$tmp"' EXIT
n=0; bad=0
expect() {  # label want cmd...
  label="$1"; want="$2"; shift 2
  out=$("$@" 2>&1); got=$?; n=$((n + 1))
  if [ "$got" != "$want" ]; then echo "FAIL $label: exit $got, wanted $want"; echo "$out" | sed 's/^/     | /'; bad=$((bad + 1)); else echo "ok   $label"; fi
}
SHA=0123456789abcdef0123456789abcdef01234567
wf() {  # name, extra step lines (indented 6), extra top lines
  { printf 'name: t\non:\n  push:\n%s\npermissions:\n  contents: read\nconcurrency:\n  group: g\njobs:\n  j:\n    runs-on: ubuntu-24.04\n    timeout-minutes: 5\n    steps:\n' "$3"
    printf '%s\n' "$2"; } > "$tmp/$1.yml"
}
CO="      - uses: actions/checkout@$SHA # v1.2.3
        with:
          persist-credentials: false"
wf good "$CO
      - run: echo hi
        env:
          X: \${{ github.sha }}" ""
expect "good workflow passes" 0 python3 -I "$here/lint-workflows.py" "$tmp/good.yml"
wf unpinned "      - uses: actions/checkout@v4
        with:
          persist-credentials: false" ""
expect "tag-pinned action rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/unpinned.yml"
wf nosha "      - uses: actions/checkout@$SHA
        with:
          persist-credentials: false" ""
expect "SHA without version comment rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/nosha.yml"
wf nopersist "      - uses: actions/checkout@$SHA # v1.2.3" ""
expect "checkout without persist-credentials rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/nopersist.yml"
wf inject "$CO
      - run: echo \"\${{ github.event.pull_request.title }}\"" ""
expect "expression inside run rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/inject.yml"
wf injectblock "$CO
      - name: x
        run: |
          set -e
          echo \${{ github.head_ref }}" ""
expect "expression inside a run block rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/injectblock.yml"
wf secret "$CO
      - run: echo
        env:
          T: \${{ secrets.TOKEN }}" ""
expect "secrets reference rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/secret.yml"
wf prt "$CO" "  pull_request_target:"
expect "pull_request_target rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/prt.yml"
wf wide "$CO" ""; sed 's/^  contents: read$/  contents: read\n  issues: write/' "$tmp/wide.yml" > "$tmp/wide2.yml"
expect "extra top-level write permission rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/wide2.yml"
wf jobwide "$CO" ""; sed 's/^    runs-on: ubuntu-24.04$/    runs-on: ubuntu-24.04\n    permissions: write-all/' "$tmp/jobwide.yml" > "$tmp/jobwide2.yml"
expect "job-level write-all rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/jobwide2.yml"
wf jobok "$CO" ""; sed 's/^    runs-on: ubuntu-24.04$/    runs-on: ubuntu-24.04\n    permissions:\n      contents: read\n      security-events: write/' "$tmp/jobok.yml" > "$tmp/jobok2.yml"
expect "job-level security-events write allowed" 0 python3 -I "$here/lint-workflows.py" "$tmp/jobok2.yml"
wf gs "      - uses: actions/github-script@$SHA # v1.2.3
        with:
          script: |
            core.info(1)" ""
expect "github-script rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/gs.yml"
wf prtq "$CO" '  "pull_request_target":'
expect "quoted pull_request_target rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/prtq.yml"
sed '/timeout-minutes/d' "$tmp/good.yml" > "$tmp/notimeout.yml"
expect "missing timeout rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/notimeout.yml"
sed '/^permissions:/,/contents: read/d' "$tmp/good.yml" > "$tmp/noperm.yml"
expect "missing permissions rejected" 1 python3 -I "$here/lint-workflows.py" "$tmp/noperm.yml"

printf '{ // c\n "name": "x", "compatibility_date": "2026-11-30", "routes": [{"pattern": "example.com"}],\n}\n' > "$tmp/w-good.jsonc"
expect "plain wrangler config passes" 0 python3 -I "$here/check-wrangler.py" "$tmp/w-good.jsonc"
printf '{"vars": {"API_TOKEN": "x"}}\n' > "$tmp/w1.jsonc"
expect "secret-named var rejected" 1 python3 -I "$here/check-wrangler.py" "$tmp/w1.jsonc"
printf '{"vars": {"A": "k3J9xQ2mZ7vB1nL8pR4tY6wC0dF5hG2s"}}\n' > "$tmp/w2.jsonc"
expect "random-looking value rejected" 1 python3 -I "$here/check-wrangler.py" "$tmp/w2.jsonc"
printf '{"account_id": "0123"}\n' > "$tmp/w3.jsonc"
expect "account_id rejected" 1 python3 -I "$here/check-wrangler.py" "$tmp/w3.jsonc"
printf '{"u": "https://bob:pw%s"}\n' "@host.com/x" > "$tmp/w4.jsonc"
expect "credentials in a URL rejected" 1 python3 -I "$here/check-wrangler.py" "$tmp/w4.jsonc"

echo "$n checks, $bad failed"
[ "$bad" = 0 ]
