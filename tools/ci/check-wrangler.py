#!/usr/bin/env python3
"""Check that a wrangler config (wrangler.jsonc) holds no secret-looking value.

Usage: check-wrangler.py website-c2o/wrangler.jsonc
Fails (exit 1) on:
  - a key that names a secret (token, secret, password, api key, private key)
  - account_id / zone_id: not secrets, but they do not belong in a public file
    (use CLOUDFLARE_ACCOUNT_ID at deploy time)
  - a `vars` entry that is not a plain public setting: values under `vars` are
    shipped in the clear, so a long random-looking one is flagged
  - any string value that looks like a token (long, no spaces, high entropy),
    or matches a known credential shape
Secrets belong in `wrangler secret put`, never in this file.
Exit 2: file unreadable or not JSONC.
"""
import json
import math
import re
import sys

SECRET_KEY = re.compile(r"(?i)(token|secret|passw(or)?d|api[_-]?key|private[_-]?key|credential|auth[_-]?key)")
FORBIDDEN_KEYS = {"account_id", "zone_id"}
SHAPES = [
    re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----"),
    re.compile(r"\bAKIA[0-9A-Z]{16}\b"),
    re.compile(r"\bgh[pousr]_[A-Za-z0-9]{30,}\b"),
    re.compile(r"\bxox[abprs]-[A-Za-z0-9-]{10,}"),
    re.compile(r"\bsk-[A-Za-z0-9_-]{20,}"),
    re.compile(r"\bcf[a-z]{0,3}[-_]?[A-Za-z0-9_-]{37,}\b"),
    re.compile(r"[?&](?:token|key|secret|signature|sig)=[^&\s]{8,}", re.I),
    re.compile(r"://[^/\s:@]+:[^/\s@]+@"),
]


def strip_jsonc(text):
    """Remove // and /* */ comments (outside strings) and trailing commas."""
    out, i, n, in_str = [], 0, len(text), False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 1
            elif c == '"':
                in_str = False
        elif c == '"':
            in_str = True
            out.append(c)
        elif text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
            continue
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
            continue
        else:
            out.append(c)
        i += 1
    return re.sub(r",(\s*[}\]])", r"\1", "".join(out))


def entropy(s):
    return -sum(s.count(c) / len(s) * math.log2(s.count(c) / len(s)) for c in set(s))


def walk(node, path, problems):
    if isinstance(node, dict):
        for k, v in node.items():
            here = "%s.%s" % (path, k) if path else k
            if k in FORBIDDEN_KEYS:
                problems.append("%s: keep account and zone ids out of the public file" % here)
            elif SECRET_KEY.search(k) and not isinstance(v, (dict, list)) and k not in ("$schema",):
                problems.append("%s: key names a secret; use `wrangler secret put`" % here)
            walk(v, here, problems)
    elif isinstance(node, list):
        for i, v in enumerate(node):
            walk(v, "%s[%d]" % (path, i), problems)
    elif isinstance(node, str):
        for rx in SHAPES:
            if rx.search(node):
                problems.append("%s: matches a credential shape" % path)
                return
        plain = not re.search(r"\s", node) and not node.startswith(("./", "../", "/")) and "://" not in node
        if plain and len(node) >= 24 and entropy(node) >= 4.0:
            problems.append("%s: long random-looking value (%d chars)" % (path, len(node)))


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    try:
        cfg = json.loads(strip_jsonc(open(argv[1], encoding="utf-8").read()))
    except (OSError, ValueError) as e:
        sys.stderr.write("cannot read %s: %s\n" % (argv[1], e))
        return 2
    problems = []
    walk(cfg, "", problems)
    for p in problems:
        print("wrangler config: " + p)
    if problems:
        return 1
    print("wrangler config: no secret-looking value in %s" % argv[1])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
