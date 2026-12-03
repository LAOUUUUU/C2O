# CI and leak checks

What runs on GitHub and locally to keep the public repository clean and green. Decision: [013](../decisions/013-ci-and-leak-checks.md). Settings proposal: [research/ci-security/SETTINGS.md](../../research/ci-security/SETTINGS.md). Sources: [research/ci-security/RESEARCH.md](../../research/ci-security/RESEARCH.md).

## Workflows (`.github/workflows/`)
All have read-only `contents` permission, concurrency groups, job timeouts, SHA-pinned actions, `persist-credentials: false`, no secrets, no `pull_request_target`.

| Workflow | Runs on | Jobs |
|---|---|---|
| `leaks.yml` | push to main/dev, every pull request, weekly, by hand | `gitleaks (full history)` (pinned release binary, `.gitleaks.toml`, `--redact`); `private values (history, tree, self-test)` (`tools/ci/test-check-private.sh`, then `check-private.sh --history --tree`); `workflow hardening lint` (`tools/ci/test-tools.sh`, `lint-workflows.py`) |
| `build.yml` | push to main/dev, pull requests, by hand | `test-host`, `test-k7`, `test-boot` on `ubuntu-24.04-arm`, each `make -j4 <target>` after `.github/actions/setup-toolchain` (clang 18, lld, llvm tools, QEMU; apt downloads cached) |
| `website.yml` | the same, only when `website-c2o/**`, `docs/**`, `tools/ci/check-wrangler.py` or the workflow change | `check-wrangler.py` on `wrangler.jsonc`; `npm ci --ignore-scripts`, `npm run typecheck`, `npm test`, `npm audit --audit-level=high`. **No deploy.** |
| `codeql.yml` | push to main/dev, pull requests, weekly | `analyze (c-cpp)` (manual build: `make build/c2o.img`), `analyze (javascript-typescript)` (no build); `security-events: write` on the job |
| `scorecard.yml` | push to main, weekly, branch-rule changes | OpenSSF Scorecard, published and uploaded as SARIF; `security-events: write`, `id-token: write` on the job |

`.github/dependabot.yml`: weekly npm updates for `website-c2o` and github-actions updates (workflows and the local composite action), with a 7-day cooldown.

## Tools (`tools/ci/`)
| File | What |
|---|---|
| `check-private.sh` / `check_private.py` | Pattern check, modes `--history [--rev R...]`, `--tree`, `--staged`, `--message FILE`, `--show`. Rules: home paths (`/Users/<x>`, `/home/<x>`, placeholders like `<name>`, `runner`, `user` allowed); the whole Tailscale CGNAT range (CIDR /10 starting at 100.64) and Tailscale's IPv6 prefix; the tailnet DNS suffix and `tail<6 hex with a digit>` ids; e-mail addresses (only no-reply, `example.*`, reserved TLDs, `git@github.com`, and message ids inside archive URLs pass); private-key blocks; key/env/config file names (`.env*`, `.dev.vars*`, `box.conf`, `keys/`, `*.pem`, `*.key`, ...; `*.example` templates pass); commit author/committer/tagger identities (no-reply only; `noreply@github.com` for committers); branch and tag names; commit messages. Optional private patterns file `~/.config/c2o/private-patterns.txt` (or `$C2O_EXTRA_PATTERNS`). Allowlist `private-allow.txt` (empty today). |
| `test-check-private.sh` | Plants bad commits in scratch repos (67 checks: every rule, path and file-name variants, `++` lines, tag messages, UTF-16, redaction) and expects each caught (and placeholders passed). |
| `check-wrangler.py` | Fails on a secret-named key, `account_id`/`zone_id`, a random-looking long string, a credential shape or URL credentials in `wrangler.jsonc`. |
| `lint-workflows.py` | The hardening rules above, as text checks (no YAML library). |
| `test-tools.sh` | Self-test for the last two. |
| `pre-commit-private.sh`, `install-hooks.sh` | The local hooks: `install-hooks.sh` writes `pre-commit`, `pre-merge-commit`, `commit-msg` and `pre-push` into this clone's hooks folder (shared by its worktrees; a worktree whose branch lacks the script skips the check with a warning). They run `check-private.sh` (staged change, message, or the commits being pushed) and then every executable `*.sh` in `~/.config/c2o/hooks.d/` (private checks that must not be written into the repo). `pre-push` is the last stop for commits that skipped `pre-commit` (merge, cherry-pick, rebase). |

## Run it locally
```sh
tools/ci/test-check-private.sh && tools/ci/test-tools.sh   # the checkers' own tests
tools/ci/check-private.sh                                  # whole history of every local ref + tree
tools/ci/check-private.sh --history --rev origin/main --rev origin/dev   # only what is published
tools/ci/install-hooks.sh                                  # pre-commit + commit-msg hooks
```
`--all` includes unpushed local branches: a branch that still has a leak you meant to rewrite will (correctly) report it.

## Limits worth knowing
- A pull request can edit the checkers that judge it; only review stops that (a `CODEOWNERS` entry for `tools/ci/`, `.github/` and `.gitleaks.toml` is in SETTINGS.md).
- The identity rule is checked on the pull request's own commits (the workflow checks out the head commit, not GitHub's merge commit), and a squash-merge by an outside contributor keeps their author address in `main`.
- `--all` (the default) includes unpushed local branches: a branch with a leak you mean to rewrite reports it, as it should.

## Known first-run risks (not testable on the Mac)
1. **QEMU 8.2.2** on Ubuntu 24.04 versus 11.1.3 on the Mac: a boot case may differ. If so, build a newer QEMU (cached) or move to `ubuntu-26.04-arm`.
2. **clang 18** versus Apple clang with `-Werror`: a new warning may stop the build.
3. **CodeQL tracing** a `--target=aarch64-none-elf` compile is undocumented: if `analyze (c-cpp)` extracts nothing, switch its `build-mode` to `none` in `codeql.yml`.
4. `npm audit` fails today on a `ws` advisory in dev tooling (see RESEARCH.md); the website lane adds an override.
5. Dependabot's `directories:` for `github-actions` and `cooldown` were taken from the options reference; a typo shows under Insights → Dependency graph → Dependabot.
Run each workflow once by hand (`workflow_dispatch`) before making any check required.
