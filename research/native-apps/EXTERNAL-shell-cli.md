# External notes: shells and command-line design

**Date:** 2026-12-01
**Researcher:** Haiku agent for session apps

Facts are sourced. Anything not confirmed by a source is marked **unverified**. No code is included. Search depth was limited (about 25 searches and 1 fetch); treat gaps as open items, not as negative findings.

## 1. Small shells: size, licence, POSIX level

- **dash** (Debian Almquist shell): described as a POSIX-compliant `/bin/sh` aimed at being as small as possible; bash is only "mostly" POSIX, so dash is not bash-compatible. Debian package: 94.9 kB package, 276.0 kB installed (one architecture). openSUSE source tarball for dash 0.5.12: about 240 KB. Statically linked builds are much larger than dynamic ones (2007 Arch list post; figure cut off). Often faster than bash for scripts (multiple sources; no benchmark numbers taken). Useful as a POSIX-syntax checker. Licence: BSD-style (unverified exact wording). Line count: **not found**.
- **BusyBox ash / hush**: BusyBox defaults to ash (Almquist); hush is the smaller alternative for customisation. No per-shell size figure found.
- **toybox sh (toysh)**: Toybox goals are simplicity, smallness, speed and standard compliance. No size figure found for its shell.
- **mksh**: Android used mksh from Ice Cream Sandwich onward, before that ash. No size or POSIX-level numbers found.
- **yash, oil/ysh, nushell, elvish**: Oil publishes per-shell POSIX spec-test result pages (e.g. a 0.9.9 page: 54 passed, 26 OK, 6 not implemented, 3 BUG, 1 failed under osh; a 0.11.0 page for a C++ build: 49 passed, 6 OK, 0 not implemented, 0 BUG, 11 failed). Oil's licence: only a secondhand statement (Apache-2.0, quoted by another project); **unverified** against Oil's own repo. Nushell: see section 3. yash and elvish: not searched.
- **fish**: GPL-2.0 for the core project; bundled components use Apache-2.0 and BSD-2-Clause (Debian copyright file, FreeBSD port). Not POSIX; its own language. Not measured.
- **Binary size / LOC / start-up time for all of the above**: **not found** in this pass. Measuring needs the same toolchain and flags, stripped sizes, and a fixed script; a plan item, not a fact.
- **BusyBox vs Toybox whole-binary sizes**: a third-party Rust clone project (armybox) reports about 500 KB for Toybox and 2.4 MB for BusyBox. Its own numbers, whole binaries, unverified.

## 2. Line-editing libraries

- **linenoise** (Salvatore Sanfilippo): BSD licence (one mirror says BSD-2-Clause). Small: older descriptions cite about 1,100 lines, a later one about 850 lines (comments and blanks excluded; version-dependent). Features: single-line by default, multi-line via an API call; history; completion callbacks; hints shown right of the prompt; uses only a VT100 subset (ANSI.SYS compatible). Later versions add a mode to hide and restore the prompt around async output. Used by Redis and others. Fork **linenoise-ng** adds UTF-8 awareness and a C++ internal implementation.
- **libedit / editline** (BSD): BSD licence; the libedit-based `editline` is the readline replacement in BSD systems. Features, size and UTF-8 handling: **not searched** in this pass.
- **replxx**: C/C++ library, BSD licence. Single and multi-line editing with the usual key bindings; history; completion; syntax highlighting; hints; UTF-8 aware; uses a VT100 subset; targets Unix and Windows. Several forks exist (GerHobbelt, alexplevako, an archived Lix fork). Check upstream for current status.
- **isocline**: pure C, Unix/Windows/macOS, minimal ANSI escapes. Licence: MIT per one Haskell-binding doc (Copyright 2021 Daan Leijen). Multi-line editing described as good. History and UTF-8 support: **unverified**. Size: **not found**.
- **rustyline** (Rust, linenoise-inspired): feature list exists in its repo (Features.md); not read in this pass.

## 3. Structured output: shells and conventions

- **nushell**: values are records (key-value, JSON-like object syntax, accessed with a dot before a string) and tables (lists of records; any list command works on tables). Pipelines pass tables and records between commands (`where`, `select`, `sort-by` act on structure). `open` auto-detects JSON, CSV, TOML, YAML, XML, Excel, SQLite and parses to tables or records. Source: nushell.sh book (Working with Tables; Navigating Structured Data; Pipelines; Data Formats).
- **PowerShell** (language design only): source is MIT-licensed on GitHub (PowerShell/PowerShell); the Windows component is proprietary (Wikipedia). Pipeline passes .NET objects, not text. Internals of the object pipeline: not read in this pass.
- **Trade-offs (general, from the sources above and common practice)**:
  - Byte streams (classic Unix): every tool shares one format; composable with any language; parsing is each tool's problem; fragile when output is meant for humans.
  - Structured pipelines (nushell, PowerShell): typed fields, no text parsing; need a shared value model, a serialisation story for external tools, and more shell code.
  - Middle road: byte streams plus a machine flag (`--json`) on each tool.
