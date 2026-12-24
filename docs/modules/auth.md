# c2o-auth: accounts, passwords, audit log (U0)

The pure core for logging in ([decision 032](../decisions/032-accounts-and-passwords.md)).
It runs on the host only so far: `authd` (U2) will be the one process that
uses it with real password hashes. What an account may do is the kernel's
side: credentials and file permissions are
[permissions.md](permissions.md) (U1, decision 033).

## Passwords
- `auth_policy`: 8 to 256 characters (code points, at most 1024 bytes), valid
  UTF-8, no control characters, no rules about kinds of characters. A hook
  asks the blocklist; without a hook, or if the list can't be read, the
  password is refused.
- `auth_password_set` makes a record (Argon2id, 16-byte salt from the caller,
  32-byte hash). `auth_params_for(ram)` picks the cost: 64 MiB, 3 passes, 4
  lanes from 1 GiB of RAM on; 19 MiB, 2 passes, 1 lane below. A machine sold
  as 1 GiB may report a little less: the caller should pass the installed
  size, not the free or usable one.
- `auth_login` says 1 or 0, never why. An unknown name, a disabled account, one
  without a password and a service cost a full hash too. Allocate
  `auth_login_blocks` blocks first.
- On a yes, `*rehash` asks for a new record with today's cost. It never asks
  for less memory or fewer passes, except to replace a record below the small
  cost.
- Records are PHC strings, `$argon2id$v=19$m=..,t=..,p=..$salt$hash`, read in
  their one spelling. Refused before any work: m over 128 MiB, t or p over 16,
  m times t over 512 MiB, `keyid` and `data`.

## The user database
```
c2o-users 1 full
user name=anna uid=1000 gid=1000 groups=10 display=Anna%20Example home=/home/anna shell=/bin/sh disabled=no hash=$argon2id$... sum=a2d0596a9a053585
end next=1005 file=f22a4c1c20400a55 sum=2bd7c2dbd6eef693
```
- One line per user, all fields, always in this order. `hash=!`: no password,
  so no login. `disabled=yes`: no login either, but the password is kept. The
  public copy says `public` in the first line and has no
  `hash` field.
- Space, `%`, control characters and everything outside ASCII are written
  `%XX` (capital hex), and nothing else is.
- `sum`: 16 hex digits of SHA-256 over the line before it. On the end line,
  `file` is the same over everything before it. They find damage. They do not
  stop someone who can write the file: file permissions do that.
- `next`: the uid the next new person gets.

| Rule | |
|---|---|
| Name | 1 to 32 of `a-z 0-9 - _`, a letter first; not `root`, `admin`, `system`, `nobody` |
| uid | 1 to 999 services, 1000 to 2^31-2 people; not 0, 10, 65534, 65535 |
| gid | the same as the uid |
| Groups | up to 32, rising, no doubles, not 0, 65534 or 65535; 10 is `admin` |
| Services | no password, never in `admin` |
| Display name | up to 128 bytes of UTF-8, without the characters below |
| Home, shell | absolute, up to 255 bytes, no `.`, `..`, `//` or final `/`, and as above |

Refused characters, from Unicode 18.0.0: controls, line and paragraph
separators, everything with Bidi_Control (U+061C too), and invisible
characters (Default_Ignorable_Code_Point, category Cf). Allowed on purpose:
U+200C and U+200D, which Persian and Indic names and emoji need, variation
selectors, and the few Cf that are visible.

**The next uid.** Nobody ever gets the uid, and so the files, of somebody who is
gone.
- `auth_db_add` takes `next` and raises it; `auth_db_remove` leaves it. It skips
  65534 and 65535. The last uid is 2147483646 (2^31-2); then `next` is
  2147483647, and adding answers `AUTH_ELIMIT`. It never starts again.
- The writer refuses a `next` that isn't above every uid in the file, or that
  is lower than what was read or given.
- It stands on the end line, which has its own sum, so damage in a user's line
  doesn't touch it. When the end line is damaged or missing, or a refused line
  seems to have a higher uid, `next` is 0: not known. Everybody can still log
  in, but nobody can be added and the file can't be saved, so password changes
  wait too.
- **A safe repair:** first try `users.bak`, but its `next` may be older. Else take
  a number above every uid in the file (`max_uid` has the highest, refused lines
  included), every uid in `users.bak`, and **every owner found on the disk**,
  also in `/home` and in files outside it. Then `auth_db_drop_damage` and
  `auth_db_repair_next`. When in doubt go higher: there are two thousand million.
  A repair is somebody's decision, never automatic, and goes to the audit log.
- `auth_db_raise_next` moves a known `next` up, never down.
- If `max_uid` itself is a damaged number and absurdly high, the repairer can set
  it to the highest believable one first.

**Damage.** `auth_db_parse` answers:

| Answer | Meaning |
|---|---|
| `AUTH_OK` | every line is good |
| `AUTH_EDAMAGED` | the users it lists are whole; `bad_lines`, `first_bad` and `bad_end` say what was refused |
| `AUTH_EFORMAT`, `AUTH_ESPACE` | nothing was read (`unread`): a bad first line, or more users than there is room for. This can't be written back at all, whatever the caller says |

