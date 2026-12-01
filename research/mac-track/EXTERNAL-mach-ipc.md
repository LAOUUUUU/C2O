# EXTERNAL: Mach IPC notes for C2O Darwin personality

Read date for every source: 2026-12-01. Raw notes, own words only. No code copied.
Items marked *unverified* were not confirmed from a fetched primary source in this pass.

## Source log (what was read, what failed)

| # | URL | Result |
|---|-----|--------|
| S1 | https://docs.darlinghq.org/internals/macos-specifics/mach-ports.html | Read. Concepts only. Does not say where Darling keeps the port namespace. |
| S2 | https://docs.darlinghq.org/internals/darlingserver/index.html | Read. Architecture summary. |
| S3 | https://docs.darlinghq.org/internals/darlingserver/rpc.html | Read. RPC transport and trade-offs. |
| S4 | https://developer.apple.com/library/mac/documentation/Darwin/Conceptual/KernelProgramming/Mach/Mach.html | Read (archived Apple Mach Overview). |
| S5 | https://web.mit.edu/darwin/src/modules/xnu/osfmk/man/mach_msg.html | Read (old XNU man page mirror). Options, header, dispositions, return codes. |
| S6 | https://opensource.apple.com/source/xnu/xnu-6153.81.5/osfmk/mach/message.h.auto.html | Fetched via search snippet only. Full fetch not obtained in this pass. |
| S7 | https://web.mit.edu/darwin/src/modules/xnu/osfmk/man/mach_msg_header.html | Search snippet only. |
| S8 | https://www.gnu.org/software/hurd/gnumach-doc/Port-Creation.html | Read. GNU Mach port creation. |
| S9 | https://ulexec.github.io/post/2022-12-01-xnu_ipc | Read. Hands-on Mach IPC notes (third-party blog). |
| S10 | https://git.saurik.com/apple/launchd.git/blob/ab36757d38bc3680d699f3d9d5c21650195fc635:/launchd/src/bootstrap.defs | Search snippet only. |
| S11 | https://opensource.apple.com/source/xnu/xnu-4570.61.1/osfmk/mach/mach_host.defs.auto.html and host_priv.defs (git.saurik.com mirror) | Search snippet only. Gave host_priv base 400 and an older mach_host base 200. |
| S12 | https://developer.apple.com/documentation/kernel/mach_absolute_time | FAILED (404). |
| S13 | https://developer.apple.com/documentation/kernel/1585225-mach_absolute_time | FAILED (404). |
| S14 | git.saurik.com mirror of task.defs and mach_vm.defs | FAILED (503). |
| S15 | GNU Mach Message-Transfer page | FAILED (ECONNRESET). |
| S16 | Jonathan Levin write-ups | NOT FOUND in search. |
| S17 | https://developer.apple.com/forums/thread/773820 | Search snippet only. mach_msg2 seen in a macOS 13 stack trace. |

Gap list: task (3400), mach_vm (4800) MIG bases, mach_absolute_time doc text, mach_msg2 design, Levin material, GNU Mach message transfer details.

---

## 1. Mach ports and rights

- *S4 (Apple Mach Overview, archived):* A port is one end of a one-way channel. A port right is the permission to use it. A task can use a port only through a right it holds. Rights can be copied or moved to other tasks through IPC. The page calls right ownership the fundamental security mechanism in Mach.
- *S4:* Rights types: receive, send, send-once, port set, dead name.
  - Receive: one per port, system-wide (port = multi-producer, single-consumer queue).
  - Send: many holders allowed.
  - Send-once: single use, MIG uses it for replies.
  - Port set: group of ports; one receive can dequeue from any member (similar to select/kqueue).
  - Dead name: left behind when the port is destroyed. The page does not define it in detail; standard Mach meaning = name whose port is gone.
