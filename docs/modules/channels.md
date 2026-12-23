# Channels (K11b)

Messages between programs that carry bytes and open descriptors, with a
sender nobody can forge. Design:
[research/k11b-channels/RESEARCH.md](../../research/k11b-channels/RESEARCH.md),
decision [026](../decisions/026-channels-waiting-urgent.md).
Waiting for messages: [waiting.md](waiting.md).

## Files
| File | What |
|---|---|
| `kernel/include/chanq.h`, `kernel/core/chanq.c` | the queues and their rules (pure, host-tested) |
| `kernel/include/chan.h`, `kernel/core/chan.c` | ends as files; calls 68 `channel_create`, 69 `channel_write`, 70 `channel_read` |
| `kernel/fs/vfs.c` | `fd_install_n`: several fds or none |
| `kernel/core/ktest_k11b.c`, `user/chantest.c` | boot test `c2o.test=channels` |
| `tests/host/test_chan.c` | order, limits, refusals, and a 200,000-step model |

## Rules
- Two ends, messages both ways, whole and in order, up to 64 KiB and 16
  descriptors. 256 messages and 1 MiB of data wait at one end (full is
  `C2O_EAGAIN`).
- **Quotas:** 4,096 channels in the machine and 256 per process that made
  them (`C2O_EAGAIN`), wherever their ends are; an eighth of RAM in queued
  messages, and a quarter of that per maker (`C2O_ENOMEM`, which
  `wait_many` doesn't report). A message counts as the memory block it takes.
- **Write** copies the bytes and takes references to the files before it
  queues; `C2O_CHAN_MOVE` closes the sender's fds once queued. On an error
  nothing changed.
- **Read** takes a whole message or leaves it: `C2O_EMSGSIZE` (with the
  sizes it needs), `C2O_EMFILE`, `C2O_EFAULT` for buffers found bad before
  it starts. If another thread unmaps a buffer meanwhile, the new fds are
  closed and the message is gone. Neither call blocks; `wait_many` does.
- **Closed:** messages already sent are still read, then `C2O_EPIPE`;
  writing is `C2O_EPIPE` at once, without SIGPIPE. Messages nobody will
  read are freed and the files in them closed.
- **The sender** (`struct c2o_sender`) is filled in by the kernel for every
  message: the process and thread that wrote it. its uid, gid, session
  and privileges (U1, [permissions.md](permissions.md)); app is 0 until
  programs have identities. Ids are never reused.

## No cycles
Only a channel end can hold other files, so ends could sit in each
other's queues with nobody holding any. Two rules stop that:
1. a message with channel ends never enters the queue of an end that is
   itself in a queue (`C2O_EAGAIN`: try again once it has been received);
2. an end whose queue holds channel ends is never sent (`C2O_EBUSY`).

So the queue of an end in flight holds no ends. Sending a channel's own
end through it is `C2O_EINVAL`. Other files are never restricted. Until
the other end has been received, `wait_many` can say writable while rule 1
still refuses a message with ends.

## Locking
- One spinlock (`LOCK_RANK_CHAN`, 43) for every queue, held for list work
  only; wakes happen inside it. Bytes are copied and files looked up
  before, given out after.
- `read_lock` per end, so the first message stays first while its fds are
  installed. Order: `read_lock`, an fd table, the VFS lock.
- Queues empty in the vnode's `close` hook, outside every lock. Their
  messages go on one list of dead messages; a thread already freeing from
  it (`thread.chan_reaping`) only adds to it, so closing carried ends never
  recurses.

## Not done yet
A 64 KiB message takes a 128 KiB block (its header pushes it over).
