# Proposed GitHub settings for LAOUUUUU/C2O (NOT applied)

Nothing below has been switched on. Lao approves, then Lao or the coordinator applies it in the repository's **Settings** pages (or with `gh api`). Order matters: push the workflows first, run them once, and only then make checks *required*.

## 1. Security features (Settings → Code security)
| Setting | Proposal | Why |
|---|---|---|
| Secret scanning | **On** | Free for public repositories; GitHub's own partner patterns, independent of gitleaks. |
| Push protection | **On** | Blocks a push that contains a known token shape, before it is public. Confirm in the UI that it is offered for this repo (GitHub's page does not state the price; it is normally free on public repositories). |
| Private vulnerability reporting | **On** | `SECURITY.md` points reporters at it; without it the "Report a vulnerability" button does not exist. |
| Dependabot alerts | **On** | Alerts on npm advisories (the Worker). |
| Dependabot security updates | **On** | Automatic fix PRs for alerts. The *version* updates are the file `.github/dependabot.yml`; nothing to switch on. |
| Code scanning: CodeQL | **Advanced setup** (the workflow file `codeql.yml`); do **not** enable "Default setup" | C/C++ needs the manual build of the cross compile; default setup would override the workflow and block its uploads. If default setup is already on, switch it off first. |
| Grouped security updates / Copilot autofix | optional, off | Not needed. |

## 2. Actions (Settings → Actions → General)
| Setting | Proposal | Why |
|---|---|---|
| Actions permissions | Allow all, **plus "Require actions to be pinned to a full-length commit SHA"** (GitHub changelog 2025-08-15) | Every workflow already pins by SHA (`tools/ci/lint-workflows.py` checks it); the setting makes a future unpinned action fail instead of run. Check the exact wording in the UI. |
| Workflow permissions | **Read repository contents and packages permissions** | Same as the `permissions:` block in each file; the default for a job that forgets one. |
| Allow GitHub Actions to create and approve pull requests | **Off** | No workflow needs it. |
| Fork pull request workflows | **Require approval for all outside collaborators** | A stranger's pull request must not run anything until Lao reads it. (Workflows get no secrets and a read-only token regardless; none uses `pull_request_target`.) |
| Send write tokens / secrets to fork workflows | **Off** (default) | |

There are no repository secrets, variables or environments to create: CI uses none, and deploys stay manual.

## 3. Rulesets (Settings → Rules → Rulesets)
Facts that shape the proposal: the workflow today is *push straight to `dev`, merge `dev` into `main` with a merge commit* (STATUS.md rule 4), all 81 commits are unsigned, and a required status check blocks **direct** pushes (the check cannot have run yet), so a branch that gets direct pushes cannot require checks.

### Ruleset A: `main` (target: branch `main`, enforcement Active)
| Rule | Value |
|---|---|
| Restrict deletions | on |
| Block force pushes | on |
| Require a pull request before merging | on, 0 required approvals (one maintainer), dismiss stale approvals on |
| Require status checks to pass | on, **require branches to be up to date**: on. Checks (see below) |
| Require linear history | **off** (merge commits from `dev` are the documented workflow; turning it on would forbid them) |
| Require signed commits | **off for now** (none are signed). Revisit once Lao sets up SSH signing; then turn on for `main` only. |
| Bypass list | Repository admin (Lao), mode **pull requests only** if the UI offers it, so even Lao's direct push to `main` needs a PR. Confirm the personal-repository options in the UI. |

### Ruleset B: `dev` (target: branch `dev`, Active)
Restrict deletions: on. Block force pushes: on. **Nothing else**: no PR, no required checks (they would block the direct pushes; the checks still run and show red or green on every push).

### Ruleset C: release tags (target: tags `v*`)
Restrict deletions, restrict updates (a tag is never moved), block force pushes.

### Required checks for `main`
Use the exact check names (job names) after one successful run, because GitHub offers only names it has seen:
- `gitleaks (full history)`, `private values (history, tree, self-test)`, `workflow hardening lint` (workflow *leaks*)
- `test-host`, `test-k7`, `test-boot` (workflow *build*)
- `analyze (c-cpp)`, `analyze (javascript-typescript)` (workflow *codeql*; or use the rule "Require code scanning results" for CodeQL instead)

**Do not** require `website (config, types, tests, audit)`: that workflow is path-filtered, so on a pull request that does not touch the website the check never appears and the merge would wait forever. Likewise Scorecard is informational, never required.

Because the required checks run the pull request's own copy of `tools/ci/` and `.gitleaks.toml`, a pull request could weaken them: with one maintainer, reading the diff of those paths is the control.

Extras to consider: "Require secret scanning alerts resolved" (public preview) and a `CODEOWNERS` entry for `.github/`, `tools/ci/` and `.gitleaks.toml`, so a change to the checks themselves is always visible in review (needs "Require review from Code Owners", which for one maintainer means Lao reviews his own pull request; skip unless a second maintainer appears).

## 4. Order of switching on
1. Push `claude/ci-security` content to `dev` (after Lao's yes). In **Actions**, run *leaks*, *build*, *codeql* and *website* once each by hand (`workflow_dispatch`) on `dev`.
2. Fix what the first runs show (see "Known first-run risks" in [../../docs/modules/ci.md](../../docs/modules/ci.md)).
3. Switch on section 1 and section 2.
4. Create the rulesets (Ruleset B and C first, then A once the checks have run on `main`).
5. Scorecard publishes by itself on the next push to `main`; add its badge to the README if wanted.

## 5. Commands, if applied by CLI (illustration, not run)
```sh
gh api -X PATCH repos/LAOUUUUU/C2O --input - <<'JSON'
{"security_and_analysis": {
  "secret_scanning": {"status": "enabled"},
  "secret_scanning_push_protection": {"status": "enabled"}}}
JSON
gh api -X PUT repos/LAOUUUUU/C2O/private-vulnerability-reporting
gh api -X PUT repos/LAOUUUUU/C2O/vulnerability-alerts
gh api -X PUT repos/LAOUUUUU/C2O/automated-security-fixes
```
Rulesets are easier in the UI the first time; export the JSON afterwards if it should live in the repo.