- *S4:* Port names are per-task 32-bit integers, like file descriptors. A name means nothing in another task. The same port can have different names in different tasks.
- *S4:* A task gains rights by: insertion by another task, receiving them in a message, creating an object that returns a right, or special calls (mach_task_self, mach_thread_self, mach_reply_port).
- *S1 (Darling):* Confirms the per-task integer name model; does not say kernel-side vs server-side namespace.
- *S8 (GNU Mach):* mach_port_allocate creates a right in a task and returns a name not in use. Takes a right type (receive, dead name, port set). New receive right is in no port set and has no send rights. mach_port_allocate_name lets the caller choose the name; name must be unused and cannot be the reserved NULL or DEAD values; can return KERN_NO_SPACE. mach_port_insert_right and mach_port_extract_right move rights between names.
- *Unverified:* exact semantics of mod_refs (user reference counts) for send/send-once/receive. Not fetched in this pass. Needs mach_port.defs / port man page read.

## 2. mach_msg

Header (from S5 and S9, names only; exact order and sizes still to be checked against message.h, S6, not fully fetched):
- msgh_bits: disposition for remote and local ports, voucher disposition, and the COMPLEX flag.
- msgh_size: header + body size, excluding trailer.
- msgh_remote_port: destination on send; reply right on receive.
- msgh_local_port: reply port on send; port the message arrived on on receive (may be a port-set member).
- msgh_voucher_port: voucher (S9 mentions it; treat as present in modern XNU; *unverified* exact layout).
- msgh_id: user / MIG routine id (S5 says the man page does not describe it; S9 says it is user-defined).
- msgh_seqno (S5, receive side, stamped on dequeue).
- msgh_trailer_size (S5, kernel-appended trailer after body).

msgh_bits dispositions (S5):
- Send side (what the caller supplies, what receiver gets):
  - MAKE_SEND: caller gives a receive right, message carries a new send right from it.
  - COPY_SEND: caller keeps its send right, receiver gets one.
  - MOVE_SEND: caller gives up one reference, receiver gets it.
  - MAKE_SEND_ONCE: caller gives receive right, message carries a send-once right (only way to make send-once).
  - MOVE_SEND_ONCE: caller gives up its send-once right.
  - MOVE_RECEIVE: caller gives receive right, keeps send rights under same name; queued messages stay with port.
- Receive side: PORT_SEND, PORT_SEND_ONCE, PORT_RECEIVE (aliases for moved rights; name reuse rules differ).
- Header rights are processed atomically; body rights are not (S5).
- COMPLEX bit: must be set if body has port rights or OOL memory. Kernel treats it as a hint (S8/S7 older text). Value seen in a 2000s XNU header: 0x80000000 (*unverified for current XNU*).

Options (S5):
- MACH_SEND_MSG and MACH_RCV_MSG are independent. Both set = send then receive (a failed send skips receive). Neither = no-op.
- Send and receive timeouts in ms; zero is valid.
- Without interrupt flags, interrupted calls retry automatically (timeouts unreliable then). With them, return an interrupt error.
- MACH_RCV_LARGE: too-big message stays queued; caller gets header + trailer with real size and an error. If body fits but OOL does not, header/trailer/body returned with descriptors.
- Other receive options: notify port for dead-name notification; trailer format/element selection (seqno or sender security id); overwrite (mach_msg_overwrite only).

Complex body (S5):
- Port descriptors: one or more rights, same disposition per array. Arrays copied physically.
- OOL memory descriptors: deallocate flag (copy vs move), copy strategy (virtual COW or physical copy with size limit). Receiver gets newly allocated regions by default and must deallocate; overwrite variant writes into given buffer. Null, unaligned, non-page regions allowed.

Return codes (S5 grouping; names as described):
- Send, nothing done: message too small, no buffer, unreadable data, invalid header bits, invalid destination, invalid notify port, invalid reply port, invalid trailer.
- Send, message destroyed: unreadable OOL, right the caller doesn't hold, invalid kernel-processed descriptor, body item overran.
- Send, returned via pseudo-receive: timeout or software interrupt; rights restored, caller may resend.
- Send success: queued.
- Receive, nothing dequeued: invalid receive name, port in a set, timeout, interrupt, lost receive right, right moved into a set mid-call, too large without LARGE (stays queued with LARGE), descriptors too small, bad trailer request.
- Receive, message dequeued and destroyed: header resource shortage, invalid notify port, unwritable buffer, too large without LARGE, overwrite region unusable, mismatched descriptor types, port limits.
- Receive partial success: body shortage; message received, some rights/memory missing.
- Resource-shortage modifier bits: port name space, VM space, or kernel port/memory resources.
- Exact numeric values: *unverified* (need message.h / mach/message.h, S6).

