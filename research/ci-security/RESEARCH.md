# GitHub CI and security for the public repo

Research for the CI and security setup (2026-12-01, by the `ci` session; web lookups by Haiku subagents, action versions and commit SHAs read from the action repositories with `git ls-remote` and the GitHub releases API). Nothing here is applied to GitHub: see [SETTINGS.md](SETTINGS.md) for the settings proposal.

## Settled
| Question | Answer | Source |
|---|---|---|
| gitleaks: action or binary? | **Binary**, pinned and checksum-verified. `gitleaks-action` is commercial-licensed since v2.0.0 (a key is needed for organizations only, not for a personal account's repository), its v3 moves to Node 24, and it adds a dependency we do not need: `gitleaks git` does the same. Current CLI: v8.30.1 (2026-03-21); the asset digest is pinned in `leaks.yml`. The project README says gitleaks is feature-complete and will get security fixes only (the author moves to Betterleaks), so re-check yearly. | github.com/gitleaks/gitleaks-action and gitleaks README (2026-12-01) |
| CodeQL for the freestanding cross build | Build modes are `none`, `autobuild`, `manual`. Manual (advanced setup only) is most accurate and runs the real `make build/c2o.img`; `none` is the fallback if tracing the cross compile ever fails. JavaScript/TypeScript uses `none`. Language ids `c-cpp` and `javascript-typescript`. Needs `security-events: write`. Default and advanced setup exclude each other. **Not verified:** that CodeQL's tracer follows a `clang --target=aarch64-none-elf` compile (docs are silent): the first CI run answers it. | docs.github.com code-scanning pages (2026-12-01) |
| ARM64 Linux runners | Free and unlimited on public repositories (GA 2025-08-07): label `ubuntu-24.04-arm` (also 22.04 and 26.04), 4 vCPU, 16 GB. `ubuntu-latest` is x64 and already Ubuntu 26.04, so every job pins `ubuntu-24.04`/`ubuntu-24.04-arm`. | docs.github.com runner reference, runner-images README |
| QEMU on the runners | Not preinstalled. Ubuntu 24.04's `qemu-system-arm` is 8.2.2 (it ships `qemu-system-aarch64`); the Mac that passes the boot suite today runs QEMU 11.1.3. **Risk:** a boot case may behave differently on 8.2. No KVM (nested virtualisation unsupported): the suite already uses emulation (TCG). | packages.ubuntu.com, GitHub runner docs |
| clang/lld | Runner image has clang 16-18 but no lld; the setup action installs `clang-18 lld-18 llvm-18` and puts `/usr/lib/llvm-18/bin` first (plain tool names there). **Risk:** clang 18 vs the Mac's Apple clang with `-Werror`. | runner-images Ubuntu 24.04 README |
| OpenSSF Scorecard | `ossf/scorecard-action` v2.6.0 (2026-11-19). `publish_results: true` works on public repos with `id-token: write`; the plain `GITHUB_TOKEN` is enough (the Branch-Protection check reads rulesets with it; classic branch protection would need a PAT). | github.com/ossf/scorecard-action |
| Dependabot | `version: 2`; ecosystems `npm` (in `website-c2o`) and `github-actions` (the workflows and the local composite action); `cooldown.default-days` delays brand-new releases; it keeps SHA pins and their `# vX.Y.Z` comment in step. | docs.github.com Dependabot options reference |
| Rulesets | See [SETTINGS.md](SETTINGS.md). | docs.github.com rulesets |

## Pinned actions (full commit SHA, version in a comment)
| Action | Version | Released | SHA |
|---|---|---|---|
| actions/checkout | v7.0.1 | 2026-07-20 | `3d3c42e5aac5ba805825da76410c181273ba90b1` |
| actions/cache | v6.1.0 | 2026-06-26 | `55cc8345863c7cc4c66a329aec7e433d2d1c52a9` |
| actions/setup-node | v7.1.0 | 2026-10-08 | `949feb2413d6458794dcd2491c4babbbce0c15c1` |
| github/codeql-action (init, analyze, upload-sarif) | v4.39.5 | 2026-11-24 | `915412ff23e8b7659517e607487dbeae018f2934` |
| ossf/scorecard-action | v2.6.0 | 2026-11-19 | `23f22cd43608bae7a1f1fa2603d7314dee9538a5` |

Annotated tags were peeled to the commit (the tag object's own SHA is not what a workflow can pin). The inputs each workflow passes were checked against each pinned action's `action.yml`.

## Found while checking
- `npm audit --audit-level=high` on `website-c2o` **fails today**: a high advisory in `ws` (denial of service through unbounded pong replies) reached through `wrangler` and the vitest plugin via `miniflare`, dev tooling only. `npm view ws` shows 8.23.1 is current; an `overrides` entry for `ws` in `website-c2o/package.json` should clear it (the website lane's file, not changed here).
- The website stylesheet's monospace font stack (`website-c2o/public/assets/style.css`, `--mono`) names a proprietary vendor font that C2O has no licence for; C2O's rule is that every font is licensed or drawn for it. Not changed here: the website lane's call.
