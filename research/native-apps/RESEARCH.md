# Research: C2O's native apps and its command family
**Date:** 2026-12-01
**Status:** Plan only, **approved by Lao (2026-12-01)** with the Decisions below. No code. Sonnet (high) critique applied: 25 findings, all real ones fixed. The open questions were decided by the `apps` session at Lao's request (2026-12-01, "answer the questions you can yourself"); see **Decisions**. Lao can change any of them.
**Researcher:** Claude Code (session `apps`, Opus; web research by Haiku agents; critique by Sonnet, effort high, and its findings fixed)

## Question
What are C2O's own default apps and commands, how do they look and behave
as one family, and how are they made "super optimized"? That covers:
the command family (one style: names, flags, `--json`, plain errors,
completion, help) and each command (`admin`, `c2o`, `hub`, `set`/`get`,
`open`, `what`, `logs`, `procs`/`kill`, `net`, `disk`, `users`, `power`,
`resources`); the interactive shell; the first GUI apps (Terminal, Settings,
the resource monitor, and short notes on Files, Text, Image viewer and the
Hub); the kernel and system interfaces they need; budgets for RAM, start-up,
idle CPU and frame time, and how tests measure them; and the options for a
web browser (a decision for Lao, not now). Then a milestone list (A1...) and
the questions only Lao can answer.

## Context
- **Targets** ([docs/roadmap.md](../../docs/roadmap.md), Lao 2026-12-01):
  boots to a GUI; image under 700 MB; the base system under 200 MB of RAM;
  every milestone reports what it costs; anything foreign lives in Hub packs.
- **Today** ([docs/state.md](../../docs/state.md)): K1-K7 on `dev` (boot,
  interrupts, MMU, SMP, EL0 processes, VFS + ramfs + initfs, the console
  line discipline, `/bin/sh` as init, modules and signed packs with
  `/bin/hub list|install|remove`), W0, and K8 part a (exec/personality hooks,
  `envp`, a start-up block through spawn) merge-ready. 64 process slots, one
  thread each (`PROC_MAX` 64), 32 fds each (`C2O_FD_MAX`); `clock_ms` only;
  20 ms round-robin slices; no signals, pipes, `dup`,
  ptys, users, disk, network, wall clock or shared memory.
- **The K6 shell** (`user/sh.c`, 266 lines): splits words (double quotes
  group), runs builtins (`cd pwd ls cat echo` with `>`/`>>`, `mkdir rm exec
  exit help`) or `/bin/<name>`, reaps orphans because it is init. Errors are
  already plain words (`errstr`). It is a bootstrap, not a base to grow.
- **The desktop plan** (`research/desktop/RESEARCH.md` on branch
  `claude/gui-plan-811119`, session `gui`, waiting for Lao): the design
  language **Twinlight** (content opaque, controls in glass; tokens for
  colour, type, radii, springs; accessibility settings), the window server
  and its protocol `c2o-win`, the libraries `c2o-gfx`, `c2o-text`,
  `c2o-ui`, the shell (top bar, launcher bar, overview, search, notices,
  quick settings), milestones **G1-G16 + G-utm**, and kernel items **K11a**
  (shared-memory objects) and **K11b** (channels, wait-many, deadline
  timers, a server priority class). Its first apps table puts Terminal and
  Settings in **G12a**, Files and Text in **G12b**, Image viewer and the Hub
  GUI in **G12c**. Its RAM table gives three open apps **47 MiB** (two
  1280x800 buffers each plus 8 MiB heap); this plan's budgets must fit that.
- **Parallel plan:** session `sysplan` plans networking, users + login +
  `admin` (system side) and the update system. This plan owns the
  **user-facing side** of those commands (names, flags, output, errors,
  help); the services, protocols and permission model are `sysplan`'s. The
  boundary was agreed with `sysplan` on 2026-12-01 (section 5).
- **Kernel plans:** K8 part b (being built: decision 010, calls 25-27
  `mmap`/`munmap`/`mprotect`, regions, demand-zero, file mappings as
  **private copies** read at fault, exec reading programs through a kernel
  view window instead of one heap block), **K9** (threads, futex, user exceptions, signals, pipes, kill
  from outside), **K10** (VFS limits, symlinks/modes/times, rename, RTC wall
  clock, CSPRNG, ns time), the persistent-disk lane (virtio-blk + an on-disk
  file system), the `panicqr` session (a kernel log ring `klog` and a panic
  QR code with a getc2o.com/panic URL).
- **Rule 9** (STATUS.md): the design is described only in C2O's own terms.
  No other system's apps or design are named as a model anywhere in this
  plan, its notes or the commit message.

## Findings

### Internal
- **No libc.** Native programs use `user/lib` (print helpers, syscall
  stubs). Every command here is a static native ELF built against it plus
  the new small libraries this plan proposes. That keeps binaries tiny, but
  any big ported program (a browser engine above all) needs a real C/C++
  runtime first: see section 6.
- **Exec reads the whole program** into one heap block (4 MiB max) today;
  K8 part b replaces that with a kernel view window (programs up to 256
  MiB), still copying file bytes into private pages. Small static commands
  are the fast path either way.
- **Limits that the budgets run into:** 64 processes and 32 fds per process.
  "200 programs" in the budgets below and a Terminal with many tabs need
  both raised (section 3).
