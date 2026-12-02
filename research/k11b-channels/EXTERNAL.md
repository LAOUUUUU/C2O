# K11b: external notes (channels, waiting, credentials)

Collected 2026-12-02 from official documentation pages only; facts and
links, no code read or copied. **[verified]** = the page was fetched and
read in this pass; **[snippet]** = seen only in search results.

## Message channels: Zircon's documentation [verified]
- A message is at most 65,536 bytes and 64 handles; a handle to the channel
  being written may not be in its own message.
  https://fuchsia.dev/reference/syscalls/channel_write
- Handles in a write are consumed on success and on failure; a separate
  call keeps them on failure. Closing the last handle to an end destroys its
  unread messages and closes the handles in them; messages already written
  to the other end stay readable.
  https://fuchsia.dev/fuchsia-src/reference/kernel_objects/channel
- A signal says what an object's state is now; the page warns a waiter may
  wake and find nothing left, when another reader was faster.
  https://fuchsia.dev/fuchsia-src/concepts/kernel/signals
- wait_many: 64 items at most; closing a handle that is being waited on ends
  the wait with an error. https://fuchsia.dev/reference/syscalls/object_wait_many

## Windows: WaitForMultipleObjects [verified]
- Any or all; "all" changes no object's state until every one is signalled;
  "any" returns the lowest signalled index. No duplicate handles. Closing a
  handle during the wait is undefined behaviour.
  https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitformultipleobjects

## Mach ports (Apple, archived, 2013) [verified]
- A port set is received from as one unit; port rights move between tasks in
  messages; one task holds a port's receive right.
  https://developer.apple.com/library/archive/documentation/Darwin/Conceptual/KernelProgramming/Mach/Mach.html

## Local sockets: unix(7), man-pages 6.19 [verified]
- At most 253 fds per message; a limit on fds sent and not yet received
  (ETOOMANYREFS). Credentials either per message (pid, uid, gid, checked by
  the kernel) or the peer's at connection time.
  https://man7.org/linux/man-pages/man7/unix.7.html
- A socket may be sent through a socket, so unreachable cycles can form and
  those kernels need a collector for them; the collectors had races.
  [snippet] https://bugs.freebsd.org/227285 and
  https://reviews.freebsd.org/D23142 (search results only; the kernel sources
  in those results were not opened).

## Scheduling: seL4 MCS tutorial [snippet]
- Execution time as a budget per period bounds what a thread can take.
  https://docs.sel4.systems/Tutorials/mcs.html