mach_msg2 (macOS 13+):
- *S17 only:* seen in a macOS 13 stack trace as mach_msg2_trap under mach_msg2_internal under mach_msg_overwrite and mach_msg. No design doc found. *Unverified* what it changed or why. Next: XNU release for macOS 13 (xnu-8792 series) or libsystem_kernel symbols on a 13+ system.
- *S4 (Apple Mach Overview):* describes two families. mach_ipc family (preferred, tracks transaction state) and mach_msg family (stateless, legacy, deprecated). Trap-level is mach_msg_overwrite_trap; MIG wraps it.

## 3. MIG basics

- MIG generates client and server stubs from .defs files. Each file declares a subsystem with a name and a base message id (msgh_id). Routine n in that subsystem uses id base + n.
- Reply id = request id + 100 (standard MIG convention; *unverified in this pass*, check mig.h / a generated stub).
- NDR record: MIG messages carry an NDR record (byte order, char set, float format) after the header; *unverified detail, from prior knowledge.*
- Base ids:
  - host_priv = 400. VERIFIED (S11, host_priv.defs in XNU).
  - mach_host = 200 in a 2010-era release (S11, older). Current XNU value not verified.
  - task = 3400 (from our notes, *unverified*: MIG .defs fetch failed, S14).
  - mach_vm = 4800 (from our notes, *unverified*: S14 failed).
  - mach_port = 3200 (from our notes, *unverified*).
- Typical routines a normal libSystem start and life touches (from prior knowledge, *unverified* against a current source):
  - task_info, task_get_special_port, task_threads, task_suspend/resume (rare in normal programs).
  - host_info / host_statistics (vm stats, cpu load).
  - mach_vm_allocate, mach_vm_deallocate, mach_vm_protect, mach_vm_map (these are also traps).
  - thread_info, thread_policy_set, thread_get_state (rare).
  - mach_port_allocate, mach_port_deallocate, mach_port_mod_refs, mach_port_insert_right (see section 1).
  - semaphore_create, semaphore_wait, semaphore_signal (libdispatch/pthread paths).
  - clock_get_time, clock_sleep (clock service).
  - bootstrap_look_up, bootstrap_check_in (section 6).

## 4. Who calls Mach IPC in a normal macOS program

Public / commonly used Mach APIs (from prior knowledge, *unverified* this pass; S12/S13 failed):
- mach_absolute_time: returns a tick counter; convert to ns with mach_timebase_info (numer/denom). Commonly used by apps for timing. Commpage read is an internal detail.
- mach_timebase_info: gives the ratio. Read once.
- mach_task_self: current task port name (a per-task name, S4 mentions this as a special right).
- task_info: memory stats (TASK_VM_INFO, TASK_BASIC_INFO), used by apps for footprint.
- host_statistics / host_statistics64: VM stats for memory-pressure readouts.
- thread_policy_set: QoS / affinity hints (some apps).
- semaphore_create / semaphore_wait / semaphore_signal: Mach semaphores, used by some runtimes.

libSystem and frameworks that use Mach ports internally (from prior knowledge; partially supported by S9 and S4):
- malloc: uses mach_vm_* (or traps) for large/regions. *Unverified detail.*
- libdispatch: uses Mach ports and kevent-like mechanisms; mach-receive dispatch sources (S9 mentions).
- CFRunLoop: uses Mach ports for wakeup and source delivery. *Unverified detail.*
- XPC / launchd: bootstrap port lookups (section 6). S9 says launchd is the bootstrap server.
- notify, os_log / logd: Mach or XPC paths. *Unverified detail.*
- mach_absolute_time: commpage (kernel-mapped page) read, not an IPC call. *Unverified detail.*