- **ELF note types** (owner `C2O`) have a registry with type 2 free, and the
  kernel already parses notes, but a command's completion data is better
  kept in a **non-loaded section**: it is never mapped into the running
  program (no resident memory), though it still takes space in the file
  (and, on today's RAM-only file system, in RAM), so it counts in the size
  gate (A1).
- **`hub remove`'s refusal** is one `C2O_EBUSY` for four causes; saying
  *why* (running programs, a dependent pack, a loaded module) needs
  `pack_list` to report users and dependents (a small Request to the
  kernel lane).
- **Errors are already plain words** in `sh` and `hub`; this plan turns that
  habit into one shared table.
- **The idle kernel itself ticks at 100 Hz** on every CPU (state.md tech
  debt: no tickless idle). "0% idle" therefore needs a kernel item, not just
  careful apps (section 3).

### External (one note per topic, all read 2026-12-01)
- **Terminals** ([EXTERNAL-terminal.md](EXTERNAL-terminal.md)): published
  key-to-screen latencies range from **1.7-1.8 ms** (the fastest measured
  X11 terminals with a typing-latency tool, 2018) through **15 ms** (a GPU
  terminal and a small CPU one, 2018) to **25-31 ms median** on a camera rig with
  **36-111 ms** worst tails; toolkit layers have added 10+ ms in measured
  cases. The fast ones draw as soon as input arrives instead of waiting a
  frame. Memory ran from **about 8 MB** (the smallest) to **30-60 MB**.
  Scrollback defaults: 1,000 to 10,000 lines. One open-source terminal
  hosts every window in one process to share fonts and the glyph cache.
  Box-drawing characters are drawn procedurally by some terminals so they
  meet at cell edges. The common parser is a public **state-machine
  description** (vt100.net), not code. Synchronized output (mode 2026) and
  a progressive keyboard protocol are the modern extras worth having.
- **Stats interfaces** ([EXTERNAL-stats-interfaces.md](EXTERNAL-stats-interfaces.md)):
  text files per process (procfs) make monitors parse text for every process
  at every refresh; summing proportional memory by walking every mapping
  took **8.28 s vs 0.03 s** with a pre-summed file over 1,000 iterations.
  The alternatives are binary: a typed query per object and topic (Zircon's
  `zx_object_get_info`), binary sysctl records, a system-wide snapshot
  call. **Pressure stall information** (time tasks waited for CPU, memory
  or I/O, with thresholds that notify instead of polling) is the most
  useful single signal for "is the machine short of something". Process
  exit can be waited on through a handle (pidfd, kqueue process filter)
  instead of polled. Precise CPU time comes from timestamps at transitions
  rather than tick sampling; the cost of reading the ARM64 counter was not
  found published, so we measure it.
- **Shells and CLIs** ([EXTERNAL-shell-cli.md](EXTERNAL-shell-cli.md)): a
  full line editor fits in **about 850-1,100 lines** (linenoise, BSD);
  structured-pipeline shells exist but are large; the public CLI
  guidelines (clig.dev) say: `--json` for machine output, colour only on a
  TTY and never with `NO_COLOR`, errors rewritten for humans with what to do
  next, concise help by default; JSON Lines for streams; completion and help
  generated from **one declarative definition** is the proven pattern;
  privilege tools are a long CVE history when setuid (two sudo CVEs, 2021
  and 2023), and newer designs avoid setuid by asking a privileged service
  to start the command in a fresh pty.
- **Settings and measuring** ([EXTERNAL-settings-and-measuring.md](EXTERNAL-settings-and-measuring.md)):
  the durable store shape is "typed schemas with defaults + **readers map a
  binary file, one writer service**"; layered defaults < system < user;
  atomic replace by write-temp, fsync, rename, fsync the directory; one big
  mutable hive corrupts on power loss and bloats. Budgets worth borrowing:
  **100 ms** feels instant, **16.67 ms** per frame at 60 Hz, **10 ms** of
  work per animation frame, **50 ms** idle chunks. CI memory and size gates
  work by recording a metric per commit and failing past a baseline with a
  written override.
- **Browser engines** ([EXTERNAL-browser-engines.md](EXTERNAL-browser-engines.md)):
  see section 6.

### Clean-room trail
- Read as descriptions only: the vt100.net parser description (behaviour,
  no code), public man pages and docs for procfs, pidfd, PSI, sysctl,
  Zircon's syscall reference, Microsoft's registry and NtQuery docs, an
  XNU `libproc.h` page on opensource.apple.com (APSL, allowed by
  [CLEANROOM.md](../../docs/CLEANROOM.md) for names and behaviour; nothing
  from it is used: our stats call is our own design). No source code was
  read for any terminal, shell or engine. Every format and protocol in this
  plan is our own.

## Sources
Each EXTERNAL note lists its URLs with the read date (2026-12-01). The main
ones: danluu.com/term-latency, anarc.at's 2018 terminal series, kitty's
performance page, vt100.net/emu/dec_ansi_parser, man7.org (pidfd_open,
proc_pid_smaps), docs.kernel.org PSI, fuchsia.dev zx_object_get_info,
clig.dev, no-color.org, jsonlines.org, docs.gtk.org GSettings, MS Learn
(RegNotifyChangeKeyValue), web.dev RAIL, ladybird.org/posts/alpha,
servo.org and its GitHub releases, wpewebkit.org release notes,
packages.debian.org (sizes), webkit.org/licensing-webkit.

## Recommendation

### 1. The command family

**Changed 2026-12-24 (decision [038](../../docs/decisions/038-one-command.md)):** one command, `c2o`, in one
file, with the short names as links to it, instead of one program for each. The rules below hold.

#### 1.1 One style for every command
| Part | Rule |
|---|---|
| **Names** | Short plain English nouns for things (`procs`, `disk`, `net`, `users`, `logs`, `resources`) and verbs for actions (`open`, `kill`, `set`, `get`). Related actions are subcommands of one noun: `hub install`, `c2o update`, `power off`. No abbreviations in canonical names; short aliases are separate (1.4). |
| **Flags** | Long `--words` always; one-letter forms only for the common ones (`-h`, `-j` = `--json`, `-f` = `--follow`, `-y` = `--yes`, `-q` = `--quiet`, `-a` = `--all`). Values as `--since 10m` or `--since=10m`. `--` ends flags. Every command takes `--help`, `--json`, `--version`; destructive ones take `--yes`. |
| **Human output** | Aligned columns, a header row, sizes in decimal units (`1.2 GB`, exact bytes with `--bytes`), times as "3 min ago" with `--exact` for timestamps. Colour from the terminal palette **only on a TTY**, never when `NO_COLOR` is set or `--color=never`. Nothing decorative: no emoji, no boxes around output. |
| **`--json`** | One JSON value on stdout, always an object with a `"schema"` field (`"c2o.procs/1"`), snake_case keys, **units in key names** (`rss_bytes`, `cpu_ns`, `uptime_ns`), raw numbers (never "1.2 GB"), times as ns since boot plus an RFC 3339 UTC string once a wall clock exists (K10). Streaming commands (`logs -f`, `resources --json --every 1s`, `net --watch`) write **JSON Lines** (one object per line). A schema change bumps the number; fields are only added within a version. |
| **Errors** | One line on stderr: `<command>: <what happened, in plain words>. <what to do>.` Example: `kill: no program number 412 is running. See running ones with: procs`. No errno names or numbers unless `--debug`. With `--json`, stderr gets `{"error":{"code":"not_found","message":"...","hint":"..."}}`. The wording table lives in one place (A1), grown from today's `errstr`. |
| **Exit codes** | `0` done; `1` failed; `2` wrong usage; `3` not allowed (needs admin: the hint says `admin <same command>`); `4` not found; `5` not available (offline, a pack missing, no such hardware); `130` stopped by Ctrl-C. C2O's own small set, documented in `help exit-codes`. |
| **Confirmations** | Only for things that can't be undone (remove a pack, kill another user's program, roll back, power off with unsaved apps). On a TTY: a `[y/N]` question; not on a TTY: refuse with exit 2 unless `--yes`. |
| **Help** | `cmd --help`: usage, one line per flag, three examples (fits 24 lines). `help cmd`: the full page (description, every flag, examples first, exit codes, related commands). Concept pages: `help settings`, `help keys`, `help json`. All generated from the command's spec (1.2) plus a hand-written page; no separate manual format to keep in step. |
| **Speed** | A static native binary per command, no start-up work before parsing; `--help` and `--version` never touch the kernel beyond writing. |
| **Words** | Lao's plain-language style: "program" for a running process in human output (`procs` keeps its short name), "pack", "setting", "update". Strings live in one table per command so translation is possible later. |

#### 1.2 One definition per command: `c2o-cmd`
- Each command has a small text **spec file** (our own format): name,
  summary, subcommands, flags with value kinds, positional arguments,
  examples, exit codes, the help page text.
- A host tool (`tools/mkcmdspec.py`, A1) compiles it into (a) a C table the
  command links (parsing, `--help`, errors are table-driven) and (b) a
  compact binary blob placed in a **non-loaded ELF section `.c2o.cmd`**.
- **The shell completes without running the program:** it reads `.c2o.cmd`
  from the file (cached by path, size and modification time). Value kinds
  name dynamic sources the shell resolves itself: `file`, `dir`,
  `program-number` (from the stats call), `pack` (installed or in the
  index), `setting-key` (from the schemas), `user`, `net-interface`,
  `log-source`. No code from the program runs, so completion is fast and
  safe. The blob is untrusted input (any file can carry a `.c2o.cmd`
  section), so its parser is fuzzed like every other parser, and the
  strings it shows are cleaned (below). Programs from packs (a Windows `.exe`) can ship a spec file under
  `/packs/<name>/share/cmd/`.
- **`c2o-cmd` library** (static, about 20 KiB): argument parser from the
  table, help renderer, the error table, exit codes, TTY detection (fd type
  from `fstat`), a JSON writer with no allocation (streams to fd 1), units
  formatting, column layout, a `[y/N]` prompt, and **one place that cleans
  untrusted text** before it reaches a terminal: program names, file names,
  log messages, pack summaries and completion entries have control
  characters and escape sequences replaced by visible `\x1b`-style marks
  (JSON output escapes them as JSON does). Host-tested and fuzzed (A1).

