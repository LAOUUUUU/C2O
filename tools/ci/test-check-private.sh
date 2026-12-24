#!/bin/sh
# Self-test for check-private.sh: plants bad commits in scratch repositories
# and checks that each one is caught, and that clean and placeholder content
# passes. Bad values are built from pieces so this file does not match its
# own rules. Usage: tools/ci/test-check-private.sh
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d) || exit 2
trap 'rm -rf "$tmp"' EXIT
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 C2O_EXTRA_PATTERNS=/nonexistent
OK_ID="1+someone@users.noreply.github.com"
n=0; bad=0

newrepo() {  # name
  rm -rf "$tmp/$1"; mkdir "$tmp/$1"; cd "$tmp/$1" || exit 2
  git init -q .
  git config user.name T; git config user.email "$OK_ID"
  git config commit.gpgsign false
}
commit() {  # file content [message]
  mkdir -p "$(dirname "$1")"; printf '%s\n' "$2" > "$1"
  git add -- "$1"; git commit -q -m "${3:-add}"
}
expect() {  # label want(0|1) rule(optional) -- runs check on the current repo
  label="$1"; want="$2"; rule="$3"; shift 3
  out=$("$here/check-private.sh" "$@" 2>&1); got=$?
  n=$((n + 1))
  if [ "$got" != "$want" ]; then echo "FAIL $label: exit $got, wanted $want"; echo "$out" | sed 's/^/     | /'; bad=$((bad + 1)); return; fi
  if [ -n "$rule" ] && ! echo "$out" | grep -q "^PRIVATE $rule"; then echo "FAIL $label: no $rule finding"; echo "$out" | sed 's/^/     | /'; bad=$((bad + 1)); return; fi
  echo "ok   $label"
}

# --- clean and placeholder content must pass
newrepo clean
commit a.txt "hello, see /Users/<name>/x and /home/runner/work and /Users/Shared and ~/c2o"
commit b.txt "mail user@example.com, git@github.com:owner/repo.git, 100.63.255.1, 100.128.0.1, tailscale, tail2end, tailored"
commit c.txt "https://lore.kernel.org/x/T/20240411-tso-v1-754f11abfbff@marcan.st and tools/box.conf.example"
commit .env.example "KEY="
expect "clean repo passes" 0 "" --history --tree

# --- every category is caught
h1="/Us""ers/someone"
newrepo home; commit n.txt "path $h1/proj"; expect "home path (Users)" 1 home-path --history
newrepo home2; commit n.txt "path /ho""me/someone/proj"; expect "home path (home)" 1 home-path --history
newrepo cg1; commit n.txt "ip 100.6""4.0.1"; expect "CGNAT low edge" 1 cgnat-address --history
newrepo cg2; commit n.txt "ip 100.12""7.255.254"; expect "CGNAT high edge" 1 cgnat-address --history
newrepo cg3; commit n.txt "ip 100.10""0.100.100"; expect "CGNAT middle" 1 cgnat-address --history
newrepo ula; commit n.txt "fd7a:115c:""a1e0::1"; expect "tailscale ULA" 1 tailscale-ula --history
newrepo tsn; commit n.txt "host box.x.ts"".net"; expect "ts.net name" 1 tailnet-name --history
newrepo tid; commit n.txt "name tail""0a1b2c here"; expect "tailnet id" 1 tailnet-id --history
newrepo mail; commit n.txt "ask real.person""@gmail.com"; expect "email" 1 email --history
newrepo uinfo; commit n.txt "url https://bob""@host.com/x"; expect "email as URL userinfo" 1 email --history
newrepo pk; commit n.txt "-----BEGIN OPENSSH PRIV""ATE KEY-----"; expect "private key block" 1 private-key-block --history
newrepo envf; commit .env "A=1"; expect "env file" 1 env-file --history
newrepo envl; commit sub/.env.local "A=1"; expect "env.local file" 1 env-file --history
newrepo dv; commit website/.dev.vars "A=1"; expect "dev vars file" 1 dev-vars-file --history
newrepo box; commit tools/box.conf "x"; expect "box.conf" 1 box-config --history
newrepo keys; commit keys/dev.pub "x"; expect "keys folder" 1 keys-folder --history
newrepo keyf; commit a.key "x"; expect "key file" 1 key-file --history
newrepo pem; commit a/b.pem "x"; expect "pem file" 1 key-file --history
newrepo ssh; commit id_ed25519 "x"; expect "ssh private key file" 1 ssh-private-key --history

