# Commands: `c2o`, its library and the short names

Everything a person types to look at the system or change it is one command, `c2o`, in one file, `/bin/c2o`
([decision 038](../decisions/038-one-command.md)). This page says what there is, how it is built and how to add a
command. The rules for names, output, errors and exit codes come from the
[plan](../../research/native-apps/RESEARCH.md), section 1.

## What there is
| Command | Short name | What |
|---|---|---|
| `c2o`, `c2o help [COMMAND]` | | what there is; a command's page (also `COMMAND --help`); `c2o help exit-codes` |
| `c2o version` | | the build this is; also `--version` behind any command |
| `c2o net [--all]` | `netinfo [-a]` | interfaces, addresses, routes; counters for an administrator |
| `c2o net ping HOST` | `ping` | asks a host to answer; `--count`, `--size`, `--every` |
| `c2o net connect HOST PORT` | `nc ADDRESS PORT` | a TCP connection for the terminal and for pipes |
| `c2o net listen PORT` | `nc -l PORT` | takes one connection |
| `c2o disk [/DIR...]` | `df`, `mount` alone | what is mounted, size, used, free; `--bytes` |
| `c2o disk mount DEVICE DIR` | `mount` | `--read-only` |
| `c2o disk unmount DIR...` | `umount` | |
| `c2o disk sync` | `sync` | |
| `c2o packs` | `hub list` | installed packs |
| `c2o packs install FILE` | `hub install` | |
| `c2o packs remove NAME` | `hub remove` (doesn't ask) | asks first, or `--yes` |

`--json` works with `net`, `disk`, `packs` and `version`. HOST is four numbers for now: names come with DNS (N3).
Later parts (`c2o update`, `set`, `programs`, `logs`, `power`) come with what they need in the system.

## Rules a user sees
- **Words, then flags.** The words choose the command; flags come behind them, in any order: `--count 3`, `--count=3`,
  `-c 3`. `--` ends the flags. Letters aren't run together (`-ab` is refused).
- **A wrong word** says what is close to it, among the words that belong there, all other commands and the short names,
  and how to see everything. Nothing is ever run on a guess.
- **Errors** are one line on fd 2: `<command>: <what happened>. <what to do>`. With `--json` they are
  `{"error":{"code","message","hint"}}`.
- **Exit codes:** 0 done, 1 failed, 2 typed wrong (or a yes is missing), 3 not allowed, 4 not found, 5 not available,
  130 Ctrl-C (that one is the shell's business: it says nothing then).
- **An answer that can't be written** whole (a full disk behind `>`, a broken pipe that is ignored) ends with 1 and a line on
  fd 2; behind the gap nothing more is written.
- **What can't be undone** (`c2o packs remove`) asks `[y/N]` at a terminal, on fd 2. The short name `hub remove` removes
  without asking, as it always did. Without one it wants `--yes` and ends with 2.
  "At a terminal" means fd 0 answers the console's `TTY_FOREGROUND` devctl; the number asked about is one no program
  has, so nothing changes.
- **Text from outside is cleaned** before a person sees it: names of files, disks and packs, the words typed, and what
  the other end of `c2o net connect` sends when fd 1 is a screen. Control characters, characters that can't be seen or turn the
  writing direction, and bytes that aren't UTF-8 appear as `\x1b` or `\u{202e}`. Into a pipe, a file or a disk `connect` and
  `listen` write the bytes as they came. JSON strings escape the same characters.
- **Rights:** `c2o` has those of who started it and asks for no others. `permtest` runs it as a person without
  privileges: looking works, changing ends with 3.

## JSON
One object on one line, `schema` first; units in the names; fields are only added within a version.
| Schema | Fields |
|---|---|
| `c2o.version/1` | `system`, `build` (the commit, `-dirty` when files differed), `machine`, `development` (trusts the build's own pack key) |
| `c2o.net/1` | `interfaces` [`name`, `up`, `link`, `mtu_bytes`, `driver`, `mac`, `addresses` [`address`, `prefix`]], `routes` [`destination`, `prefix`, `gateway`, `interface`, `metric`], `counters` {name: number}: all of them, also those that are 0; `null` for who may not see them |
| `c2o.disk/1` | `volumes` [`path`, `kind`, `device`, `read_only`, `total_bytes`, `used_bytes`, `free_bytes`] |
| `c2o.packs/1` | `packs` [`name`, `version`, `serial`, `files`, `module`] |

When something went wrong, the object on fd 1 is whole but holds only what worked (`c2o disk --json /tmp /nope` gives
`/tmp`), the error comes after it on fd 2, and the exit code isn't 0.

## The short names
`nc ping netinfo df hub mount umount sync` in `/bin` are symbolic links to `c2o`. The program looks at the last part of
`argv[0]`; if a row of its table owns that name, the row's `run_old` gets the whole argv. They take what they took and
print what they printed as programs of their own, with the same exit codes, and their errors stay on fd 1
(`nc: connect: connection refused`). New: `NAME --help` alone says what the name
takes and where to read more, `NAME --version` works, names with control characters are cleaned, and an answer that
couldn't be written ends with 1. Under any other name the file is `c2o`.

## How it is built
| File | What |
|---|---|
| `user/lib/cmd/cmd.h` | c2o-cmd's API: the contract. Start here. |
| `user/lib/cmd/parse.c` | from argv to a command with flags and words; mistyped words |
| `user/lib/cmd/help.c` | pages and lists, from the table |
| `user/lib/cmd/error.c` | how an error is said, the exit codes, one table for what the kernel's error numbers mean, `[y/N]` |
| `user/lib/cmd/out.c`, `json.c` | lines, cleaned text, sizes, columns; JSON |
| `user/c2o/table.c` | every command: words, arguments, summary, flags, examples, short name, function |
| `user/c2o/main.c`, `net.c`, `disk.c`, `packs.c` | the functions |
| `user/c2o/c2o.ld` | the layout: headers, note and constants in one segment, 8 KiB less than `user.ld` |
| `mk/cmd.mk` | rules, the list of links, `make test-cmd` |

The library is freestanding: no memory of its own, no system calls (`struct cmd_io` has the three it needs), so the
host tests run the same code. Output is collected in a 1 KiB buffer and written in whole lines; what has to be seen at
once needs `cmd_flush`. Columns take two passes over the rows, first to measure, and need no memory either.

**Adding a command:** a row in `table.c` and a function in one of the files. The parser, the help, `--json`/`--yes`
and "did you mean" follow from the row; `test_c2o_table` checks it (help within 80 columns and 24 lines, examples that
parse, parents that exist). For a new kernel error, a row in `error.c`. The table is constant data without code in it,
so the plan's spec files, the `.c2o.cmd` section and the shell's completion can be made from it, or replace it.

## Links in the startup archive
`tools/mkinitfs.py` takes `link:NAME=TARGET`: entry type 3, its data the path it leads to (1 to `C2O_PATH_MAX - 1`
bytes, no NUL). The archive's version is 2, and the kernel takes only that one: archive and kernel are built together.
The tool refuses links that lead nowhere, out of the archive or in a ring, and entries inside a link. Unpacking
(`initfs_unpack`) makes them with `vfs_symlink` and refuses (`ELOOP`) an entry whose name is a link already or whose way
leads through one, also when another tool built the archive.

## Measured
Before (eight programs) and after. Sizes: 2026-12-31. Pages while running and times: 2026-12-25, when the file had 10 pages;
the fixes after the review made it 11.
| | Before | After |
|---|---|---|
| The files | 142,656 bytes | 41,384 and eight links |
| `build/initfs.img` | 2,988,728 | 2,891,640 (4 KiB of it a larger `tcptest`) |
| `build/c2o.img` | 3,667,308 | 3,569,004 (-98,304) |
| Pages of the root file system after boot | 832 | 802 |
| Kernel image in memory at boot (10 MiB machine) | 4,672 KiB | 4,576 KiB |
| Pages of its own while it runs: `nc -l` | 4 | 11 |
| ... `ping` with 56 bytes | 23 | 28 |
| Start to end, `ping --help`, M3 under the hypervisor, median of 1,000, three runs | 27, 28, 38 us | 33, 35, 39 us (`c2o net ping --help`: 33 each) |
| ... `sync` | 25, 27, 28 us | 32, 32, 35 us |

**Starting is 5 to 7 us slower** than one of the small programs was. The command's own work is little (`sync` does none):
exec reads a program's whole file and copies every page of it before it starts, and this file has about twice as many.
Accepted ([decision 038](../decisions/038-one-command.md)).
The buffers of `ping` (130 KB), `nc` (32 KB) and the counters are in the file's `.bss` and cost nothing until touched:
11 pages are there while `nc -l` waits, of 56 mapped (the stack not counted).

## Tests
- `make test-cmd` (part of `make test-host`), ASan and UBSan: `test_cmd_text` (every kind of character that is marked and
  its neighbours that aren't, streams cut at every place, sizes at their borders, JSON), `test_cmd_parse` (words,
  mistakes, flags, help, questions, and every text of the old programs, copied from them), `test_c2o_run` (the
  command itself over calls the test answers: a full disk, a kernel without memory, every kind of file on fd 1), `test_c2o_table` (the real
  table), `fuzz_cmd` (150,000 texts, 300,000 command lines: nothing a terminal obeys, JSON always valid).
- `test_initfs`, `test_vfs`, `test_mkinitfs`: links in the archive.
- Boot cases in `tests/boot/cases.d/typed.sh`: `typed-c2o`, `typed-short` (all eight), `typed-net` (somebody at the other
  end sends what a terminal would obey), `typed-disk`, `typed-small` (10 MiB); `permissions`; and `net-tcp-raw-{1,4}cpu`: 1 MiB each
  way through `nc`, `nc -l`, `c2o net connect` and `listen` between pipes, compared byte by byte.
- `tests/host/cmd/mutate.py`: mutation checks, in a scratch copy.
