# 011: GitHub CI and leak checks for the public repository

**Date:** 2026-12-01 · **Status:** accepted by the coordinator's task, **not live**: nothing is pushed, no GitHub setting changed (Lao approves first). Number 011 is the next free one on every branch seen on 2026-12-01 (008 was used twice, by the Mac track and by the hardening branch).

## Decision
- **Leaks are checked two ways, over the full history of every ref**, because a value removed in a later commit is still public: gitleaks (credential shapes; the pinned release binary, checksum-verified, not the commercial-licensed action) and `tools/ci/check-private.sh` (what is specific to C2O: home paths, the whole Tailscale range and names, e-mail addresses, key and environment files, commit identities). Both run in CI and, for the second, as a local pre-commit and commit-msg hook.
- **The checker holds patterns only**, never a real value. The real box address, tailnet name and account names go in a private patterns file outside the repo (`~/.config/c2o/private-patterns.txt`), read locally and absent in CI. Any further check the owner wants to keep out of the repository is a private hook script outside it: the tracked hook calls every executable `*.sh` in `~/.config/c2o/hooks.d/` if the folder exists.
- **CI logs of a public repo are public**: findings print rule, commit, file and a redaction, never the matched text (`--show` is for local use; gitleaks runs with `--redact`).
- **Allowlists are narrow and carry a reason**: path AND value (gitleaks `condition = "AND"`; `tools/ci/private-allow.txt` needs a `#reason`). Today there is one entry: the RFC 8032 test vectors in a research note.
- **Builds run on free ARM64 Linux runners** (`ubuntu-24.04-arm`) with the same `make` targets as the README's local recipe; CodeQL watches the real cross build (manual mode) on x64.
- **Every workflow is hardened the same way and a lint keeps it so**: `permissions: contents: read` (widened per job only for CodeQL and Scorecard), no `pull_request_target`, no secrets, `persist-credentials: false`, every outside action pinned to a full commit SHA with its version in a comment, timeouts and concurrency groups, and no `${{ }}` inside a `run:` script (values go through `env:`).
- **No deploy job.** Deploys of getc2o.com stay manual with a short-lived token that never touches GitHub.
- **Settings are proposed, not applied**: `research/ci-security/SETTINGS.md`.

## Why
The repo went public with 81 commits that a human checked once; a K7 note had already leaked a local path and was rewritten before the push. A pattern check turns that one-time read into a gate. gitleaks alone does not know a Tailscale address or a home path is private. Pinning by SHA and read-only tokens mean a compromised or retagged action cannot write to the repo; the lint means the next edit cannot quietly undo that.

## Costs and limits
- The identity rule is strict: a pull request whose commits carry a real e-mail address fails the private-values check until its author uses a no-reply address. Loosen it (tools/ci/check_private.py `check_identity`) if outside contributors arrive.
- Pattern checks find shapes, not meanings: a leaked account name in prose is only caught through the private patterns file, locally.
- The binary scan reads bytes as text; compressed or encoded content (a zipped note) is not opened.
