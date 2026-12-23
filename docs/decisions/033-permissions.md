# 033: Users and permissions in the kernel (U1)

**Date:** 2026-12-23 · **Status:** accepted (the users plan was approved
2026-12-01; Lao asked to start it 2026-12-23)

Plan: `research/system-services`, section 2.1. How it works:
[permissions.md](../modules/permissions.md).

## Why
Until now every program could read, change and end everything. Logins, the
network and other people's programs all need a kernel that says no.

## Decision
- **Unix-style owner, group and mode**, because Mac and Linux programs
  expect them and c2fs already stores them.
- **Privileges instead of an all-powerful user 0.** Fifteen named bits. A
  service gets the ones it needs. uid 0 only owns the system's files; a
  program may be started as it only by someone who could write them anyway.
- **A credential never changes in a running process.** Becoming someone else
  means starting a new program (`spawnx` with `C2O_SPAWNX_CRED`). So a check
  never races a change, and there is no half-dropped state.
- **No set-user-id programs.** They are a long-standing source of holes. A
  program that needs more asks a service over a channel, and the kernel
  tells the service who is asking.
- **Checked when a file is opened**, not at each read or write.
- **The rules are pure functions**, separate from the code that asks them,
  so they are tested against a model.
- **Kernel threads have no credential** and are not checked.
- **Two errors**, `EACCES` (-33) and `EPRIV` (-34), so a program can say
  whether changing the file's mode would help. Mac programs see EACCES and
  EPERM. A shared folder's refusals from the host are now `EACCES`; they
  were `EROFS`.

- **Installed packs belong to the system**, whoever installed them, so an
  administrator's ordinary programs can't rewrite code others run.
- **The console is opened by privilege** and handed down, or any program
  could read what is typed, passwords included.

The security review (Sonnet, high) found the last two, planted links in
`/tmp`, modes that were dropped, and programs opened as their starter; all
ten findings are fixed and tested.

## Rejected
- Access lists: more to get wrong, nothing needs them yet.
- `setuid`-style calls that change the running process.
- Requiring x for Windows programs: files from a Windows disk never have it.

## Cost
Each path lookup asks one more question per directory. Programs written to
disk now need x, so test programs and pack installation had to set it.