- **`--json` in the wild** (verified only where noted):
  - `lsblk -J` / `--json`: JSON output; tree nesting as a `children[]` array; `--list-columns` gives column names in machine-readable form (util-linux man page).
  - `ip -j` (iproute2): **unverified**; search did not return the iproute2 man page. Check `ip(8)`.
  - `gh` (`--json` with field selection), `kubectl -o json`, `systemctl --output=json`: named in the brief; **not re-verified** in this pass.
  - Third-party `jc` converts output of many commands to JSON (github.com/kellyjonbrazil/jc).
- **JSON Lines** (jsonlines.org): UTF-8; each line is one valid JSON value; lines end with `\n`; blank lines not allowed. Extension `.jsonl`. NDJSON is similar but allows blank lines (jsonlines.org). Suited to streams processed one record at a time.
- **CLI guidance on machine output** (clig.dev, Output): "Have machine-readable output where it does not impact usability"; "Display output as formatted JSON if `--json` is passed"; when human formatting breaks parsing, offer a `--plain` tabular mode.

## 4. CLI design guidelines

- **clig.dev** (Command Line Interface Guidelines; authors Prasad, Firshman, Tashian, Parish; design Hurrell; CC BY-SA 4.0; repo cli-guidelines/cli-guidelines). Relevant points, quoted briefly:
  - Exit codes: "Return zero exit code on success, non-zero on failure." "Map the non-zero exit codes to the most important failure modes." Usage-error code is not stated as a number; see sysexits below.
  - Errors: "Catch errors and rewrite them for humans." "Signal-to-noise ratio is crucial." "Make it effortless to submit bug reports."
  - Colour: "Use color with intention." Disable when stdout/stderr is not a TTY, when `NO_COLOR` is set to a non-empty value, when `TERM` is `dumb`, or when `--no-color` is passed.
  - Paging: use a pager (e.g. `less`) for large output, only when stdin/stdout is an interactive terminal.
  - Help: "Display concise help text by default." "Show full help when `-h` and `--help` are passed." Full-length versions of all flags. `--version` listed as a common flag.
  - Streams: send output to stdout; messaging to stderr; "Don't treat stderr like a log file, at least not by default."
- **NO_COLOR** (no-color.org; quoted via secondary sources): a hint to software, not terminals, to suppress ANSI colour. Presence of the variable, regardless of value, is the rule in most implementations; one Rust crate treats an empty value as not set, so implementations differ. CMake's docs say NO_COLOR takes precedence over CLICOLOR and CLICOLOR_FORCE.
- **GNU Coding Standards** (updated 2024-05-26; gnu.org/prep/standards): programs should support `--help` and `--version`. `--help`: brief usage on stdout, exit 0, other options ignored, only on explicit request (not on bad usage), ends with a "Report bugs to" line. `--version`: stdout, name, version, origin, legal status; newer standards add bug-report address and home page.
- **POSIX utility syntax guidelines**: **not searched** in this pass.
- **Exit codes, sysexits.h**: `EX_USAGE` is 64; codes start at EX__BASE 64 to avoid clashing with ordinary statuses; origin 4.0BSD (deliverymail). Status is contested: FreeBSD marks the interface deprecated and non-portable; OpenBSD warns the codes are non-portable and says do not use them; older NetBSD and Apple pages present them as preferred. Man pages: `sysexits.h(3head)` on Linux, `sysexits(3)` on BSD. Simple 0/1/2 is the common alternative (the conventional "2 for usage" in many tools; **unverified** as a universal rule).
- **Errors that say what to do**: clig.dev covers this under Errors (above). Concrete examples and style rules: not searched.
- **12-factor CLI ideas**: not searched.

## 5. Completion specs