Do ordinary third-party programs call mach traps / MIG directly? From prior knowledge (*unverified this pass*): yes for a small set, usually mach_absolute_time, mach_timebase_info, mach_task_self, task_info, host_statistics, thread_policy_set, semaphore_*. Most apps never touch raw IPC.

## 5. Existing designs outside XNU

Darling (S1, S2, S3):
- darlingserver is a userspace kernel server, comparable to wineserver in Wine. It provides services the XNU kernel provides on macOS.
- Design favours reusing existing XNU code over reimplementing services; project first built services in a kernel module, then switched to adapting parts of XNU ("easier").
- Conserves fds, CPU, threads, memory. Runs managed threads as userspace microthreads (fibers) with cooperative scheduling on Linux worker threads; Linux threads rejected as too heavy.
- Mach traps: Mach system calls (negative numbers, not on Linux) are mostly implemented in darlingserver and built around Mach ports (S1, S2).
- Transport: darlingserver RPC runs over Unix datagram sockets, one socket per managed thread (S3). Datagrams chosen to use one server-side fd instead of one per connection. Trade-off: no sequenced-packet lifecycle guarantees.
- Client: generated wrappers (generate-rpc-wrappers.py) in libsystem_kernel style; return value: negative = RPC failure, positive = server error, zero = success. Most calls uninterruptible; long waits opt in to an interrupt error (S3).
- Mach traps called via server are run in a duct-taped context and results written into client pointers as in XNU (S3).
- Rejected: ptrace-based code injection to run server requests in the client (no async API; ties up a server thread) (S3).
- Port namespace location (kernel-side vs darlingserver): *unverified*; S1 does not say.

GNU Mach / GNU Hurd (S8):
- Classic Mach 3-style: mach_port_allocate, mach_port_allocate_name, insert/extract_right; port rights as described in section 1.
- Message transfer page failed to fetch (S15); mach_msg details here come from S5 (Apple), not GNU Mach. Do not assume GNU Mach matches Apple on dispositions or return codes.

macOS direction (S17, prior knowledge, *unverified*): Apple moved some IPC work out of kernel-only paths over time (mach_ipc family, mach_msg2). Not enough sourced here to state a trend.

Pros / cons for a small new OS (analysis, not sourced fact):
- Kernel-side port namespace:
  - Pro: one trusted place for rights, dead-name handling, port-set wait; matches XNU model; fewer context switches for mach_msg.
  - Con: more kernel code and attack surface; rights logic must be correct in-kernel.
- User-space server (Darling-style):
  - Pro: small kernel; easier to debug; can reuse code; crashes isolated.
  - Con: every port op is two context switches; dead-name and port-set semantics need server-side notification paths; need trusted server for all rights.
- Recommendation to decide, not made here.

## 6. launchd bootstrap

From S9 and search snippets (S10). Apple launchd sources and man-page snippets:
- bootstrap port: a special port the process inherits; used to look up services.
- bootstrap_look_up: returns a send right to a service registered under a name. Not guaranteed active (S10 header comment).
- bootstrap_check_in: a launchd job receives the receive right for a Mach service declared in its launchd.plist MachServices. Fails if the name is not in the plist (S10).
- bootstrap_register: deprecated; current guidance is to call bootstrap_check_in instead (S10, public bootstrap.h).
- Unknown or inactive service: returns an error, or forwards to the inherited bootstrap port when forwarding is allowed (S10 launchd source reading).
- Minimum if no launchd exists (analysis): a process can run with no bootstrap port set, or with a minimal bootstrap server that answers look_up and check_in for a fixed set of names; no MachServices plist. Needs a bootstrap MIG subsystem and a special-port slot. *Unverified* exact subsystem id for bootstrap.defs (S10 bootstrap.defs fetch not done).
- Jonathan Levin: not found in this pass (S16).

## Open items for the decision

1. Confirm message.h numeric values and header field order from S6 (full fetch needed).
2. Get task.defs and mach_vm.defs base ids (S14 failed).
3. Get mach_absolute_time and mach_timebase_info docs (S12/S13 failed).
4. Get mach_msg2 design source (XNU for macOS 13).
5. Get GNU Mach message transfer page (S15 failed).
6. Find port-namespace location in darlingserver source (S1 silent).
