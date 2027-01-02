# tools/ci/

Checks that keep the public repository free of private values and its workflows hardened. They run in GitHub Actions (`.github/workflows/`) and, for the first group, as local git hooks. Overview: [docs/modules/ci.md](../../docs/modules/ci.md); decision [013](../../docs/decisions/013-ci-and-leak-checks.md). Needs `python3` and `git` only.

## Files
| File | What |
|---|---|
| [check-private.sh](check-private.sh), [check_private.py](check_private.py) | The private-values checker. `--history [--rev REV...]`, `--tree`, `--staged`, `--message FILE`, `--show` (default output is redacted). No arguments: history and tree. Exit 0 clean, 1 findings, 2 error. Patterns only; the real values go in `~/.config/c2o/private-patterns.txt` (or `$C2O_EXTRA_PATTERNS`), outside the repo. |
| [private-allow.txt](private-allow.txt) | Allowlist: `rule<TAB>path regex<TAB>match regex<TAB>#reason`, each regex fully matched. Only reviewed false positives go in, as narrow as possible (today: the invented users of the account tests). |
| [test-check-private.sh](test-check-private.sh) | Plants bad commits in scratch repositories (every rule, deleted-but-in-history, messages, identities, branches, staged, binary files) and checks they are caught and clean content passes. |
| [check-wrangler.py](check-wrangler.py) | Fails on a secret-looking value, `account_id`/`zone_id` or URL credentials in `wrangler.jsonc`. |
| [lint-workflows.py](lint-workflows.py) | Hardening lint for the workflows: read-only permissions, concurrency, timeouts, SHA pins with version comments, `persist-credentials: false`, no secrets, no `pull_request_target`, no `${{ }}` inside `run:`. |
| [test-tools.sh](test-tools.sh) | Tests for the wrangler check and the workflow lint. |
| [pre-commit-private.sh](pre-commit-private.sh) | The local hook body (staged change, commit message, or the commits being pushed): runs `check-private.sh`, then every executable `*.sh` in `~/.config/c2o/hooks.d/` (your own private checks). |
| [install-hooks.sh](install-hooks.sh) | Writes `pre-commit`, `pre-merge-commit`, `commit-msg` and `pre-push` into this clone's hooks folder; leaves a hook it did not write alone unless `--force`. |