# --- history, not just the tip
newrepo gone; commit n.txt "p $h1/x"; git rm -q n.txt; git commit -q -m rm
expect "leak removed in a later commit is still found" 1 home-path --history
expect "...but the tree is clean" 0 "" --tree
newrepo gonef; commit .env "A=1"; git rm -q .env; git commit -q -m rm
expect "deleted env file still in history" 1 env-file --history
newrepo msg; commit n.txt ok "wrote it at $h1/proj"; expect "leak in a commit message" 1 home-path --history
newrepo trailer; commit n.txt ok "x

Co-Authored-By: Claude <noreply@anthropic"".com>"; expect "Co-Authored-By trailer" 1 email --history
newrepo dbot; commit n.txt ok "bump x

Signed-off-by: dependabot[bot] <support@github.com>"; expect "Dependabot sign-off passes" 0 "" --history
newrepo dbot2; commit n.txt ok "bump x

Signed-off-by: x <support@github.com""mail.net>"; expect "near miss of GitHub's address" 1 email --history
newrepo auth; git config user.email "real.person""@gmail.com"; commit n.txt ok; expect "author identity" 1 identity --history
newrepo comm; GIT_COMMITTER_EMAIL="real.person""@gmail.com" commit n.txt ok; expect "committer identity" 1 identity --history
newrepo ghmerge; GIT_COMMITTER_EMAIL=noreply@github.com commit n.txt ok; expect "github.com web committer allowed" 0 "" --history
newrepo branch; commit n.txt ok; git branch "x-$h1"; expect "leak in a branch name" 1 home-path --history
newrepo only; commit n.txt ok; git checkout -q -b bad; commit m.txt "p $h1/x"; git checkout -q -
expect "bad commit on another branch (--all)" 1 home-path --history
expect "--rev limits the scan" 0 "" --history --rev HEAD