- **Fig / withfig/autocomplete**: a completion spec is a declarative schema of subcommands, options and args; suggestions can be generated by running commands or reading files. Official specs are in the withfig/autocomplete repo; local specs go in a per-user folder. Fig's app was macOS-first per one page (may be dated).
- **inshellisense**: the brief says it is a Microsoft project that reuses the Fig spec format outside Fig's app. **Unverified**: search returned no inshellisense pages.
- **fish**: completions are `complete` builtin calls; `-a` gives a fixed candidate list; `__fish_complete_*` functions print newline-separated candidates with descriptions; loaded on demand from `$fish_complete_path` (fishshell docs, "Writing your own completions").
- **clap_complete** (Rust, clap): generates scripts from one `clap::Command` definition, at build time (`generate_to`) or run time (`generate`); a dynamic mode (`COMPLETE=<shell> <bin>` style) calls the program back during completion; docs recommend regenerating the shell hook at shell start rather than writing a static file. Version range 3.x–4.6.x seen; check current crate.
- **cobra** (Go): generates fish completions (`fish_completions.go`) from command definitions (Apache-2.0).
- **carapace**: search returned nothing; **unverified**.
- General pattern: one definition in code produces help, shell completion and man pages; the spec is either generated (clap, cobra) or hand-written per shell (fish, zsh, bash).

## 6. Help pages

- **man / mdoc**: long-form reference, one page per command; mdoc is the BSD macro package with semantic markup. Searched only indirectly in this pass.
- **tldr-pages**: community, example-first pages ("too long; didn't read"); complements man, does not replace it; covers Linux, macOS, SunOS and Windows commands; accessed via clients (Node, Python). Alternatives mentioned: navi (interactive cheat sheets), bro-pages (deprecated).
- **`--help` generated from the same definition**: the GNU rule (brief, stdout, exit 0) and clig.dev (concise by default, full with `--help`) suggest: one definition produces short help, long help and completions. Several generators (clap, cobra) do this.

## 7. Privilege elevation

- **sudo**: long, complex policy language; setuid-root binary. **CVE-2021-3156 (Baron Samedit)**: heap-based buffer overflow via sudoedit's escape handling in shell mode (`-s`/`-i`); affected sudo 1.7.7–1.7.10p9, 1.8.2–1.8.31p2, 1.9.0–1.9.5p1; fixed in 1.9.5p2 (Qualys advisory 2021-01-26; sudo.ws alert; Rapid7). Lesson: a local, unprivileged user gets root from parsing of attacker-controlled input in a setuid binary.
- **CVE-2023-22809**: sudoedit honours extra `--` in user-set environment (e.g. EDITOR) and can edit files the sudoers rule did not allow; affects sudo <= 1.9.12p1; fixed in 1.9.12p2; CVSS 7.8 (Ubuntu). Lesson: argument and environment injection into an editor command is a privilege boundary. (One third-party page wrongly described it as "appending files"; primary sources differ.)
- **doas** (OpenBSD, Ted Unangst, 2015; default in OpenBSD 5.8): deliberately smaller than sudo, reduced feature set, config syntax inspired by packet-filter rules. Line counts reported by a DEV article: doas.c 498, parse.y 354, env.c 235 (**unverified**; check the OpenBSD tree). OpenDoas is a Linux port.
- **run0** (systemd 256, 2024): not setuid. Runs the command as a transient service forked from the service manager with no inherited credentials, in a fresh pseudo-tty; authenticates via polkit (wheel group allows own-user auth); usable where NoNewPrivileges blocks setuid. Later releases added `--via-shell`, `--empower`, and polkit timestamp revocation (versions 258, 259, 262 per man pages).
- **Design lessons from these sources**: keep the setuid surface minimal; avoid parsing attacker-set environment in privileged code; keep feature set small; use the service manager or an authority (polkit) rather than a setuid parser where possible.

## Gaps and open items

- Shell sizes, LOC, start-up times: not measured (plan a same-toolchain comparison).
- isocline and libedit feature details, UTF-8 status: not confirmed.
- inshellisense and carapace: not confirmed.
- `ip -j`, `gh --json`, `kubectl -o json`, `systemctl --output=json`: not re-verified against man pages.
- POSIX utility syntax guidelines, mdoc details, 12-factor CLI, error-message examples: not searched.
- yash, elvish, mksh POSIX level: not searched.

## Sources

Only https://clig.dev/ was opened as a full page. All other entries were read as search-result snippets on 2026-12-01 and should be opened before a claim is relied on in a decision.

