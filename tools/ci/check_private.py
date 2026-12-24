#!/usr/bin/env python3
"""C2O privacy check: nothing private may reach this public repository.

Pattern based, no secrets and no personal values inside: it looks for the
*shapes* of things that must not be published (home-directory paths,
Tailscale addresses and names, e-mail addresses, key and environment files,
commit identities). gitleaks (see .gitleaks.toml) covers credential shapes;
this covers what is specific to C2O. Run it through check-private.sh.

Modes (combine freely; with none given: --tree --history):
  --history  every commit on every ref (or on --rev REV, repeatable): added lines, file names, commit
             messages, author/committer/tagger identities, ref names
  --tree     every tracked file in the working tree (binary files too)
  --staged   the staged change and the identity about to commit (pre-commit)
  --message FILE  a commit message file (commit-msg hook)
  --show     print the matched text (default: redacted, because CI logs of
             a public repository are public)

Extra private patterns (the real box address, tailnet name, account names:
values that must never be written into this repo) are read from the file
named by $C2O_EXTRA_PATTERNS, else ~/.config/c2o/private-patterns.txt, one
extended regex per line, '#' comments. Outside the repo; absent in CI.

Allowlist: tools/ci/private-allow.txt, tab separated: rule, path regex,
match regex (each fully matched) and a comment with the reason.

Exit status: 0 clean, 1 findings, 2 usage or git error.
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MAX_FILE = 32 * 1024 * 1024

# --- content rules: (name, regex) -----------------------------------------
# Placeholder account names that may follow the Users or home folder.
PLACEHOLDER_ACCOUNTS = {"runner", "user", "username", "you", "yourname", "name",
                        "example", "foo", "me", "shared", "public", "default",
                        "ubuntu", "node", "linuxbrew", "guest", "admin"}
SEP = r"(?:\\?/|\\)"  # a slash, a JSON-escaped slash, or a backslash

CONTENT_RULES = [
    # /home/<x>; /Users/<x> also after a volume or data folder (/System/Volumes/Data/Users/<x>,
    # C:\\Users\\<x>); the percent-encoded form; and the dashed form that tools use for a
    # path in a folder name (-Users-<x>-project).
    ("home-path", re.compile(SEP + "home" + SEP + r"([A-Za-z0-9._-]+)")),
    ("home-path", re.compile("(?i)" + SEP + "Users" + SEP + r"([A-Za-z0-9._-]+)")),
    ("home-path", re.compile(r"(?i)%2F(?:Users|home)%2F([A-Za-z0-9._-]+)")),
    ("home-path", re.compile(r"(?:^|(?<=[/\s\"'=:]))-Users-([A-Za-z0-9._]+)(?:-|$|(?=[/\s\"']))")),
    ("cgnat-address", re.compile(
        r"(?<![0-9.])100\.(?:6[4-9]|[7-9][0-9]|1[01][0-9]|12[0-7])\.[0-9]{1,3}\.[0-9]{1,3}(?![0-9])")),
    ("tailscale-ula", re.compile(r"(?i)(?<![0-9a-f:])fd7a:115c:a1[e]0(?![0-9a-f])")),
    ("tailnet-name", re.compile(r"(?i)\.ts\.net(?![A-Za-z0-9])")),
    ("tailnet-id", re.compile(r"(?<![A-Za-z0-9])tail(?=[a-f]*[0-9])[0-9a-f]{6}(?![A-Za-z0-9])")),
    ("email", re.compile(r"[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}")),
    ("private-key-block", re.compile(r"-----BEGIN [A-Z0-9 ]*PRIVATE KEY(?: BLOCK)?-----")),
]
EMAIL_OK_DOMAINS = {"example.com", "example.org", "example.net", "users.noreply.github.com"}
EMAIL_OK_TLDS = {"test", "example", "invalid", "localhost"}
# support@github.com signs off Dependabot's commits (its branches are in --all).
EMAIL_OK_FULL = {"noreply@github.com", "support@github.com", "git@github.com", "git@gitlab.com", "git@bitbucket.org"}
# Only mailing-list archive hosts carry message ids; any other URL with an address in it is flagged.
ARCHIVE_URL = (r"://(?:lore\.kernel\.org|lkml\.org|marc\.info|patchew\.org|patchwork\.[^/\s]+|lists\.[^/\s]+|[^/\s]*mail-archive\.com)"
               r"/[^?&=,;#\s]*\Z")
IMAGE_SCALE = re.compile(r"^[0-9]+x\.(?:png|jpe?g|webp|gif|avif|svg)$")  # icon@2x.png is not an address

# --- file name rules -------------------------------------------------------
# (name, regex over the path). Templates (.example, .sample, .template, .dist)
# are fine: they hold no values.
TEMPLATE = re.compile(r"\.(example|sample|template|dist)$")
# Names are matched case-insensitively (macOS volumes are).
SOURCE_EXT = re.compile(r"\.(?:c|h|cc|cpp|hpp|S|md|txt|py|rs|ts|js|sh)$")
NAME_RULES = [
    ("env-file", re.compile(r"(?:^|/)\.env(?:rc)?(?:[._-][^/]*)?$|(?:^|/)[^/]*\.env$", re.I)),
    ("dev-vars-file", re.compile(r"(?:^|/)\.dev\.vars", re.I)),
    ("box-config", re.compile(r"(?:^|/)box\.conf$", re.I)),
    ("keys-folder", re.compile(r"(?:^|/)keys/", re.I)),
    ("key-file", re.compile(r"\.(?:pem|key|p12|pfx|jks|keystore|kdbx|p8|ppk|tfvars)$", re.I)),
    ("ssh-private-key", re.compile(r"(?:^|/)id_(?:rsa|dsa|ecdsa|ed25519)(?:[._-][^/]*)?$", re.I)),
    ("credentials-file", re.compile(r"(?:^|/)(?:\.npmrc|\.netrc|credentials(?:\.json)?)$", re.I)),
    ("wrangler-state", re.compile(r"(?:^|/)\.wrangler/", re.I)),
]

# GitHub no-reply identity: <id>+<login>@users.noreply.github.com
NOREPLY = re.compile(r"^(?:[0-9]+\+)?[A-Za-z0-9-]+(?:\[bot\])?@users\.noreply\.github\.com$")
COMMITTER_EXTRA_OK = {"noreply@github.com"}  # merges made on github.com


class Findings:
    def __init__(self, show, allow, extra):
        self.items = []
        self.show = show
        self.allow = allow
        self.extra = extra

    def allowed(self, rule, path, text):
        for r, p, m in self.allow:
            if r == rule and re.fullmatch(p, path or "") and re.fullmatch(m, text):
                return True
        return False

    def add(self, rule, where, path, text):
        if self.allowed(rule, path, text):
            return
        if self.show:
            shown, shown_path = text, path
        else:
            # A public CI log must not echo the value, nor a path or ref name that contains it.
            shown, shown_path = "<redacted %d chars>" % len(text), self.redact(path or "")
        self.items.append("%-18s %s %s  %s" % (rule, self.redact(where) if not self.show else where,
                                               shown_path or "-", shown))

    def redact(self, text):
        for _, rx in CONTENT_RULES:
            text = rx.sub("<redacted>", text)
        for rx in self.extra:
            text = rx.sub("<redacted>", text)
        return text


def scan_text(f, where, path, text):
    """Apply the content rules (and the extra private patterns) to text."""
    if "\x00" in text:  # UTF-16 text (Windows resources): drop the NULs and scan that too
        scan_text(f, where, path, text.replace("\x00", ""))
    for name, rx in CONTENT_RULES:
        for m in rx.finditer(text):
            hit = m.group(0)
            if name == "home-path" and m.group(1).lower() in PLACEHOLDER_ACCOUNTS:
                continue
            if name == "cgnat-address" and hit == "100.64." + "0.0" and text[m.end():m.end() + 3] == "/10":
                continue  # the range itself, written as a CIDR, is public knowledge
            if name == "email":
                # A message id in an archive URL (lore.kernel.org/.../T/<id>@host) is not an
                # address: the URL path must run right up to the id, with no query string.
                tok = re.search(r"\S*\Z", text[:m.start()]).group(0)
                if tok.endswith("/") and re.search(ARCHIVE_URL, tok):
                    continue
                low = hit.lower()
                dom = low.rsplit("@", 1)[1]
                if (low in EMAIL_OK_FULL or dom in EMAIL_OK_DOMAINS or IMAGE_SCALE.match(dom)
                        or dom.rsplit(".", 1)[-1] in EMAIL_OK_TLDS):
                    continue
            f.add(name, where, path, hit)
    for rx in f.extra:
        for m in rx.finditer(text):
            f.add("extra-pattern", where, path, m.group(0))


def scan_name(f, where, path):
    if TEMPLATE.search(path):
        return
    for name, rx in NAME_RULES:
        if name in ("ssh-private-key", "env-file") and SOURCE_EXT.search(path):
            continue  # kernel/crypto/id_ed25519.c, docs/.env.md: code and docs, not key material
        if rx.search(path) and not (name == "ssh-private-key" and path.lower().endswith(".pub")):
            f.add(name, where, path, path)


def git(*args, check=True):
    p = subprocess.run(("git",) + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if check and p.returncode != 0:
        sys.stderr.write("git %s failed: %s\n" % (" ".join(args), p.stderr.decode("utf-8", "replace")))
        sys.exit(2)
    return p.stdout


def dec(b):
    return b.decode("utf-8", "replace")


def check_identity(f, where, label, email, committer=False):
    if NOREPLY.match(email) or (committer and email in COMMITTER_EXTRA_OK):
        return
    f.add("identity", where, label, email)


def scan_patch(f, stream, where_of):
    """Scan the added lines of a `git log -p` / `git diff` stream.

    Headers start at column 0 with "diff " or "commit <sha>"; every line inside a
    hunk starts with a +, - or space column, so an added line "++ x" shows up as
    "+++ x" and must not be mistaken for a file header: file headers are only
    recognised outside a hunk.
    """
    commit = ""
    path = ""
    ncols = 1
    in_hunk = False
    for raw in dec(stream).split("\n"):
        if raw.startswith("diff --git "):
            m = re.match(r"diff --git a/.* b/(.*)$", raw)
            path = m.group(1) if m else ""
            ncols, in_hunk = 1, False
        elif raw.startswith("diff --cc ") or raw.startswith("diff --combined "):
            path = raw.split(" ", 2)[2]
            in_hunk = False
        elif raw.startswith("commit ") and re.fullmatch(r"[0-9a-f]{40}", raw[7:]):
            commit, path, in_hunk = raw[7:47], "", False
        elif raw.startswith("@@"):
            ncols = len(raw) - len(raw.lstrip("@")) - 1
            in_hunk = True
        elif not in_hunk and (raw.startswith("+++ ") or raw.startswith("--- ")):
            continue
        elif raw and "+" in raw[:ncols] and "-" not in raw[:ncols]:
            scan_text(f, where_of(commit), path, raw[ncols:])


def mode_history(f, revs):
    refs = dec(git("for-each-ref", "--format=%(refname)")).split()
    if not revs:
        for r in refs:
            scan_text(f, "ref", r, r)
        tags = git("for-each-ref", "--format=%(refname)%1f%(taggeremail)%1f%(taggername)%1f%(contents)%1e",
                   "refs/tags")
        for rec in dec(tags).split("\x1e"):
            if rec.strip():
                ref, email, name, body = (rec.split("\x1f") + ["", "", "", ""])[:4]
                if email:
                    check_identity(f, "tag", ref, email.strip("<>"), committer=True)
                scan_text(f, "tag", ref, name)
                scan_text(f, "tag message", ref, body)
    if not refs:
        return
    sel = tuple(revs) if revs else ("--all",)
    log = dec(git("log", *sel, "--format=%H%x1f%ae%x1f%ce%x1f%an%x1f%cn"))
    for line in log.splitlines():
        sha, ae, ce, an, cn = line.split("\x1f")
        where = "commit " + sha[:10]
        check_identity(f, where, "author", ae)
        check_identity(f, where, "committer", ce, committer=True)
        scan_text(f, where, "author name", an)
        scan_text(f, where, "committer name", cn)
    msgs = git("log", *sel, "-z", "--format=%H%n%B")
    for rec in dec(msgs).split("\0"):
        if rec.strip():
            sha, _, body = rec.partition("\n")
            scan_text(f, "message " + sha[:10], "", body)
    # Records are "commit <sha>" headers followed by the file names of that commit.
    names = git("log", *sel, "--cc", "-z", "--name-only", "--format=commit %H")
    sha = "?"
    for rec in dec(names).split("\0"):
        rec = rec.strip("\n")
        m = re.fullmatch(r"commit ([0-9a-f]{40})", rec)
        if m:
            sha = m.group(1)
        elif rec:
            scan_name(f, "commit " + sha[:10], rec)
            scan_text(f, "commit " + sha[:10], "name", rec)
    patch = git("log", *sel, "--cc", "--text", "-p", "--no-color", "--format=commit %H")
    scan_patch(f, patch, lambda c: "commit " + c[:10])


def mode_tree(f):
    files = git("ls-files", "-z").split(b"\0")
    for raw in files:
        if not raw:
            continue
        path = dec(raw)
        scan_name(f, "tree", path)
        scan_text(f, "tree", "name", path)
        try:
            if os.path.islink(path) or not os.path.isfile(path) or os.path.getsize(path) > MAX_FILE:
                continue
            with open(path, "rb") as fh:
                data = fh.read()
        except OSError:
            continue
        for i, line in enumerate(data.decode("latin-1").split("\n"), 1):
            scan_text(f, "tree line %d" % i, path, line)


def mode_staged(f):
    for line in dec(git("diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z")).split("\0"):
        if line:
            scan_name(f, "staged", line)
            scan_text(f, "staged", "name", line)
    patch = git("diff", "--cached", "--text", "-U0", "--no-color", "--no-ext-diff")
    scan_patch(f, patch, lambda c: "staged")
    for var, committer in (("GIT_AUTHOR_IDENT", False), ("GIT_COMMITTER_IDENT", True)):
        ident = dec(git("var", var, check=False)).strip()
        m = re.search(r"<([^>]*)>", ident)
        if not m:
            f.add("identity", "staged", var, "(none: set user.email)")
        else:
            check_identity(f, "staged", var, m.group(1), committer=committer)


def mode_message(f, path):
    try:
        text = open(path, encoding="utf-8", errors="replace").read()
    except OSError as e:
        sys.stderr.write("cannot read %s: %s\n" % (path, e))
        sys.exit(2)
    scan_text(f, "message", "", "\n".join(l for l in text.split("\n") if not l.startswith("#")))


def load_allow():
    path = os.path.join(HERE, "private-allow.txt")
    out = []
    if os.path.exists(path):
        for n, line in enumerate(open(path, encoding="utf-8"), 1):
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.rstrip("\n").split("\t")
            if len(parts) < 4 or not parts[3].strip("# "):
                sys.stderr.write("%s:%d: need rule<TAB>path<TAB>match<TAB>#reason\n" % (path, n))
                sys.exit(2)
            out.append(tuple(parts[:3]))
    return out


def load_extra():
    path = os.environ.get("C2O_EXTRA_PATTERNS") or os.path.expanduser("~/.config/c2o/private-patterns.txt")
    out = []
    if os.path.isfile(path):
        for line in open(path, encoding="utf-8"):
            line = line.strip()
            if line and not line.startswith("#"):
                out.append(re.compile(line))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--history", action="store_true")
    ap.add_argument("--tree", action="store_true")
    ap.add_argument("--staged", action="store_true")
    ap.add_argument("--rev", action="append", default=[], metavar="REV",
                    help="with --history: scan only commits reachable from REV (repeatable; default --all)")
    ap.add_argument("--message", metavar="FILE", help="scan a commit message file (commit-msg hook)")
    ap.add_argument("--show", action="store_true")
    a = ap.parse_args()
    if not (a.history or a.tree or a.staged or a.message):
        a.history = a.tree = True
    top = dec(git("rev-parse", "--show-toplevel")).strip()
    os.chdir(top)
    f = Findings(a.show, load_allow(), load_extra())
    if a.history:
        mode_history(f, a.rev)
    if a.tree:
        mode_tree(f)
    if a.staged:
        mode_staged(f)
    if a.message:
        mode_message(f, a.message)
    seen = set()
    uniq = [i for i in f.items if not (i in seen or seen.add(i))]
    for i in uniq:
        print("PRIVATE " + i)
    if uniq:
        print("check-private: %d finding(s). Remove the value (and rewrite history if it was committed)." % len(uniq))
        return 1
    print("check-private: clean (%s)" % ", ".join(k for k in ("history", "tree", "staged", "message") if getattr(a, k)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
