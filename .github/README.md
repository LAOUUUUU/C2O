# .github/

GitHub configuration for the public repository. Nothing here is a secret and nothing deploys: see [docs/modules/ci.md](../docs/modules/ci.md) and [decision 011](../docs/decisions/011-ci-and-leak-checks.md).

## Files
| File | What |
|---|---|
| [workflows/leaks.yml](workflows/leaks.yml) | gitleaks and the private-values check over the full history; the workflow hardening lint. |
| [workflows/build.yml](workflows/build.yml) | `test-host`, `test-k7`, `test-boot` on ARM64 Linux. |
| [workflows/website.yml](workflows/website.yml) | The Worker's config check, types, tests and `npm audit`; no deploy. |
| [workflows/codeql.yml](workflows/codeql.yml) | CodeQL for C/C++ (manual build) and JavaScript/TypeScript. |
| [workflows/scorecard.yml](workflows/scorecard.yml) | OpenSSF Scorecard. |
| [actions/setup-toolchain/action.yml](actions/setup-toolchain/action.yml) | Installs clang 18, lld, llvm tools and QEMU (cached downloads) for the build and CodeQL jobs. |
| [dependabot.yml](dependabot.yml) | Weekly npm (`website-c2o`) and github-actions updates. |

Rules for every workflow (checked by `tools/ci/lint-workflows.py`): `permissions: contents: read` at the top, no `pull_request_target`, no secrets, `persist-credentials: false`, outside actions pinned to a full commit SHA with the version in a comment, timeouts and concurrency, no `${{ }}` inside `run:` (use `env:`).