# --- forms found by review
newrepo forms
h2="/Us""ers/someone"
newrepo vol; commit n.txt "p /System/Volumes/Data$h2/x"; expect "home path after a volume folder" 1 home-path --history
newrepo dashed; commit n.txt "see ~/.cl""aude/projects/-Us""ers-someone-proj/x"; expect "dashed project-folder form" 1 home-path --history
newrepo winp; commit n.txt 'C:\Us''ers\someone\x'; expect "Windows path" 1 home-path --history
newrepo jsonp; commit n.txt '"\/Us''ers\/someone"'; expect "JSON-escaped path" 1 home-path --history
newrepo pctp; commit n.txt "x%2FUs""ers%2Fsomeone%2Fy"; expect "percent-encoded path" 1 home-path --history
newrepo placew; commit n.txt 'C:\Us''ers\Public and /ho''me/ubuntu/x and 100.64.0.0/10 and icon@2x.png and git@gitlab.com:o/r.git'; expect "placeholders, CIDR, retina, git@host pass" 0 "" --history
newrepo lowu; commit n.txt "p /us""ers/someone/x"; expect "lower-case users path" 1 home-path --history
newrepo winl; commit n.txt 'c:\us''ers\someone'; expect "lower-case Windows path" 1 home-path --history
newrepo vhome; commit n.txt "p /var/ho""me/someone/x"; expect "/var/home path" 1 home-path --history
newrepo dashend; commit n.txt "~/.cl""aude/projects/-Us""ers-someone"; expect "dashed form at the end" 1 home-path --history
newrepo gmailu; commit n.txt "https://mail.google.com/mail/u/real.person""@gmail.com/"; expect "address in a non-archive URL path" 1 email --history
newrepo fp; commit n.txt "-home-made- --home-dir-path /Us""ers/USERNAME /Us""ers/Guest kernel/x/id_ed25519.c"; commit docs/.env.md "x"; expect "false-positive guards pass" 0 "" --history
newrepo envup; commit .ENV "A=1"; expect "upper-case env file" 1 env-file --history
newrepo envrc; commit .envrc "A=1"; expect ".envrc" 1 env-file --history
newrepo penv; commit prod.env "A=1"; expect "prod.env" 1 env-file --history
newrepo keyup; commit KEY.PEM "x"; expect "upper-case key file" 1 key-file --history
newrepo keyp8; commit AuthKey_X.p8 "x"; expect "p8 key file" 1 key-file --history
newrepo sshbox; commit id_ed25519_box_root "x"; expect "named ssh key" 1 ssh-private-key --history
newrepo sshpub; commit id_ed25519.pub "ssh-ed25519 AAAA"; expect "public key file passes" 0 "" --history
newrepo urlq; commit n.txt "see https://x.org/r?cid=real.person""@gmail.com"; expect "email in a URL query" 1 email --history
newrepo urlnl; commit n.txt ok "$(printf 'see https://x.org/a\nreal.person''@gmail.com')"; expect "email on the line after a URL" 1 email --history
newrepo plus; commit n.txt "$(printf '++ added')"; expect "line starting with ++ (clean)" 0 "" --history
newrepo plusb; commit n.txt "$(printf '++ p %s/x' "$h1")"; expect "leak on a line starting with ++" 1 home-path --history
newrepo utf16; printf 'p \000/\000U\000s\000e\000r\000s\000/\000z\000e\000d\000/\000x\000\n' > u.txt; git add u.txt; git commit -q -m u; expect "UTF-16 text" 1 home-path --tree --history
newrepo tagmsg; commit n.txt ok; git tag -a v1 -m "released from $h1/x"; expect "annotated tag message" 1 home-path --history
newrepo redact; commit n.txt ok; git branch "fix-tail""0a1b2c"
out=$("$here/check-private.sh" --history 2>&1); n=$((n + 1))
if echo "$out" | grep -q "0a1b2c"; then echo "FAIL redaction: a ref name leaked into the output"; bad=$((bad + 1)); else echo "ok   redaction covers ref names"; fi
newrepo authname; git config user.name "$h1"; commit n.txt ok; expect "leak in an author name" 1 home-path --history

# --- tree and staged modes
newrepo tree; commit n.txt "p $h1/x"; expect "tree mode" 1 home-path --tree
newrepo bin; printf 'x\000%s\000' "$h1/p" > blob.bin; git add blob.bin; git commit -q -m b; expect "binary file in the tree" 1 home-path --tree --history
newrepo st1; commit n.txt ok; printf '%s\n' "p $h1/x" > new.txt; git add new.txt; expect "staged leak" 1 home-path --staged
newrepo st2; commit n.txt ok; printf 'A=1\n' > .env; git add -f .env; expect "staged env file" 1 env-file --staged
newrepo st3; commit n.txt ok; git config user.email "real.person""@gmail.com"; printf 'fine\n' > new.txt; git add new.txt; expect "staged: identity about to commit" 1 identity --staged
newrepo st6; commit n.txt ok; printf '++ p %s/x\n' "$h1" > new.txt; git add new.txt; expect "staged leak on a ++ line" 1 home-path --staged
newrepo st4; commit n.txt ok; printf 'fine\n' > new.txt; git add new.txt; expect "staged clean" 0 "" --staged
newrepo st5; commit n.txt "p $h1/old"; printf 'fine\n' > new.txt; git add new.txt; expect "staged ignores old history" 0 "" --staged

# --- extra private patterns (outside the repo)
newrepo extra; commit n.txt "the secret-box-name host"
printf '# my values\nsecret-box-name\n' > "$tmp/extra.txt"
C2O_EXTRA_PATTERNS="$tmp/extra.txt" expect "extra private pattern file" 1 extra-pattern --history

echo "$n checks, $bad failed"
[ "$bad" = 0 ]
