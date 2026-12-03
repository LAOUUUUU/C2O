#!/usr/bin/env python3
"""Hardening lint for .github/workflows/*.yml and local composite actions.

A text-level check (no YAML library needed on the runner) that keeps the
rules from drifting when someone edits a workflow:
  - top-level `permissions:` that is exactly `contents: read`, job-level permissions only from
    a short allowlist (contents/actions read, security-events and id-token write), and a
    top-level `concurrency:`
  - no pull_request_target / workflow_run trigger, no `secrets.` reference, no github-script
  - every job has timeout-minutes
  - every `uses:` of an outside action is pinned to a 40-hex commit SHA with a
    `# vX.Y.Z` comment; local `./` actions are fine
  - every actions/checkout sets `persist-credentials: false`
  - no `${{ ... }}` inside a `run:` script (pass values through `env:` instead,
    so untrusted text can never become shell code)
Usage: lint-workflows.py [files...]   (default: all workflows and actions)
"""
import glob
import re
import sys


def indent(line):
    return len(line) - len(line.lstrip(" "))


def lint(path):
    errs = []
    lines = open(path, encoding="utf-8").read().split("\n")
    code = [(i + 1, l) for i, l in enumerate(lines) if not l.lstrip().startswith("#")]
    text = "\n".join(l for _, l in code)
    is_action = path.endswith(("action.yml", "action.yaml"))

    def err(n, msg):
        errs.append("%s:%s: %s" % (path, n, msg))

    if not is_action:
        if not re.search(r"(?m)^permissions:\s*\n  contents: read\s*$", text):
            err(1, "top-level `permissions:` with `contents: read` is required")
        if not re.search(r"(?m)^concurrency:", text):
            err(1, "top-level `concurrency:` is required")
        jobs = len(re.findall(r"(?m)^    runs-on:", text))
        if jobs != len(re.findall(r"(?m)^    timeout-minutes:", text)):
            err(1, "every job needs `timeout-minutes:`")
        for trig in ("pull_request_target", "workflow_run"):
            if re.search(r"(?m)^\s*[\"']?%s[\"']?\s*:" % trig, text) or re.search(r"\bon:.*\b%s\b" % trig, text):
                err(1, "trigger %s is not allowed" % trig)
        # Top level: only `contents: read`. Jobs: only the scopes CodeQL and Scorecard need.
        top = re.search(r"(?m)^permissions:\s*\n((?:  .*\n)+)", text)
        if top and [l.strip() for l in top.group(1).splitlines() if l.strip()] != ["contents: read"]:
            err(1, "top-level permissions must be exactly `contents: read`")
        allowed = {"contents: read", "actions: read", "security-events: write", "id-token: write"}
        for m in re.finditer(r"(?m)^    permissions:[ \t]*(.*)\n((?:      .*\n)*)", text):
            if m.group(1).strip():
                err(1, "job permissions must be an explicit block, not `%s`" % m.group(1).strip())
            for l in m.group(2).splitlines():
                if l.split("#")[0].strip() and l.split("#")[0].strip() not in allowed:
                    err(1, "job permission `%s` is not on the allowlist" % l.split("#")[0].strip())
    for n, l in code:
        if re.search(r"\bsecrets\.|\bsecrets:\s*inherit", l):
            err(n, "no secrets may be used")
        m = re.search(r"\buses:\s*(\S+)", l)
        if m and "actions/github-script" in m.group(1):
            err(n, "actions/github-script is not allowed (a script body is code)")
        if m and not m.group(1).startswith("./"):
            if not re.search(r"@[0-9a-f]{40}\s+#\s*v?\d", l):
                err(n, "pin `%s` to a full commit SHA with a `# vX.Y.Z` comment" % m.group(1))
    # checkout needs persist-credentials: false in its `with:` block
    for idx, (n, l) in enumerate(code):
        if re.search(r"uses:\s*actions/checkout@", l):
            base = indent(l)
            block = []
            for _, nl in code[idx + 1:]:
                if nl.strip() and indent(nl) < base:
                    break
                if nl.strip().startswith("- ") and indent(nl) <= base:
                    break
                block.append(nl)
            if not any(re.search(r"persist-credentials:\s*false\s*$", b) for b in block):
                err(n, "actions/checkout needs `persist-credentials: false`")
    # no ${{ }} inside run scripts
    i = 0
    while i < len(lines):
        l = lines[i]
        m = re.match(r"^(\s*)(?:- )?(?:run|script):\s*(.*)$", l)
        if m and not l.lstrip().startswith("#"):
            base = len(m.group(1)) + (2 if l.lstrip().startswith("- ") else 0)
            body = [(i + 1, m.group(2))]
            j = i + 1
            while j < len(lines) and (not lines[j].strip() or indent(lines[j]) > base):
                body.append((j + 1, lines[j]))
                j += 1
            for n, b in body:
                if "${{" in b and not b.lstrip().startswith("#"):
                    err(n, "no ${{ }} inside `run:`; pass it through `env:`")
            i = j
            continue
        i += 1
    return errs


def main(argv):
    files = argv[1:] or sorted(glob.glob(".github/workflows/*.yml") + glob.glob(".github/workflows/*.yaml")
                               + glob.glob(".github/actions/*/action.yml"))
    if not files:
        print("lint-workflows: no files")
        return 2
    errs = [e for f in files for e in lint(f)]
    for e in errs:
        print(e)
    print("lint-workflows: %d file(s), %d problem(s)" % (len(files), len(errs)))
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
