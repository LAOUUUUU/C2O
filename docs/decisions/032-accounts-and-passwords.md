# 032: accounts, passwords and the audit log: the pure core

**Date:** 2026-12-23 · **Status:** accepted (U0 built, host only)

The plan is [research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md),
section 2. This records what U0 settled. Credentials and file permissions are
decision 033.

## Decision
- **One freestanding library, `user/lib/auth/`,** with no allocation, clock or
  random numbers inside, so every rule can be tested on the host.
- **Our own code from the RFCs:** BLAKE2b, Argon2id, SHA-256. The reference
  code was not read, nor any other project's; RFC 7693's appendices C and D
  were skipped.
- **Argon2 runs lane after lane.** The work is cut into segments that can go
  to threads later without changing a result; the tests fill the lanes in both
  orders.
- **A stored cost has limits:** 128 MiB, 16 passes, 16 lanes, and 512 MiB
  written in all. A changed record can't take the machine down.
- **The user database is lines of `key=value` text.** Compared with the
  colon-separated files of other systems, a missing or swapped field can't
  shift the meaning of the ones after it, and it is the audit log's shape, so
  one escaping serves both. Compared with a binary file, a person can read it
  when something is wrong. Every value has one spelling, so equal databases
  are equal bytes.
- **Checksums per line and per file.** Text alone doesn't show a flipped bit:
  gid 11 becomes 10, and somebody is an admin. With them a damaged line is
  refused, the other users can still log in, and lost lines are noticed. The
  price: a line edited by hand needs its sums made again.
- **A clash refuses both users.** Taking the first of two lines with uid 1000
  could give one person's files to the other.
- **Damage is never written away by accident:** the writer refuses until the
  caller says to drop it. A file that couldn't be read at all, or that has more
  users than there is room for, can't be written back in any case.
- **The next uid is stored, on the end line.** Counting from the highest user
  would give a removed person's files to the next one. The first line would be a
  worse place: without it nothing is read, so any damage there locks everybody
  out, and it has no sum. The end line has a sum of its own beside the file's,
  so a damaged user doesn't cost the number. If the end is cut off, users may be
  missing, and not adding anybody is right.
- **An account can be disabled** without losing its password. The field is in
  the format from the start, since changing the format later costs more.
- **The admin group is gid 10,** a service can't be in it, and nobody's own
  group can be it. The first gid is always the uid.
- **Delay per account and source, lock per source.** Read as a delay for an
  account everywhere, the plan's words would let a program in one session keep
  the console waiting for ever. A yes forgives only that account's failures,
  or guessers could reset their count with their own password. Quiet failures
  are forgotten after 15 minutes, which is slower for a guesser than going on.
- **No blocklist, no new password.** A missing hook refuses, so forgetting it
  shows at once.
- **A new record is never weaker** than the one it replaces, unless that one is
  below the small cost. Else a disk moved to a small machine would lose
  strength.
- **Verification reports the first bad line and compares the stored head.**
  A chain alone can't show a cut or rewritten tail.
- **`AUTH_LOG_AHEAD` is its own answer,** not "good": after a crash the log
  may be ahead of the stored head, but so it is when records were added.
- **`AUTH_LOG_UNCOVERED` is another:** the file begins after the stored head, so
  the head proves nothing about it. A log replaced as a whole looks like this.

## As built
- 1,859 lines, 29.4 KB of code for C2O user space.
- **Time for one check** on the M3 at -O2, one thread: 94 to 100 ms for 64 MiB,
  3 passes, 4 lanes; 16 to 22 ms for 19 MiB, 2 passes, 1 lane. With the machine
  busy, about 150 and 27 ms. The plan allowed a second.
- **Tests:** five programs with about 644,000 checks and a fuzz of 1,600,000
  mutated inputs, under ASan and UBSan, in about half a minute
  ([tests/host/auth/](../../tests/host/auth/README.md)).
- **Independent answers:** the RFCs' vectors, Python's `hashlib` for BLAKE2b
  and SHA-256, and 340 Argon2id cases from the Python module `cryptography`
  (40 kept in the repository, 300 made anew where the module is installed).
- **Mutation checks:** 149 mutants. Two are left, both without effect: one
  spelling of a length test, and the last guard that an unknown name can't
  match the stand-in record, which a password would need to hash to 32 zero
  bytes to reach.
- **Generated code:** read by hand for the compare and both base64 directions
  (clang, -O2, aarch64). They branch on lengths and on "is it valid" only.

## Open
- Unicode NFC for passwords (needs tables c2o-text doesn't have).
- The blocklist itself, and reading it (U2).
- Group names: groups are numbers; only `admin` has a fixed meaning.
- A source count limit for `authd`, and what it does with `users.bak` (U2).
