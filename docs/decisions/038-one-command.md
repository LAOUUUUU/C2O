# 038: one command, `c2o`, for everything typed

**Date:** 2026-12-24 · **Status:** accepted (Lao); first part built 2026-12-25
([docs/modules/commands.md](../modules/commands.md)). Changes section 1 of
the [plan for apps and commands](../../research/native-apps/RESEARCH.md), which had one program for each command.

## Decision
- **`c2o` does everything a person types to look at or change the system:** `c2o net`,
  `c2o net ping HOST`, `c2o net connect HOST PORT`, `c2o net listen PORT`, `c2o disk`,
  `c2o packs install NAME`, `c2o help`, and later `c2o update`, `c2o set`, `c2o programs`, `c2o logs`.
  `c2o` alone says what there is.
- **One file, `/bin/c2o`,** with one parser, one help, one table of errors and one JSON
  writer. The command's words choose a function in a table.
- **Short names stay** (`ping`, `nc`, `df`, `hub`, `netinfo`, `mount`, `umount`, `sync`): links to the same
  file, which looks at the name it was started by. `ping HOST` and `c2o net ping HOST` are the same code.
- **The rest of the plan's rules hold:** names, `--json`, plain errors, exit codes, `--yes` for
  what can't be undone, cleaned text on a terminal, one definition for each command.

## What stays apart
- The shell, `desk`, the window server, services and test programs. They run for
  long, hold rights or devices, or aren't typed by people.
- Whatever needs rights a person doesn't have. `c2o` never runs with more than who
  started it: it asks a service, or says that `admin` is needed. So one large
  program doesn't become one with all the rights.

## Why
- One name to remember, one style.
- Each small program is 17 to 21 KB, in good part the same library code, page for page.
  The smallest machine (10 MiB) counts that. The new file has to be
  smaller than those it replaces together, and start no slower than one of them did.
  The first holds: 41 KB for 143 KB ([measured](../modules/commands.md#measured)).
  The second doesn't: a start takes 33 us where `ping` alone took 27 to 28 (M3, hypervisor).
  **Accepted 2026-12-25:** nobody notices 6 us, and the cause isn't in the command. Exec reads the whole
  file and copies every page of it before the program runs, and one file for all has about twice the pages of a small
  one. The later way is in exec: map a program's pages when they are first touched, which makes every start cheaper
  and its cost independent of the file's size.

## What it costs
- The startup archive had to learn links (entry type 3, archive version 2).
- A fault in one command's code is in the file of all. Each run is still its own process.
- A pack can't add to `/bin/c2o`. It brings its own program, and `c2o NAME` starting
  such a one is open.