A refused line gives nobody anything. Two users with one name or one uid are
both refused. A damaged database can't be written back until the caller calls
`auth_db_drop_damage`. `max_uid` is the highest uid seen, in refused lines too.

## Throttling
Ask before each check, tell after it, one check at a time per source.

| Kept per | Effect |
|---|---|
| account and source | 1, 2, 4, 8, 16, then 30 seconds after each failure |
| source | 15 minutes locked after 100 failures; other sources go on |

- A source is the console (0) or a login session. Give the source table one
  place more than there can be sessions: when every place is locked, a new
  source has to wait. The console has its own place.
- A yes forgives that account's failures, not the source's guesses at others.
- After 15 quiet minutes the failures are forgotten. That time runs from the
  end of the longest delay. After a lock the source starts afresh, and so do
  the accounts tried from it.
- Unknown names are delayed like known ones.
- `auth_throttle_end` frees the places of a session that is over.
- The state is in memory only, on monotonic time.

## The audit log
```
n=2 boot=1000 wall=1798000000000001000 src=authd level=notice msg=elevate user=anna argv=ls%00-l prev=<64 hex> h=<64 hex>
```
- `n` counts from 1 and goes on across files; `boot` and `wall` are
  nanoseconds. Then up to 32 fields; a key can't come twice or take a fixed
  name. Values are escaped as above, so no value can end its field or line.
  Join an argument list with zero bytes.
- `h` = SHA-256(the 32 bytes of `prev`, the text before ` prev=`).
- The first record ever is `msg=log-start`; after rotation the new file starts
  with `msg=log-continue`, whose `prev` is the old file's last `h`.
- `auth_audit_verify` gives the first bad line and why. With the stored head
  (count and last hash, kept outside the file) it also finds a cut tail
  (`AUTH_LOG_CUT`) and a rewritten one. Without the head, only the chain
  inside the file is checked.
- `AUTH_LOG_AHEAD`: the head's record is in this file (or is the one just
  before it) and matches; there are more after it, from a crash or because
  someone added them.
- `AUTH_LOG_UNCOVERED`: the file begins after the head's record, so the head
  says nothing about it. It may be a wholly new log that someone put there.
  Verify the file before it with the same head, then this one without a head
  and with that file's `end` as `from`. If there is no such file, treat the log as replaced.
- `end` is where to go on from after a restart. A torn last line must be cut
  off first.
- If someone changes a record and makes its hash right, the next line is
  reported. If they redo the whole tail, only the stored head shows it.

## Limits to know
- Passwords are hashed as the bytes given. NIST advises Unicode NFC first;
  C2O has no normaliser yet, so one accented password typed in two ways gives
  two hashes.
- A user whose record has another cost than today's takes a different time
  than an unknown name: until the next login if the record is weaker, for as
  long as it is kept if it is stronger.
- Argon2id's memory accesses depend on the password after the first half
  pass; that is its design. Its last few words of work stay in registers and
  spilled stack, unwiped.
- Lanes run one after another. `auth_i_argon2_segment` calls of one slice
  can later go to threads.

## What U2 must do
`authd` has to keep these; the library can't.
1. **Limit sessions,** per account and in total. Every session is a source with
   its own guesses, and a full source table makes new ones wait. Limit how fast
   one account can open sessions too, since a new one starts with no failures.
2. **Call `auth_throttle_end`** when a session is over, never use its number
   again, and refuse whatever still asks in its name, such as a program that
   outlived the logout.
3. **Offer "disable"** (`disabled=yes`) instead of removing a hash, and end the
   account's sessions when it is set.
4. **Never save a database without an administrator who can log in,** unless
   the person was told and said yes. `auth_db_has_admin` answers this.
5. **Add people only with `auth_db_add`,** and services (uid under 1000) by hand.
   Save before the new uid owns anything, or a crash gives it out twice. When
   `next` isn't known, offer the repair above and nothing else, also in the
   middle of a password change or of disabling somebody, which can't be saved
   until then. After going back to an older `users.bak`, raise `next` above the
   owners on the disk with `auth_db_raise_next`, and tell the administrator and
   the audit log: accounts removed or disabled since are back, with their old
   passwords.
6. **Run first-boot setup only when there is no file at all,** neither `users`
   nor `users.bak`: a new database starts at uid 1000 again. A damaged or
   unreadable one, or one without users, is never a reason: whoever damages it
   would become the administrator. Try `users.bak` first, write what happened
   to the audit log, and otherwise stop with a message.
7. **Have a way back in** when the only administrator's line is the refused one
   and `users.bak` doesn't help: nobody could approve a repair. U2 has to design
   this; the update system's recovery is the natural place.

What an administrator's session may do is `authd`'s choice too: the kernel
knows no special group, only the `C2O_PRIV_*` bits in the credentials that
`authd` gives with `spawnx`. It takes at most 32 further groups, as here.

## Files
`user/lib/auth/` (see its README), `tests/host/auth/`, `mk/auth.mk`.
