# 005: The VFS, RAM file system, initial archive and console terminal

**Date:** 2026-12-01 · **Status:** accepted (K6)

## Decision
- **Vnodes with an operations table and a mount table**, the classic
  shape: a file system supplies `lookup`, `create`, `remove`, `readdir`,
  `read`, `write`, `truncate`, `stat` and `release`; the VFS owns mounts,
  path walks, open files and descriptor tables. Mount lookup is by the
  longest matching path.
- **Paths are made canonical first, lexically** (`path_resolve`): the
  working directory is a canonical string, and ".." is resolved before
  the walk. With no symbolic links this names exactly the file a
  component-by-component walk would reach, and it means vnodes need no
  parent pointers and a removed working directory just makes later
  lookups fail with `ENOENT`. Symbolic links (later) will need the walk to
  restart on the link's target.
- **One sleeping lock for the whole VFS** (`vfs_lock`, a `kmutex`).
  Simple and obviously correct; file I/O to user memory may sleep under
  it. Devices opt out (`VOPS_UNLOCKED_IO`) because a console read blocks
  for as long as nobody types. Finer locking waits until something shows
  contention.
- **Wait queues are eventcounts** (a sequence number plus a list, under
  `sched_lock`): a sleeper passes the count it saw before checking its
  condition, so a wakeup that comes between check and sleep is never lost,
  and wakers (also interrupt handlers) never need the sleeper's lock.
  Sleeping locks, the console and child exits all use them.
- **ramfs**: directories are lists in creation order; file data is an
  array of physical pages with 0 as a hole; a node lives while it is
  linked or referenced (an unlinked file stays readable until its last
  close); 64 MiB per file and half of RAM for all files together.
- **The initial file system is our own archive format** (`C2OINIT1`: a
  16-byte header, then entries of type, name length, size, name, data,
  each padded to 8 bytes), built by `tools/mkinitfs.py` and embedded in the
  kernel image. Every field is bounds-checked; names may not escape (no
  "." or "..", no empty or leading-slash components). It is unpacked into
  ramfs at boot, so programs are ordinary files: `/bin/sh` and the test
  programs moved out of the kernel image.
- **devfs** is a static directory of device vnodes (`/dev/console`)
  mounted on `/dev`.
- **The console is a terminal with a line discipline** (pure, host-tested
  state): typed bytes are echoed and edited (Backspace/DEL, Ctrl-U,
  Ctrl-C), Enter finishes a line, Ctrl-D ends input on an empty line or
  hands over a partial one. Escape sequences (arrow and function keys)
  are swallowed whole and CR LF counts as one Enter. A read returns at
  most one line and blocks until one is ready.
- **spawn and exec take a path and an argument block** (NUL-terminated
  strings, at most 1024 bytes and 32 strings), copied to the top of the
  new stack with an `argv[]` under them: x0 = argc, x1 = argv. exec builds
  the new address space completely before touching the old one, so a
  failed exec leaves the program running; it then switches TTBR0 (same
  ASID), invalidates that ASID on every CPU, zeroes FP/SIMD and TPIDR_EL0
  and frees the old tables.
- **Children inherit fd 0-2 and the working directory**, nothing else (no
  close-on-exec needed yet); the kernel's children get the console on
  0-2. Files stay open across exec.
- **Init adopts orphans.** `wait(-1, ...)` waits for any child and
  `C2O_WNOHANG` polls; the shell, as init, waits for *any* child while a
  program runs, so orphans are reaped as they end. If init itself ends,
  the kernel adopts what's left and reaps it before powering off.
- **A kernel heap** with size classes and per-page headers, returning
  empty pages at once (the "every page comes back" checks keep working).

## Why
- The vnode/mount design is the one every later file system needs (disk
  file systems, a Hub pack's files, host folders under HVF), and it is
  the layer the Windows/Mac/Linux personalities will translate their file
  calls into.
- An archive embedded in the image needs no boot-loader support (QEMU's
  `-initrd`, UTM, real Macs all differ); its own simple format is easier
  to bounds-check and fuzz than CPIO and needs no foreign code.
- One lock and lexical paths keep K6 small enough to test completely
  (model-checked fuzzing of the whole VFS on the host).

## Limits
- No symbolic or hard links, permissions, owners or times; no `dup`,
  pipes or redirection beyond the shell's `echo >`; no signals, so the
  shell can't interrupt a running program (Ctrl-C only clears the line).
- Zombies reparented to the shell while it waits for typing are reaped at
  the next command (no signal to wake it).
- ramfs data may use at most half of RAM in all (then `ENOSPC`); there are
  no per-user quotas.
- A console read can't be interrupted (no signals), and a read whose copy
  to user memory failed would lose its line: the buffer is checked first,
  which is enough while processes have one thread.
- Paths are lexical: `/etc/motd/..` is `/etc`, though motd is a file.
- exec reads the whole program into one heap block, so programs are
  limited to 4 MiB for now.
- The initfs archive stays in the kernel image after unpacking (its pages
  are part of the image).