- https://mirrors.edge.kernel.org/slackware/slackware64/source/ap/dash/slack-desc (read 2026-12-01)
- https://packages.debian.org/unstable/shells/dash (read 2026-12-01)
- https://wiki.archlinux.org/title/Dash (read 2026-12-01)
- https://pkgsrc.se/shells/dash (read 2026-12-01)
- https://www.linux-magazine.com/Issues/2024/280/The-Minimalist-Shell (read 2026-12-01)
- https://android.googlesource.com/platform/external/toybox/+/refs/heads/main/www/roadmap.html (read 2026-12-01)
- https://docs.rs/crate/armybox/latest (read 2026-12-01)
- https://oilshell.org/ spec-test result pages, e.g. https://www.oilshell.org/release/0.9.9/test/spec.wwz/survey/bugs.html and https://www.oilshell.org/release/0.11.0/test/spec.wwz/cpp/toysh-posix.html (read 2026-12-01)
- https://github.com/oilshell/oil/wiki/Spec-Tests (read 2026-12-01)
- https://tracker.debian.org/media/packages/f/fish/copyright-4.7.1-2 (read 2026-12-01)
- https://www.freshports.org/shells/fish (read 2026-12-01)
- https://fishshell.com/docs/2.5/license.html (read 2026-12-01)
- https://sources.debian.org/src/fish/4.2.1-3.1/user_doc/html/completions.html (read 2026-12-01)
- https://github.com/PowerShell/PowerShell (read 2026-12-01)
- https://www.wikipedia.org/wiki/Cmdlet (read 2026-12-01)
- https://www.nushell.sh/book/working_with_tables.html (read 2026-12-01)
- https://www.nushell.sh/book/navigating_structured_data.html (read 2026-12-01)
- https://www.nushell.sh/book/nu_fundamentals.html (read 2026-12-01)
- https://jsonlines.org/ (read 2026-12-01)
- https://man.archlinux.org/man/lsblk.8.en (read 2026-12-01)
- https://github.com/kellyjonbrazil/jc (read 2026-12-01)
- https://clig.dev/ (read 2026-12-01)
- https://github.com/cli-guidelines/cli-guidelines (read 2026-12-01)
- https://www.no-color.org (read 2026-12-01; content via secondary quotes, see below)
- https://github.com/jcs/no_color (read 2026-12-01)
- https://cmake.org/cmake/help/v4.4/_sources/envvar/NO_COLOR.rst.txt (read 2026-12-01)
- https://www.gnu.org/prep/standards/html_node/Command_002dLine-Interfaces.html (read 2026-12-01)
- https://www.gnu.org/prep/standards/html_node/_002d_002dversion.html (read 2026-12-01)
- https://man.openbsd.org/sysexits (read 2026-12-01)
- https://man.freebsd.org/sysexits (read 2026-12-01)
- https://man.netbsd.org/NetBSD-6.0/sysexits.3 (read 2026-12-01)
- https://www.man7.org/linux//man-pages/man3/sysexits.h.3head.html (read 2026-12-01)
- https://github.com/antirez/linenoise via mirror https://download.redis.io/redis-stable/deps/linenoise/README.markdown (read 2026-12-01)
- https://github.com/fbbdev/linenoise-ng (read 2026-12-01)
- https://github.com/fnxweb/replxx (read 2026-12-01)
- https://hackage.haskell.org/package/isocline/docs/System-Console-Isocline.html (read 2026-12-01)
- https://docs.rs/crate/rustyline/latest/source/Features.md (read 2026-12-01)
- https://github.com/withfig/autocomplete (read 2026-12-01)
- https://docs.rs/crate/clap_complete/4.6.2/source/src/env/shells.rs (read 2026-12-01)
- https://docs.rs/clap_complete (read 2026-12-01)
- https://github.com/spf13/cobra/blob/main/fish_completions.go (read 2026-12-01)
- https://www.github.com/elves/posixsh (read 2026-12-01)
- https://en.wikipedia.org/wiki/TLDR_Pages (read 2026-12-01)
- https://man.archlinux.org/man/core/systemd/run0.1.en (read 2026-12-01)
- https://www.freedesktop.org/software/systemd/man/run0 (read 2026-12-01)
- https://blog.qualys.com/vulnerabilities-research/2021/01/26/cve-2021-3156-heap-based-buffer-overflow-in-sudo (read 2026-12-01)
- https://www.rapid7.com/blog/post/ra-cve-2021-3156-baron-samedit-analysis/ (read 2026-12-01)
- https://sudo.ws/alerts/unescape_overflow.html (read 2026-12-01)
- https://nvd.nist.gov/vuln/detail/CVE-2023-22809 (read 2026-12-01)
- https://sudo.ws/security/advisories/sudoedit_any (read 2026-12-01)
- https://seclists.org/oss-sec/2023/q1/42 (read 2026-12-01)
- https://dev.to/vivian-voss/doas-3f16 (read 2026-12-01; line counts unverified)
- https://en.wikipedia.org/wiki/Doas (read 2026-12-01)