#### 1.3 The commands
**System side** = whose service or kernel piece answers. "Now" = works on
today's kernel.
| Command | What it does | Data from | Needs |
|---|---|---|---|
| `admin <cmd...>` | runs one command with admin rights after the user proves who they are; `admin shell` opens an admin shell (prompt ends in `#` and shows `admin`); `admin --status` (am I admin, is authentication cached and until when) | `sysplan`'s elevation service over a channel; **no setuid**. Proposed: the service starts the command with the **caller's own fds handed over** (so pipes and binary output work: `admin hub install x.c2pack`, `... \| admin tee`); it asks for the password on the caller's terminal itself; a fresh pty only for `admin shell`. Authentication stays valid **for that login session and terminal** (not for the whole user, or any program of the same user could become admin), 5 minutes from the password, not extended by use (`sysplan`'s `authd`, section 5) | users (`sysplan`), K11b, ptys for `admin shell` |
| `c2o status` | version, build, active and previous system slot, update channel, last check, whether a restart is pending, whether the last boot fell back automatically, packs with updates | `sysplan`'s update service | update system |
| `c2o update` | checks, shows what changes and the download size, asks, downloads, verifies, stages into the other slot, says "restart to finish"; `--check` only checks | same | update system, network |
| `c2o rollback` | switches back to the previous slot after a confirmation, restarts | same | update system |
| `c2o version` | one line; `--json` the full build record | built in | **now** |
| `hub list` | installed packs (today's `hub list`), `--available`, `--updates` | K7 `pack_list`; the signed index | **now** (installed) |
| `hub install <name or file>` | a file: today's path; a name: fetch from the signed index, show size and dependencies, verify, install. **Needs admin** once users exist (a pack can load a kernel module) | K7 + index + network | network for names; users for the admin check |
| `hub remove <name>` | as today, with a confirmation and the reason when refused ("Windows Support is used by 2 running programs"); needs admin once users exist | K7; the reason needs `pack_list` to report users and dependents (Request) | **now** (reason later) |
| `hub search <words>` / `hub info <name>` | search the cached index (name, summary, formats it opens); details, size, licence, signer | index | network (first fetch) |
| `hub update [name]` | update one or all packs from the index; needs admin | index | network |
| `set <key> <value>` | changes a setting, checked against its schema; `set --reset <key>`; `set --undo` (last change) | settings store (1.5) | stage 0 **now** |
| `get [key or prefix]` | one value, or every key under a prefix (`get appearance`); `--describe` (type, range, default, who may change it); `--history <key>`; no argument = everything that differs from its default | settings store | stage 0 **now** |
| `what <file>` | says what a file is and what can open it: `photo.png: PNG image, 1920x1080, 2.1 MB. Opens with: Image viewer.` or `setup.exe: Windows program (ARM64). Needs the Windows Support pack (38 MB, not installed): hub install windows-support` | the type registry (roadmap phase 7: magic bytes, then extension, parent types) as a user-space library carrying the same magic rules as the kernel's binary formats; later a small **probe call** (new) asks the kernel's binfmt registry directly, so `what` and `exec` can never disagree, including formats a pack added | **now** for the registry and the formats that exist; the probe call later |
| `open <file or app>` | opens a file with its handler or starts an app by name; when only a pack could open it, offers the pack (`Install Windows Support (38 MB)? [y/N]`; installing goes through `admin` like `hub install`, never silently; not on a TTY: exit 5 with the hint). The name stays `open` (the plain word for it) | type registry + app manifests (each app and pack declares the types it opens) | apps (G12) for files; **now** for programs |
| `logs` | recent kernel and system messages, newest last; `-f` follows (waits, never polls); `--since 10m`, `--level warn`, `--from net` | `panicqr`'s kernel ring `klog` (a read call) + later a user-space log service | klog read call |
| `logs panic` | the last saved panic report: text, the getc2o.com/panic link and the QR redrawn in the terminal; `--list`, `--json` | a persistent panic store (section 3) | disk or a kept-RAM region |
| `procs` | running programs (up to the process limit: 64 today): number, name, personality (Native, Windows, Mac, Linux), pack, CPU %, memory, threads, state, start time; `--tree`, `--all` (kernel threads too); `procs <number>` details | stats call (section 3) | K-stats |
| `kill <number or name>` | asks a program to end, then ends it after 5 s; `--now` ends it at once; a name matching several asks which | K9 kill from outside + a polite-end signal | K9 |
| `net` | connected or not, interfaces, addresses, DNS, rates; `net test` (can we reach getc2o.com, with the step that failed); `net --watch` | `sysplan`'s network stack and its events | network |
| `disk` | volumes, size, used, free; `disk usage [path]` (largest folders first, stops early with `--top 20`); `disk io` (rates) | VFS free-space query (KP6), disk stats | disk lane |
| `users` | list (name, admin or not); `users me`; `users add/remove/password` (admin) | `sysplan` | users |
| `power off` / `power restart` | asks running apps to save and close, waits up to 10 s, then turns off or restarts; `--now` skips the wait; `power status` (battery and thermals later; "not reported by this machine" on QEMU) | a power call + an orderly shutdown path (section 3) | small kernel call; K9 for the polite part |
| `resources` | the live resource monitor (1.6) | stats call | K-stats, raw tty |
| `help [cmd or topic]` | the help pages | specs + pages | **now** |

#### 1.4 Short aliases
Aliases are a table in the shell (shown by `alias`), not extra binaries:
| Alias | For | Why |
|---|---|---|
| `res` | `resources` | typed often |
| `ps` | `procs` | the usual short name for listing programs |
| `top` | `resources` | the usual short name for a live monitor |
| `st` | `c2o status` | short check |
| `ll` | `ls -l` | long listing |
Users add their own with `alias name = command`. `ps` and `top` accept
only our own flags (`ps aux` pasted from elsewhere gets a plain error
naming the C2O form). Decided: `ps` and `top` ship on by default; there
is **no** `sudo` alias (its rules differ from `admin`'s, so a familiar name
would mislead): typing `sudo` prints `On C2O this is: admin <command>`. No
`up` alias either: an update is too big an action for a two-letter word.

#### 1.5 Settings store (shared by `set`/`get` and the Settings app)
- **Schemas.** Each component ships a schema file (our own small text
  format, compiled by a host tool): key (`appearance.glass-strength`),
  type (bool, integer with range, decimal with range, choice, text, colour,
  list), default, scope (`system` or `user`), **admin** (only changeable
  through `admin`), **live** (applies at once) or **restart**, a one-line
  description (used by `get --describe`, help and the Settings search), the
  panel it shows in. Keys are owned by their component; `sysplan` writes the
  network, users, updates and privacy schemas.
- **Storage.** Three layers, later ones win: **defaults** (from the
  schemas, in the image, read-only) < **system** < **user** (once users
  exist). Each writable layer is one immutable binary file in our own format
  (`C2OSET1`: header with a generation number, a sorted key table, typed
  values). A change writes a new file and renames it over the old one
  (write, sync, rename, sync the folder); nothing is ever edited in place,
  so a power cut leaves the old or the new file, never half of each.
- **Reads cost no system call.** K8 part b's file mappings are private
  copies, so readers don't map the files. Instead the service publishes the
  current merged snapshot (same `C2OSET1` layout, tens of KiB) as a
  **sealed K11a shared-memory object**, mapped read-only by every client,
  plus one shared page with the generation number. A read compares the
  generation (one load) and binary-searches the table; when the generation
  moved, the library asks for the new snapshot's handle and re-maps. One
  copy in RAM however many programs read settings; the files are only the
  durable copy.
- **One writer.** A small settings service (target under 300 KiB RAM)
  takes `set` requests over a channel (K11b), checks type, range and the
  admin flag (through `sysplan`'s credentials), publishes the new snapshot,
  bumps the generation and answers; **the file write and the disk flush
  follow within 1 s, several changes coalesced** (a power cut in that
  second loses only those changes, never the file: the old one stays whole).
  Needs a sync-to-disk call for a file and its folder (disk lane, section
  3). It also keeps a **journal of the last 200 changes** (for
  `set --undo` and `get --history`), and **notifies subscribers by key
  prefix** with a message. Most clients don't subscribe at all: they read
  the generation when they next draw, so a change costs them no wake-up.
  Apps that must react (the window server to glass strength, the keyboard
  to repeat rate) subscribe to their prefix.
- **Stage 0 (now, A4):** before shared memory, channels and a disk,
  `set`/`get` read and write a text file in `/etc/settings/` directly, with
  the schemas compiled into the commands. A **subset** of the final
  surface: `set`, `set --reset`, `get`, `get --describe`; no undo, history,
  notifications or admin check, and two `set`s at the same moment can lose
  one (last writer wins). The commands' names and output stay the same when
  the service arrives. Settings live in RAM (ramfs) until the disk lane
  lands: said plainly in `get --describe` until then.
- **Not in the store:** secrets (passwords and keys belong to `sysplan`'s
  credential store), big data (wallpapers are files; the setting holds the
  path), per-app documents.

#### 1.6 `resources`: the live monitor in the terminal
- **Screen:** a header with one bar per CPU core (user and kernel time in
  two shades), memory (used, cache, free), pressure (CPU, memory, I/O: the
  share of the last 10 s in which something waited), disk and network rates
  once they exist; then the program table (number, name, personality, CPU
  %, memory, threads, state), sorted by CPU by default.
- **Keys:** `s` cycle sort (or click a column header), `/` filter by name,
  `t` tree view, `k` end the selected program (asks; `K` ends at once), `p`
  pause, `+`/`-` refresh interval (0.5-10 s, default 1 s), `?` help, `q`
  quit. Mouse wheel scrolls; clicks select (SGR mouse reports).
- **Waiting for a key or the next refresh at once** needs either a console
  read with a timeout (small, K10's tty work) or K11b's wait-many; until
  then `resources` cannot run interactively (`--once` and `--json` can).
- **Low overhead by design:** one stats call per refresh returns every
  program as fixed binary records (no text parsing, section 3); CPU % from
  the difference of two precise counters, not from sampling; the screen is
  redrawn by **writing only the cells that changed** (a shadow copy of the
  last frame, cursor-addressed updates, synchronized-output brackets so the
  terminal draws it at once); nothing is allocated after start-up. The
  refresh timer is its only wake-up; paused, it has none.
- **Snapshot modes:** `resources --once` prints one table and exits (the
  first CPU figures need two samples: it waits one interval, 1 s by default,
  `--interval 200ms`); `--json` the same as one object; `--json --every 2s`
  JSON Lines until stopped; `--count N`.
- **Budget:** with 200 programs at 1 s (after the process limit is raised;
  64 until then): under 0.5 % of one core and under 2 MiB resident; first screen within 50 ms of start (before the first CPU
  figures, which show `-` until the second sample).
- **GPU, battery, thermals:** columns appear when the kernel reports them;
  on QEMU they are absent, not zero.

#### 1.7 The shell
**Recommendation: write a new shell, `c2sh`, and keep its language
familiar but its own** (name decided: `c2sh`). K6's `sh` stays only until
`c2sh` replaces it; **init** becomes its own program, since init duties
(reaping, starting services, restarting the window server) don't belong in
the shell; init and the service manager are `sysplan`'s milestone B1.

- **Why new:** K6's `sh` is a 266-line bootstrap with fixed word arrays and
  builtins tied to init. Line editing, a parser with pipelines, jobs and
  scripts are a different program.
- **Language:** what people already type works: pipes `|`, redirection of
  any fd (`>`, `>>`, `<`, `2>`, `2>&1`), `;`, `&&`, `||`, `&`, quotes,
  `$name` and `${name}`, `*`/`?`/`[...]` globs, `~`, `if`/`for`/`while`,
  functions, `#!` scripts. Two classic traps are removed: **a variable is
  one word** (no splitting on spaces unless asked), and **a failing command
  stops a script**, with exact rules: a command whose status is tested (the
  condition of `if`/`while`, the left side of `&&`/`||`, a command after
  `!`) never stops it; a pipeline fails if any part of it fails, and its
  status is the last failing part's; a function call fails if its last
  failing command did; an interactive shell never stops, it just shows the
  status. It is not a POSIX `sh`: the Linux personality's pack will bring a
  POSIX `sh` for Linux programs, so C2O ends up with two shells, each where
  it belongs.
- **Interactive:** our own line editor `c2o-line` (A2, a pure state machine
  like K6's line discipline, host-tested): UTF-8 with grapheme-aware cursor
  moves (UAX #29 tables shared with `c2o-text`), Emacs-style keys and
  arrows, history with search (Ctrl-R), a dimmed suggestion from history
  (accept with Right), completion from command specs (1.2) with a menu,
  syntax colouring (cheap: one pass of the tokenizer), multi-line editing,
  bracketed paste, the prompt showing folder, last exit status and admin
  state, the terminal title set to the folder and running command.
- **Data:** pipes carry bytes; structure comes from `--json`. An optional
  tiny `pick` command (A6, decided) selects and filters JSON
  fields: `procs --json | pick name rss_bytes --where 'cpu_pct > 5'`.
  An object pipeline inside the shell is not planned: large, and the JSON
  convention already gives scripts structure.
- **Jobs:** Ctrl-C ends the foreground job, Ctrl-Z stops it, `jobs`, `fg`,
  `bg` (K9 signals and process groups).
- **History:** in RAM until a disk exists, then a per-user file, duplicates
  dropped, lines starting with a space not saved (Decisions, 9).
- **Budget:** start under 10 ms, under 1 MiB resident, no wake-ups while it
  waits for a key, a keystroke handled in under 0.2 ms, completion of a
  command name in under 20 ms (specs cached).

### 2. Apps
All apps are native C2O programs on `c2o-ui` (desktop plan G11), follow the
Twinlight rules (content opaque, bars and sidebars in glass, tokens for
every colour and size, every accessibility setting honoured), use the same
settings store, and have the same three idle rules: **no timers while
nothing changes, no drawing while hidden or minimised (the window server
says so), no polling where an event exists.**

#### 2.1 Terminal
- **One process for all terminal windows** (shared code, font and glyph
  cache; a new window costs no process start). Each tab's shell runs in its
  own process behind its own pty, so a hung shell never hangs the window.
  Trade-off: a terminal crash closes every window; tabs restore with their
  folders on restart.
- **Core (host-testable now, A10a):** an escape-sequence parser written
  from the public state-machine description; a screen model of cells (code
  point or grapheme cluster id, style id, flags: 8 bytes per cell with
  styles in a de-duplicated table); **scrollback** packed as UTF-8 text plus
  style runs in 64 KiB blocks of a ring (default 10,000 lines, about 1-2 MiB
  for typical text; a setting); search over the packed blocks.
- **Supported:** a documented subset of the common xterm-style sequences,
  24-bit colour, bracketed paste, SGR mouse, hyperlinks (OSC 8),
  synchronized output (mode 2026, with a 150 ms safety timeout), the
  progressive keyboard protocol, titles, a visual bell; **selection** by
  drag, double-click (word) and triple-click (line), copy and paste through
  the window server's clipboard, find in scrollback.
- **What programs in the terminal may not do** (output is untrusted):
  clipboard **write** (OSC 52) only from the focused tab, at most once a
  second, always with a small notice; clipboard **read** never; pasted text
  has any bracketed-paste end marker removed, so a paste can't escape into
  the shell as typed commands; title and other report queries never echo
  program-supplied text back as input; hyperlinks open only `https`,
  `http` and `file` links, show the real target on hover and ask before
  opening.
- **Palette:** our own 16 colours, tuned so every colour meant as text
  meets 4.5:1 on the terminal background in both themes; black and bright
  black on the dark theme (white and bright white on the light one) can't,
  and get at least 3:1 where possible.
- **Drawing:** a damage bitmap per row; for each damaged row, background
  runs are filled, then glyphs are blended from the glyph cache (A8
  coverage from `c2o-text`, coloured at blend time, NEON); box-drawing and
  block characters are drawn procedurally so lines meet exactly; the cursor
  is its own small rectangle. Only damaged rows are committed to the window
  server. The window content is opaque; the tab bar is glass drawn by the
  server. Font: the monospace face from the desktop plan (13/18 default),
  zoom with Ctrl +/-.
- **GPU later:** the terminal draws only through `c2o-gfx`; when the
  desktop plan's GPU renderer arrives (G16), the glyph cache becomes a
  texture atlas and the damaged rows become batched glyph quads inside
  `c2o-gfx`, so the terminal itself doesn't change.
- **Latency path:** key event → write to the pty → the shell echoes →
  the pty becomes readable (wait-many, no polling) → parse → mark rows →
  **draw and commit at once if no frame is in flight** (the first change
  after a quiet period never waits for a frame callback) → the server
  composes at its next deadline. This only holds if the pty reader, the
  shell and the terminal are woken promptly: with today's 20 ms
  round-robin slices a busy program can delay them past a frame, so the
  scheduler item in section 3 asks for **wake-up preemption for threads
  woken by input or a pty**, not only for the window server. Under a flood (`cat` of a large file) the
  terminal parses everything available for up to 4 ms, then draws once per
  frame callback: never more than one draw per frame, never a backlog.
- **Tabs and splits:** tabs in the glass bar; splits side by side or
  stacked; drag a tab out into its own window; profiles are not planned
  (settings cover font size, scrollback, cursor style, palette).
- **No blinking cursor by default** (each blink is two wake-ups and two
  frames; also calmer); with blinking on, it stops after 5 s without input.
- **Budget:** 6 MiB private memory (code 1, glyph cache ≤ 1, screen and
  10,000 lines of scrollback ≤ 3, the rest heap), plus window buffers per the
  desktop plan (one 1280x800 buffer is 3.9 MiB, held twice only while
  drawing): **about 10 MiB for an idle window at scale 1**; at scale 2 a
  buffer is 15.6 MiB, so the honest figure there is about 22 MiB. Each
  more window adds its buffers and about 0.5 MiB of screen model plus its
  scrollback. A tab costs no buffer, but each tab's pty takes fds: with 32
  per process, one terminal process holds about 15 tabs until K10 raises
  the limit. Start to
  first frame under 120 ms warm; a new window under 30 ms; the terminal's
  own work from pty readable to commit under 1 ms for an echo; key to glass
  within the next server frame (p95 ≤ 16.7 ms at 60 Hz, measured inside
  the guest). Zero wake-ups idle.

#### 2.2 Settings
- **Layout:** a glass sidebar with the panels and a search field (searches
  every key's description, not just panel names); the panel content is
  opaque. Each panel is a **data file** (sections, the keys in them, which
  control draws each key) read by one generic panel view, so most of the
  app is schema data, and a pack can add a panel (for example Windows
  Support's own options) without new code.
- **Panels:**
  | Panel | Keys (examples) | Back end |
  |---|---|---|
  | Appearance | theme (dark, light, follow time), glass strength (down to solid), calm motion (no movement, short fades only), high contrast, text size, pointer size, wallpaper | window server, `c2o-ui` (the same switches as the desktop plan's accessibility settings, worded here in C2O's own terms) |
  | Display | resolution, scale, refresh rate, arrangement (G14) | window server outputs |
  | Sound | output and input device, volumes, alert sound | **no audio lane yet** (section 3) |
  | Network | interfaces, Wi-Fi later, DNS, a "test connection" button | `sysplan` |
  | Users & admin | users, admin flag, password, picture, how long admin stays unlocked | `sysplan` |
  | Updates | channel, check now, automatic checks, last result, roll back | `sysplan` |
  | Hub packs | installed packs, size, version, remove, updates (opens the Hub for browsing) | K7 + index |
  | Permissions | which apps may capture the screen, clipboard rules, file access later, camera and microphone later, per app | `sysplan` + window server |
  | Input | keyboard layout, repeat delay and rate, sticky keys, reach every control with the keyboard, pointer speed, which way scrolling moves content | window server |
  | Power | turn display off after, sleep after (later), power button action, battery later | power service |
  | About | version, slot, build, CPU, memory, display, licences of shipped fonts and libraries, "Copy system details" (`c2o status` + `resources --once` as JSON) | stats, update service |
- **Changing a setting** sends it to the settings service like `set` does;
  the app updates when the service's notification arrives, so a change made
  with `set` in a terminal shows up at once in an open Settings window.
- **Admin keys** show a lock; changing one asks `sysplan`'s elevation path
  in a sheet, never by running `admin` behind the user's back.
- **Budget:** 8 MiB private, first frame under 150 ms warm, zero wake-ups
  idle.

#### 2.3 Resources (the app)
- The GUI side of `resources`, on a shared `c2o-stats` library (the same
  sampling and CPU % maths, tested once).
- **Views:** CPU (per core and total, with pressure), Memory (used, cache,
  free, pressure; per program: resident, shared, private), Disk and
  Network (rates, totals) once they exist, later Energy. Graphs keep 10
  minutes at 1 s (600 samples per series: a few KiB) while the window is
  open; longer history only if the user turns on "keep history" (then a
  small collector runs, and says so).
- **Program list:** the same columns as `procs`, a **personality** column
  (Native, Windows, Mac, Linux) and the pack each program came from;
  search; End / End now with a confirmation; a detail sheet with threads,
  memory, open files, command line, parent, start time.
- **Drawing:** each tick appends one column to each visible graph and
  redraws only the graph and the changed table rows.
- **Hidden or minimised: sampling stops** (zero wake-ups); it resumes and
  catches up from the kernel's counters when shown.
- **Budget:** 6 MiB private, first frame under 150 ms, one wake-up per
  second while visible, under 1 % of one core with 200 programs.

#### 2.4 Other first apps (short)
| App | What it needs | Notes |
|---|---|---|
| **Files** | the disk lane (anything that lasts), K10 (rename, times, modes, symlinks, long names), **folder-change notifications** (new kernel item), the type registry and icons, a thumbnail cache, a trash folder | list and grid views; previews through the same decoders as the image viewer, run in a separate helper with no rights because decoders parse untrusted files (the "no rights" part needs `sysplan`'s permission model; until then the helper is only a separate process) |
| **Text** | `c2o-text` editing (bidi, input methods), a piece-table buffer, large files mapped (K8 part b), atomic save (write, sync, rename), find and replace | opens anything `what` calls text; budget 8 MiB plus the file |
| **Image viewer** | the phase 7 decoders as plugins (PNG, JPEG, GIF, WebP first), tiled decoding for huge images, a decoder process with no rights | the decoded image counts against its budget; zoom on the CPU renderer |
| **Hub** | the signed index and downloads over `sysplan`'s network and TLS, the K7 pack calls; the same `c2o-hub` library as the `hub` command so both behave the same and can't race (the kernel's pack lock already serialises installs) | pages per pack: summary, size, licence, signer, formats it opens; "Open with" offers from `open` land here |

### 3. Kernel and system interfaces these need
**Recommendation for the stats interface: a typed binary query call, not a
`/sys`-style file tree.** One call, `stats(topic, id, buf, len)`, fills
versioned records that start with their own size (the toolkit's API style),
returns the bytes written or the size needed, and checks permission per
topic. Reasons: no text formatting in the kernel, one call per refresh for
all programs, records can grow without breaking old binaries, and a test
can compare records exactly. A readable text tree can come later as a
user-space view (`resources --json` already is one).

| Interface | For | Kernel milestone | What to add |
|---|---|---|---|
| **Precise CPU time per thread** (user ns, kernel ns), per CPU (user, kernel, IRQ, idle ns, context switches, interrupts), from the counter at every EL0↔EL1 transition and context switch | `procs`, `resources`, the app, budgets in tests | **new: K-stats** (proposed; after K9 for threads, a per-process first version can come after K8 part b) | measure the counter-read cost first; per-CPU counters written only by their CPU, read with single-copy-atomic 64-bit loads |
| **Wake-up counter per thread** (times it was scheduled in) | the idle tests ("zero wake-ups") | K-stats | one counter |
| **Memory per process**: resident pages, shared pages (strictly: pages of K11a shared-memory objects it maps), private pages. K8 part b fills pages lazily (demand-zero, file pages at fault), so the counters change **in the fault, unmap, copy and (later) reclaim paths**, never by walking tables; reading them is O(1) | `procs`, `resources`, RAM budgets | K8 part b + K11a + K-stats | counters in the fault and unmap paths |
| **System memory**: total, free, page cache, kernel heap, page tables | same | K-stats | |
| **Pressure**: time runnable threads waited for a CPU, time spent waiting for memory and for I/O, as running totals per CPU | `resources` pressure row | K-stats (CPU now; memory and I/O when there is reclaim and a disk) | |
| **The `stats` call** with topics `system`, `cpus`, `memory`, `procs` (every program, one fixed record each, with a generation number so an unchanged list can be skipped), `proc` (one program's detail: threads, regions summary, fds), `disks`, `power` | all of the above | K-stats | one native call; number from the registry when built |
| **Process events**: spawned, exec'd, exited, as a waitable source | the list updates without rescanning | K11b (wait-many) + K-stats | |
| **Kill from outside + a polite "please end" signal**, process groups for jobs | `kill`, End in the app, Ctrl-C/Z in the shell, `power off` | **K9** (K-d) | |
| **Pipes, fd redirection for children** | the shell | **K9** (KP8) + K8 part a's start-up block (handles) | |
| **Raw tty mode, window size, size-change notice** | line editor, `resources`, any full-screen command | K9 (the notice as a signal) + KP10 (raw mode) | a mode call on the console tty |
| **Pseudo-terminals** | Terminal app, `admin shell` | listed by the desktop plan for K10/K11 | |
| **More processes and fds**: `PROC_MAX` beyond 64, fds beyond 32 | "200 programs" budgets, Terminal tabs, services | fds: K10 (256+); processes: **new** (a growable slot table) | |
| **Console read with a timeout** (or K11b wait-many) | `resources` and the line editor's timers before K11b | small, with K10's tty work | |
| **Sync a file and its folder to disk** | settings store, Text's atomic save, the panic store | disk lane | |
| **`pack_list` reports users and dependents**; a **binfmt probe call** | `hub remove`'s reason; `what` agreeing with `exec` | small, kernel lane | |
| **Rename** (atomic replace of a file) | settings files, Text's save | K10 | |
| **Shared-memory objects** | settings generations, window buffers | **K11a** | |
| **Channels, wait-many, deadline timers** | settings service, `admin`, update and network services, app event loops | **K11b** | |
| **ns clock + wall clock** | timestamps in `--json`, `logs`, history | **K10** | |
| **Kernel log read call** | `logs`, `logs -f` (waits for new records) | `panicqr`'s klog + a read call | Request to `panicqr` |
| **Persistent panic store**: the panic payload kept in a reserved RAM region across a warm restart, copied to a file at the next boot | `logs panic` | **new**, small (with `panicqr`), then the disk lane | needs the reserved region to survive reset (checked on QEMU first) |
| **Free-space query, disk I/O counters** | `disk` | KP6 (K10) + the disk lane | |
| **Network counters and events** | `net`, Network panel | `sysplan`'s network plan | |
| **Power call** (off, restart) from user space for an allowed caller, after an orderly shutdown run by user space | `power` | **new**, small (PSCI off/reset already used at the end of init) | |
| **Users, credentials on processes, permission checks** | `admin`, `users`, admin keys, killing others' programs | `sysplan` | |
| **Folder-change notifications** | Files, live `disk usage`, the type registry cache | **new**, after K10 | |
| **Tickless idle** (no 100 Hz tick on an idle CPU), **timer slack** (timers within a window fire together) and **wake-up preemption** for threads woken by input or a pty | "0 % idle" for real; the Terminal's one-frame latency; battery later | **new scheduler item** (beside the desktop plan's priority class for the window server) | |
| **Visibility events** (window hidden, minimised, occluded) | apps stop drawing and sampling | window server (G9) | ask `gui` to list it in `c2o-win` |
| **Audio**: a virtio-sound driver and a mixer service | Sound panel, alert sounds | **no lane yet** | propose a drivers-lane item |

### 4. Optimization budgets and how they are measured

#### 4.1 Budgets
Private memory = resident pages that belong only to this program (window
buffers counted separately, per the desktop plan). Start = from spawn to the
first byte on stdout (commands) or the first committed frame (apps), warm
(the program already read once since boot). Idle = wake-ups over 10 s with
nothing happening.
| Program | Private memory | Start | Idle | Work per update |
|---|---|---|---|---|
| any one-shot command (`what`, `get`, `procs`, ...) | ≤ 512 KiB | ≤ 5 ms (`--help` ≤ 2 ms) | exits | `procs` with 200 programs ≤ 5 ms |
| `c2sh` | ≤ 1 MiB (+ history) | ≤ 10 ms | 0 wake-ups | keystroke ≤ 0.2 ms; completion ≤ 20 ms |
| `resources` | ≤ 2 MiB | first screen ≤ 50 ms | 1 wake-up per interval; 0 paused | ≤ 0.5 % of a core at 1 s, 200 programs |
| `logs -f` | ≤ 1 MiB | ≤ 10 ms | 0 until a record arrives | |
| settings service | ≤ 300 KiB | ≤ 20 ms | 0 | a `set` round trip ≤ 2 ms |
| Terminal | ≤ 6 MiB (+ buffers: ~10 MiB total idle at scale 1) | ≤ 120 ms; new window ≤ 30 ms | 0 | echo ≤ 1 ms to commit; key to glass p95 ≤ one frame |
| Settings | ≤ 8 MiB | ≤ 150 ms | 0 | a panel switch ≤ one frame |
| Resources (app) | ≤ 6 MiB | ≤ 150 ms | 1/s visible, 0 hidden | ≤ 1 % of a core |
| Files | ≤ 12 MiB (+ thumbnails cache cap) | ≤ 150 ms | 0 | a folder of 10,000 entries listed ≤ 100 ms |
| Text | ≤ 8 MiB + the file | ≤ 150 ms | 0 (no blinking caret by default, as in Terminal) | a keystroke ≤ 2 ms to commit |
| Image viewer | ≤ 6 MiB + the decoded image | ≤ 150 ms | 0 | |
| Hub (app) | ≤ 12 MiB | ≤ 200 ms | 0 | |
Terminal + Settings + Resources together: 20 MiB private. The desktop
plan's row for three apps is 47 MiB **including** two 1280x800 buffers each
(23.4 MiB): 20 + 23.4 = 43.4 MiB, inside the row with 3.6 MiB to spare at
scale 1. At scale 2 the same three apps come to about 114 MiB with two
buffers each, or about 67 MiB when idle windows drop their second buffer
(the desktop plan's idle-window rule), which its 190 MiB scale-2 total
assumes. Binary sizes: commands ≤ 64 KiB
each (static, `-Os`), apps ≤ 1.5 MiB each before `c2o-ui` is a shared
library. All are **targets until A1/A10 measure them**; a measured miss is
reported, not hidden.

#### 4.2 How tests measure them
- **Boot cases** (`c2o.test=apps-...`, in `tests/boot/cases.d/apps.sh` per
  the plumbing K8 part a added): a guest test runner spawns the program,
  drives it, then reads the **stats call** for its private pages and
  wake-up count and prints them; the host harness compares them with the
  budget table (a file in the repo) and fails over budget. Wake-up counts
  don't depend on host speed the way times do, so **"zero wake-ups when
  idle" is checked on every run**; programs that wake on purpose
  (`resources`) are checked against a bound (at most interval + 1 per
  interval), not an exact count.
- **Start-up:** until pipes and the ns clock exist (K9, K10), the runner
  timestamps spawn and exit with `clock_ms` and the program's first write
  is timestamped by the serial harness (coarse, enough for A1's first
  table); afterwards the runner gives the command a pipe as stdout and
  timestamps the first byte in ns. Apps: the window
  server logs each client's first commit with a timestamp (desktop plan's
  frame log). Times are checked under HVF on the M3 by hand, like today's
  HVF boots; TCG only checks order.
- **Latency:** QMP `input-send-event` types a key; the guest logs the input
  interrupt time, the server's delivery, the terminal's commit and the
  server's flush; the p95 of (flush − interrupt) over 1,000 keys is the
  figure (HVF by hand). Screens: QEMU `screendump` after the guest's
  "frame done" marker, against exact-hash goldens (desktop plan's harness).
- **Text output:** `resources --once`, `procs`, `what` run against a
  **fake stats source** (a test-build switch in `c2o-stats`) and fixed
  files, and are compared with golden text; every `--json` output is parsed
  by the host (Python `json`) and checked against a schema file.
- **Host tests (ASan/UBSan, fuzzed, mutation-checked on a scratch copy as
  always):** the `c2o-cmd` parser and spec compiler, the JSON writer
  (property: always parses), `c2o-line` (key sequences against a model),
  the shell's tokenizer and parser (300,000 inputs), the terminal's escape
  parser and screen model (300,000 inputs, plus replay of recorded
  sessions against golden screens), the settings format and schema
  compiler, the type registry's sniffers.
- **Size gate:** every command and app binary size and every budget figure
  is recorded per commit in a small table; growth past 10 % fails until a
  line in the commit message explains it.

### 5. Where the commands meet `sysplan`'s services
`sysplan`'s plan (`research/system-services/RESEARCH.md`, section 5, branch
`claude/system-services-plan-87cb28`, also waiting for Lao) accepted this
split and answered on 2026-12-01; this plan follows its answers:
- **`admin`** talks to `authd` over a K11b channel (the kernel attaches the
  caller's credentials): argv, env, folder and the caller's own
  stdin/stdout/stderr. Answers `granted` (with the exit value), `denied`,
  `cancelled`, `not-admin`, `locked` (too many tries), `unavailable`; the
  CLI words each one. A ticket lasts 5 minutes from the password for that
  login session and terminal, is not extended by use, and ends on lock,
  logout or `admin --forget`. "Needs admin" is one error, `C2O_EPRIV`,
  which every command turns into exit 3 and the `admin` hint.
  `admin shell` runs the shell elevated.
- **`c2o status/update/rollback`** read `updated`'s fields as they are
  (`version`, `serial`, `download_size`, `notes`, `restart`, `channel`,
  `last_check`, slots and serials, `rollback_possible`, `last_boot`).
- **`net`** reads `netd`'s interface records and change events; `net test`
  resolves getc2o.com and fetches a small file from it.
- **`users`** maps onto `authd`'s list/add/remove/set_password/me.
- **`hub` online** and the Hub app share one library; installs go through
  `updated`, so the CLI, the app and system updates never race.
- **The settings store stays in this plan**; `sysplan` writes the schemas
  for network, users, updates and permissions, and admin keys are written
  only by a caller the service has checked through `authd`'s credentials.
- **init and the service manager** are `sysplan`'s milestone B1; this plan's
  A2 only moves the shell out of the init role and leaves init to B1.
- **Logs:** `sysplan`'s services use this plan's record shape; `authd`'s
  audit file adds a hash chain.

### 6. Browser options (a decision for Lao, not now)
**What every option needs from C2O first**, beyond today's plans: a
**POSIX-like C and C++ runtime for native programs** (a libc with threads,
`mmap`, files, sockets, time, locale; a C++ standard library), **dynamic
libraries** (LGPL parts must stay replaceable, and engines are hundreds of
megabytes of code), sockets and TLS (`sysplan`), fonts (our `c2o-text` or a
port of the usual open libraries), threads (K9), large virtual memory
(K8 part b), the window server (G9) and, for a JIT, W^X-safe code pages
(K8 part b's RW↔RX). None of these exist for ported C/C++ today: this
**native POSIX runtime is a milestone of its own** (A15) that would also
let many open-source tools be ported.

| Option | Licence | Size (measured) | JavaScript without a JIT | Needs a GPU | Port effort to C2O |
|---|---|---|---|---|---|
| **0. A Linux browser under the Linux personality** (phase 6, through the Wayland bridge) | per browser | the browser's own Linux packages | as on Linux | no, software paths exist | none for the engine; waits for phase 6 + the bridge; foreign look; heavy RAM; a stop-gap |
| **1. Ladybird engine in our own browser shell** | BSD-2-Clause (no copyleft) | no distribution package found (Flathub and release artifacts not checked); alpha released 2026-11-23 for Linux and macOS | yes: no JavaScript JIT (interpreter only, mid-2026); it does have a WebAssembly JIT, which would need RX code pages or to be left off (unverified that it can be) | no GPU path mentioned | high: C++ **plus Rust** (its JS front end moved to Rust in 2026), so it needs Rust's standard library on C2O just like Servo; its code grew up on a hobby OS; moving fast; no security promise yet; beta 2027, stable 2028 (project plans) |
| **2. WPE WebKit** (the embedding port of WebKit) in our shell | LGPL + BSD parts (exact split unverified; the LGPL part must stay a replaceable library) | **117.5 MB installed** (Debian arm64, WPE 2.48; a separate 2.54 JavaScriptCore package is 31.9 MB) | yes: JavaScriptCore has interpreter tiers (assembly and portable C) | no: CPU drawing with Skia is the default since late 2024 | medium-high: C and C++ only, mature, made to be embedded through a platform layer an OS implements; pulls in its usual support libraries (Unicode, HTTP, GLib-family) |
| **3. Servo** | MPL-2.0 (file-level copyleft) | **46.2 MB** download (v0.8.0, Linux aarch64) | not verified for its JS engine | its renderer is GPU/OpenGL-based; a software path is not verified | high: needs Rust's standard library ported to C2O plus a GL path |
| **4. Chromium / Blink** | BSD-3-Clause | **301.7 MB installed** (Debian arm64) | yes (V8 jitless: 40-80 % slower on benchmarks, 2019 figures) | a CPU drawing path is generally known, not verified here | very high: over 39 million source lines; one new OS that ported it later dropped the full browser (2024) |
| **5. Our own engine** | ours | — | — | — | multi-year work for a team of several (the from-scratch engine above grew out of a hobby OS and reached alpha with a small funded team, 3-4 developers in 2024) |
| *Small engines* (layout-only or old-web) | GPL-2.0 or BSD-3 | 1.5-5.6 MB | none or no JS | no | low, but they can't run today's sites; fine for help pages and docs |
RAM: no clean published simple-page figure exists for any engine on ARM.
The one data point is Ladybird's own content process on one heavy social
page: 1.72 GB in May 2026, cut to 359 MB by early June 2026 (a secondary
report). Any of these engines with one heavy page open can use more RAM than
the whole 200 MB base, which is why the browser stays a pack outside the
base budget. We measure our own build (A16, check 3).

**Recommendation: option 1, Ladybird's engine inside C2O's own browser
shell, shipped as a Hub pack, with option 2 (WPE WebKit) as the fallback,
decided at the start of the browser work (A16) by three checks.** Why
Ladybird: the most permissive licence, no JavaScript JIT (so W^X holds
without kernel JIT work), an independent engine built from scratch like
C2O, and a planned stable release in 2028, about when C2O could host a
browser at all (networking, TLS, a window server, a POSIX runtime and Rust's
standard library come first). Its costs, stated plainly: it is alpha today
with no security promise, it moves fast, and it needs Rust on C2O (as Servo
does). Why WPE as the fallback: C and C++ only, mature, regular security
releases, built for embedding, CPU drawing by default; its costs are the
LGPL relinking rule and its support-library stack. **The A16 checks:** (1)
does Ladybird have a stable release with a security policy; (2) does Rust's
standard library run on C2O (A15); (3) how much RAM does each use for a set
of test pages on C2O. A "no" on (1) or (2) means WPE WebKit. Option 0 can give Lao a browser earlier
if phase 6 lands first. Our own engine: no, except perhaps a tiny renderer
for help pages, which plain text already covers. The browser is never part
of the base image or the 200 MB base budget.

### 7. Milestones
Sizes as in the other plans: S (days), M (a week or two), L (several
weeks), XL (a month or more). "Now" = can start beside K8, in new files
only (user space, host-tested, own `mk/apps.mk`).
| # | Milestone | Prerequisites | Tests | Size | Start |
|---|---|---|---|---|---|
| **A1** | **`c2o-cmd`**: spec format + `tools/mkcmdspec.py`, the parser, help renderer, error table, untrusted-text cleaning, exit codes, JSON writer, units and columns, `.c2o.cmd` section and its (fuzzed) reader; `help`; **first deliverable: the size and a coarse start time (`clock_ms` + serial timestamps) of a sample command** | none | host: parser and section-reader fuzz, JSON property test, spec compiler goldens; boot: a sample command's `--help`/`--json` | M | **now** |
| **A2** | **`c2o-line`** (host-tested editor state machine); the shell stops being init when `sysplan`'s B1 init exists | A1; B1 for the init hand-over | host: key-sequence model tests, UTF-8 fuzz; boot: shell still boots to a prompt | M | **now** (host part) |
| **A3** | **`c2sh` v1**: line editing, history, completion from specs, aliases, builtins, the language without pipes; v2 adds pipes, redirection of any fd, jobs | A1, A2, raw tty mode + window size (K10's tty work, KP10); v2: K9 (pipes, signals, process groups) | host: tokenizer/parser fuzz and goldens; boot: scripted sessions over the serial line | L | after K10's tty piece |
| **A4** | **Commands on today's kernel**: `hub` on `c2o-cmd` (list/install/remove, `--json`), `c2o version`, `what` + the type registry library, `open` for programs, `set`/`get` stage 0 (the subset), `power off/restart` (with the small power call) | A1; power call (kernel Request); the probe call and `pack_list` reasons come later | goldens over fixed files; boot: each command and its `--json` | M | **now** |
| **A5** | **K-stats** (kernel lane, Opus): precise CPU accounting, wake-up counts, memory counters in the fault/unmap paths, pressure (CPU), the `stats` call, process events, a growable process table; **first: measure the counter-read cost per transition** | K8 part b; K9 for threads; K11a for shared pages; K11b for events (each part lands when its prerequisite does) | kernel host tests, boot cases checking counters against known workloads (a spinner gets ~100 % of a core), every page back, mutation checks | L | after K8 part b |
| **A6** | **`procs`, `kill`, `resources`, `pick`** + `c2o-stats` with its fake source | A1, A5, K9 (kill, signals), K10's tty work (raw mode, window size, read with timeout) or K11b | goldens on the fake source; boot: budgets (memory, wake-up bounds) | M | after A5 + K9 + K10 |
| **A7** | **`logs` + `logs panic`**: klog read call, `-f`, the persistent panic store, the QR redrawn | `panicqr` merged; reserved region; disk lane for files | boot: a forced panic, warm restart, `logs panic` shows it | M | after `panicqr` |
| **A8** | **Settings store v1**: schema compiler, `C2OSET1` format, `c2o-settings` reader on a sealed shared snapshot, the service, journal, notifications, coalesced durable writes; `set`/`get` move onto it | K11a, K11b, K10 (rename); disk lane + its sync call for persistence | host: format fuzz, schema goldens, crash-at-every-step atomicity test; boot: `set` in one process seen by a subscriber | L | format and compiler **now**; service after K11b |
| **A9** | **System commands on `sysplan`'s services**: a) `disk`; b) `net`; c) `users` + `admin`; d) `c2o status/update/rollback`; e) `hub` online (`search/info/update`, install by name) | disk lane; network; users; update system | each with goldens on a fake service + boot cases | M each | as each back end lands |
| **A10** | **Terminal**: a) core (parser, screen, scrollback, search) on the host **now**; b) the app on `c2o-ui` with tabs, splits, ptys | a) none; b) G11, ptys, G7 font, K10 (ns clock, more fds), the scheduler item (wake-up preemption) for the latency target | a) 300,000-input parser fuzz, recorded-session goldens; b) screendumps, latency log, budgets | a) M; b) L | a) **now**; b) G12a |
| **A11** | **Settings app** with the panels whose back ends exist (Appearance, Display, Input, Hub packs, About first) | G11, A8 | screendumps in both themes and every accessibility setting; a `set` from a terminal shows in the open app | L | G12a |
| **A12** | **Resources app** | G11, A5, A6's `c2o-stats` | screendumps on the fake source; budgets visible and hidden | M | G12a |
| **A13** | **Files + Text** | G12b's prerequisites (disk, K10), folder-change notifications | as in the desktop plan + budgets | L each | G12b |
| **A14** | **Image viewer + Hub app** | phase 7 decoders; network | same | M each | G12c |
| **A15** | **Native POSIX runtime**: libc subset, C++ standard library, threads, sockets, dynamic libraries | K9, K10, K11, network | ported test suites | XL | later |
| **A16** | **Browser**: re-check option 1 vs 2, then a port spike (engine builds and renders a static page into a `c2o-win` surface on the CPU), then the browser shell | A15, network + TLS, G11 | page goldens, RAM per page, WPT subset | XL+ | later; decision now only |

**Can start now, beside K8:** A1, A2 (host part), A4, the A8 format and
schema compiler, A10a (terminal core), and the design of the stats call
(A5's spec, for the kernel lane to review).

**Path to the first GUI apps:** A1 → A4; K8b → A5 → A6; desktop G11 + ptys +
A10a → A10b; A8 + G11 → A11; A5 + G11 → A12 (all in G12a).

## Test plan sketch
Section 4.2 is the test plan: boot cases per command and app with budget
checks read from the stats call (wake-up counts every run; times under HVF
by hand), goldens for text output on a fake stats source, screendumps with
exact hashes for apps, `--json` validated against schemas, host fuzzing and
mutation checks for everything that parses (specs, command lines, JSON,
escape sequences, settings files, file types).

## Risks & unknowns
- **Kernel items this plan adds** (K-stats, ptys, a growable process
  table, a console read with a timeout, the power call, the probe call and
  richer `pack_list`, the persistent panic store, folder-change
  notifications, tickless idle, timer slack and wake-up preemption, audio)
  aren't on the board yet; the GUI apps wait on some of them.
- **Wording shared with the desktop plan:** this plan names the
  accessibility switches in its own words (glass strength down to solid,
  calm motion, high contrast); the desktop plan's text uses other names for
  the same switches, and the `gui` owner may want to align them.
- **Counter-read cost** at every EL0↔EL1 transition is unmeasured; if it
  is too high, user/kernel split falls back to sampling while total time
  stays precise.
- **Budgets are targets** until A1 and A10 measure; scale 2 doubles every
  window buffer (the Terminal's honest total there is about 22 MiB).
- **The settings store before disk** forgets everything at power-off.
- **A browser needs a native POSIX runtime and dynamic libraries**, a large
  piece of work no plan holds yet.
- **The browser engines move:** sizes and states here are from late 2026
  and must be re-checked when A16 starts.
- **Shell language** that is familiar but not POSIX will surprise someone
  pasting a POSIX script; the error should say so.

## Decisions
Decided by the `apps` session at Lao's request (2026-12-01); each is the
plan's recommendation unless noted, and Lao can change any of them.
1. **Shell:** a new shell with its own familiar language (not POSIX `sh`);
   the program is **`c2sh`**. The Linux pack brings a POSIX `sh` for Linux
   programs.
2. **Command names** stay as planned: `procs`, `resources`, `logs`, `what`,
   `open`, `power`, and **`kill`** (the word people know) for ending a
   program; buttons in apps say "End" and "End now".
3. **Familiar aliases:** `ps` and `top` on by default; **no `sudo` alias**
   (typing it prints the `admin` form instead).
4. **Short aliases:** `res`, `st`, `ll` ship; **`up` is dropped** (too small
   a word for an update).
5. **Units:** decimal everywhere in human output (`1.2 GB`, `512 MB`),
   exact bytes in `--json` and with `--bytes`.
6. **`pick`:** yes, a small JSON field filter in A6 (select fields,
   `--where` with `=`, `!=`, `<`, `>`, `~`), no general query language.
7. **Terminal:** one process for all windows (tabs restore their folders
   after a crash); the cursor does not blink by default.
8. **Settings store:** as in section 1.5, owned by this plan (`sysplan`
   agreed).
9. **Shell history:** saved to disk per user once a disk exists; lines
   starting with a space are never saved; `history --clear`; history of an
   `admin shell` is kept apart from the user's own.
10. **Browser:** decided at A16 by the three checks in section 6 (Ladybird
    recommended, WPE WebKit the fallback); a Linux browser under the Linux
    personality is allowed as an early stop-gap if phase 6 comes first.
11. **Budgets** in section 4.1 are the targets, with the scale-2 numbers as
    stated; A1 and A10 report the first measurements.
12. **New kernel items** are proposed to the coordinator (STATUS row).
13. **Names:** plain app names: Terminal, Settings, **Resources**, Files,
    Text, Image viewer, Hub; Settings panels as in section 2.2, with
    "Permissions" and "Input".

## Next steps
- [x] Lao approved this plan and the Decisions above (2026-12-01).
- [x] `sysplan` answered (2026-12-01): split accepted; section 5.
- [ ] Coordinator: add A1, A2 (host), A4, A8's format, A10a to "Next up";
      propose K-stats, ptys, the power call, the panic store, tickless idle
      and an audio item; ask `panicqr` for the klog read call; ask `gui` to
      put visibility events in `c2o-win`; add research/native-apps to
      research/README.md.
- [ ] A1 starts by measuring a sample command's size and start time.
