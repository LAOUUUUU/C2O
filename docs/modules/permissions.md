# Users and permissions in the kernel (U1)

Every program runs as someone, and every file operation, signal and
privileged call asks whether that someone may. Decision
[033](../decisions/033-permissions.md). Logging in and accounts are separate
(U0, U2): the kernel only knows numbers.

## Files

| File | What it does |
|---|---|
| `kernel/include/cred.h`, `kernel/core/cred.c` | The credential and the rules, pure functions. |
| `kernel/fs/vfs.c` | Asks the rules for each operation (`may`, `may_search`, `may_remove`, `may_change`, `may_link`). |
| `kernel/core/process.c` | Gives each process its credential; `vfs_cred()`. |
| `kernel/core/exec.c` | The x bit. |
| `kernel/core/signal.c`, `shmcall.c`, `syscall.c`, `chan.c` | Signals, memory figures, privileged calls, who sent a message. |
| `user/permtest.c`, `kernel/core/ktest_u1.c` | The boot test, `c2o.test=permissions`. |

## Who a process is
`struct c2o_cred`: a user, a group, up to 32 more groups, privileges
(`C2O_PRIV_*`) and a login session. It never changes while the process
lives. A child gets its parent's. A process the kernel starts is the system
user: uid 0 with every privilege.

**uid 0 owns the system's files, and that is all it is.** Only privileges
lift a rule. Because owning those files is power enough, starting a program
as uid 0 also needs `FILES_ANY`. There are no
set-user-id programs: `chmod` and `open` refuse those bits (`EINVAL`).

## Calls

| Call | What |
|---|---|
| 77 `getcred(struct c2o_cred *)` | Who the caller is. |
| `spawnx` with `C2O_SPAWNX_CRED` | Start the child as someone else (`struct c2o_spawnx_cred`). Needs `SETCRED`, and every privilege given. `execx` refuses the flag. |

Two errors: `C2O_EACCES` (the file's mode says no) and `C2O_EPRIV` (only the
owner, or a holder of a privilege, may).

## The rules
- **Class:** owner, else group, else everyone. The first that fits decides,
  even if a later one would allow more.
- **On the way to a file** every directory needs x. In a merged (overlay)
  directory both halves do, and listing it needs r on both.
- **Create** needs w and x on the directory. The new file is the creator's.
- **Remove and rename** need w and x on the directory; in a sticky one
  (`/tmp`, 01777) also being the file's or the directory's owner. A file
  that a rename replaces counts as removed.
- **Another name (`link`)** only for a file one owns, or can read and write;
  for a symbolic link only by its owner.
- **Symbolic links in a shared directory** (sticky and writable by all, like
  `/tmp`) are followed only when they belong to the follower or to the
  directory's owner (`EACCES`), so nobody can point another's write at
  another's file.
- **chmod** is the owner's. Giving a file to someone else needs `FILES_ANY`.
- **What a file was opened for holds** until it is closed, whatever happens
  to its mode, and also in a program that received the descriptor.
- **Append-only** (`C2O_ATTR_APPEND`, stored by c2fs as its `APPEND` flag, 0x100): can only
  grow; not cut, removed, renamed or made append-only without `AUDIT`. Who
  owns the directories above can still move the whole directory aside.
- **A new file's mode:** `open` and `mkdir` (call 15, which now takes
  a mode) use 0644 and 0755 when given 0; with `C2O_MODE_SET` the mode is
  used exactly, 0 included. Mac programs' `open` mode is honoured, less 022.
- **Run** needs x, and r (the kernel reads the file as the caller). Windows
  programs (`MZ`) need only r, since they come from systems without x.
  Files from archives get their mode from `vfs_archive_mode`: programs 0755,
  the rest 0644. A program started as someone else is opened as them.
- **Signals and memory figures of others:** the same user, and no privilege
  the caller lacks; or `PROC_ANY`. The services support packs call
  (`thread_terminate`, `proc_terminate`, `vfs_mount_ram`,
  `thread_set_class`) ask the same rules as the system calls. Ctrl-C comes from the kernel and always
  reaches the program in front.

## Privileges in use

| Privilege | Opens |
|---|---|
| `FILES_ANY` | every file and directory (to run one, someone must have x) |
| `PROC_ANY` | signals and figures of every process |
| `SETCRED` | starting programs as someone else |
| `PACKS` | installing and removing support packs. The archive is read as the caller; what is in it is written by the kernel and belongs to the system |
| `MOUNT` | `mount`, `umount` |
| `RAW_DISK` | `/dev/vdN`, whatever its mode |
| `DEVICES` | `/dev/display0`, `/dev/input/N`, `/dev/console` (a program that inherited the console open keeps it) |
| `URGENT` | urgent threads |
| `AUDIT` | making, removing and cutting append-only files |
| `NET_ADMIN` | changing interfaces, addresses and routes, the network's counters and hardware addresses, TCP and UDP ports under 1024, more than 64 UDP sockets, the last eighth of all TCP connections (N1, N2b) |

`USERS`, `UPDATE`, `TIME`, `POWER` and `LOG` are defined for later
milestones; nothing asks for them yet.

## Channels
The kernel fills in each message's sender: pid, tid, uid, gid, session and
privileges at the time of sending. A server trusts those, never what the
message says. `app` stays 0 until programs have identities.

## Limits today
- There is no login yet (U2), so the shell and what it starts run as the
  system user. `desk` starts the window server and its programs as other
  users (uid 20 and 1000, [window-server.md](window-server.md)).
- `/host` files carry the Mac's own user numbers.
- No umask. The Mac personality takes 022 off by itself.
- Mac programs see fixed modes in `fstat`, not the real ones.
- No access lists, no quotas, no per-user process limits.
- `sync` and listing the packs are open to everyone.

## Tests
- `tests/host/test_cred.c`: the rules against a model, 2,000,000 random
  questions.
- `tests/host/test_vfs_perm.c`: each operation by hand as four users, an
  overlay, a privileged device, links; then 300,000 random operations
  compared with a separate shadow tree that says which must be refused.
- Boot: `permissions`, `permissions-1cpu`: two people on the running system,
  an administrator with only `PACKS`, and the pack services asked as a person
  without privileges.
- Not tested end to end: the mode in a Mac program's `open` (its conversion is
  host-tested).
