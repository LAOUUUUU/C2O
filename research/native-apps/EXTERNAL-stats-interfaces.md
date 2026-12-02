# External notes: system statistics interfaces

**Date:** 2026-12-01
**Researcher:** Haiku agent for session apps

Scope: how other kernels expose process, CPU, memory, I/O and power statistics to user programs. Facts with sources; anything not confirmed in a source is marked **unverified**. Interfaces and behaviour only, no code. Measurement tools (top, htop) are named only as data sources.

---

## 1. Process and system stats interfaces, and their cost

### 1a. Linux procfs (text)
- `/proc/<pid>/stat` is a single space-separated text line; utime and stime are fields 14 and 15 (in clock ticks). Per-process CPU% is computed by a reader from two samples and the elapsed time. [salivity htop article, secondary; kernel procfs docs]
- `/proc/stat` gives system-wide CPU time per CPU (user, nice, system, idle, iowait, irq, softirq, steal, ...) in ticks. [unverified field list in this pass; see kernel proc docs]
- Cost: every refresh of a tool like htop walks `/proc` and opens and parses one text file per process. The cost scales with process count times refresh rate. **No measured CPU% for htop/top with many processes was found in this pass (gap).** Any number has to come from our own measurement (e.g. with a process count sweep).
- Caveat from a console-tool comparison: a scan sees only processes alive at scan time, so short-lived processes are missed and per-process totals may not sum to the system total. [Netdata comparison article, secondary]

### 1b. Linux taskstats (netlink, binary)
- Generic netlink family; the client opens a NETLINK_GENERIC socket and sends a command carrying a pid or tgid attribute. A pid returns one task's stats; a tgid returns summed stats for the process. [kernel taskstats docs]
- Binary payload: `struct taskstats` inside netlink attributes; header `include/linux/taskstats.h` is the ABI.
- Exit data: a listener registers a CPU mask (ASCII CPU list); on task exit on those CPUs the kernel pushes per-pid stats, and a per-tgid record when the last thread exits. [kernel taskstats docs]
- Flow control: if a listener falls behind, data is lost and the kernel reports ENOBUFS; mitigations are bigger receive buffers, more listeners with fewer CPUs each, CPU affinity per listener. [kernel taskstats docs]
- Cost: one request/response per query, no text parsing, but it is an async socket protocol (more code in the client than a file read).

### 1c. Linux pidfd and the 2024-2026 binary mount calls
- `pidfd_open(2)` (Linux 5.3+) returns an fd for a pid; it becomes readable (poll/select/epoll) when that process exits; the pid is not recycled while the fd is held. [man7 pidfd_open(2)]
- `statmount(2)` / `listmount(2)`: binary mount-table query pair; `listmount` enumerates mount IDs with pagination, `statmount` returns a `struct statmount` for one mount ID. No glibc wrapper (called via `syscall(2)`). Requires CAP_SYS_ADMIN in the user namespace. [man7 listmount(2), statmount(2)]
- The man pages say `statmount` first went to the mailing list in June 2024. **Whether they first shipped in Linux 6.8 is unverified in this pass** (the search did not confirm the version).
- Relevance: these are binary, typed, per-object query calls. They are for mounts, not process stats, but they show the direction Linux is taking (typed queries instead of parsing text).
- "procfs binary" proposals: **not researched in this pass (gap).**

### 1d. FreeBSD sysctl `kern.proc` (binary `kinfo_proc`)
- `kern.proc` sysctl nodes return an array of `struct kinfo_proc`, defined in `sys/sys/user.h`. The library wrapper `kinfo_getproc(3)` (first in FreeBSD 7.0) wraps sysctl with the KERN_PROC_PID MIB and returns a fixed record. [FreeBSD cgit/man pages]
- Header rule noted in the source: `sizeof(struct kinfo_proc)` must equal `KINFO_PROC_SIZE` on all platforms after any change; spare fields exist and vary by revision. [FreeBSD user.h comments]
- A 2024 commit documented previously missing `kern.proc` OIDs (session, gid, rgid) in `sysctl(3)`. [FreeBSD dev-commits 2024-10]
- Field-by-field layout: **unverified in this pass; read `sys/sys/user.h` at the target revision.**

### 1e. Darwin (kernel interface only)
- `libproc` exposes `proc_listpids`, `proc_listchildpids`, `proc_pidinfo` (with a flavor such as a task-info flavor, copying into a caller buffer; a return of zero or less means error). Declared in XNU `libproc.h`; flavor definitions in `sys/proc_info.h`. [XNU libsyscall headers, opensource.apple.com]
- The flavor name `PROC_PIDTASKINFO` appears in the Rust binding source, but no official Apple doc page for it was retrieved. **Status: unverified against Apple docs; confirm from the XNU header.**
- `host_statistics` / host-level counters: **not verified in this pass.**

### 1f. Fuchsia Zircon `zx_object_get_info` (typed binary query per object)
Verified from the Fuchsia reference page (read 2026-12-01). Each topic takes a specific handle type and returns a typed struct array:

| Topic | Handle | Buffer |
|---|---|---|
| ZX_INFO_PROCESS | Process | zx_info_process_t[1] |
| ZX_INFO_PROCESS_HANDLE_STATS | Process | zx_info_process_handle_stats_t[1] |
| ZX_INFO_TASK_STATS | Process | zx_info_task_stats_t[1] |
| ZX_INFO_TASK_RUNTIME | Job, Process or Thread | zx_info_task_runtime_t[1] |
| ZX_INFO_THREAD_STATS | Thread | zx_info_thread_stats[1] |
| ZX_INFO_CPU_STATS | info Resource | zx_info_cpu_stats_t[1] |
| ZX_INFO_KMEM_STATS | info Resource | zx_info_kmem_stats_t[1] |
| ZX_INFO_KMEM_STATS_COMPRESSION | info Resource | zx_info_kmem_stats_compression_t[1] |
| ZX_INFO_MEMORY_STALL | stall Resource | zx_info_memory_stall_t[1] |

- Notes from the page: ZX_INFO_CPU_STATS is marked "many values being retired in favor of a different mechanism"; in it, `page_faults` and `exceptions` are deprecated and return 0. No topic is marked expensive on the page. An earlier search snippet said ZX_INFO_TASK_STATS "can be relatively expensive to gather" (header comment, unverified in the current page).
- Shape to note: one typed struct per (object, topic); the caller picks the topic, so there is no text parsing and no global scan.

### 1g. Windows NtQuerySystemInformation (SystemProcessInformation)
- One call returns a variable-length buffer, a list of per-process records, each followed by its thread records. [Microsoft winternl.h docs]
- Microsoft's public docs show only a partial layout (most fields as reserved bytes) and say the function may change; the full layout comes from community reverse-engineering references (NtDoc, phnt-based headers). [learn.microsoft.com; ntdoc.m417z.com; geoffchappell.com]
- Related classes: SystemExtendedProcessInformation and SystemFullProcessInformation (per Geoff Chappell). Field offsets must be checked against a current build.

---

## 2. CPU accounting accuracy

- **Tick-based sampling** (classic Linux `/proc/stat`, `/proc/<pid>/stat`): time is charged in whole ticks at each timer interrupt; accuracy depends on the sample landing on the running task. Consequence: a short task can be over- or under-charged.
- **Precise accounting**: Linux `CONFIG_VIRT_CPU_ACCOUNTING_GEN` provides generic on-demand virtual CPU-time accounting, reusing the context-tracking subsystem (already used by full-tickless RCU), so it needs no architecture code; it can be switched on and off at runtime. [LKML patch 4/7 (2013); kernel vtime.h mirror]
- The newer naming split: the older `CONFIG_VIRT_CPU_ACCOUNTING` became `..._NATIVE` (arch hardware timer), with `_GEN` separate. [vtime.h mirror; secondary]
- IRQ time accounting (`irqtime`): **not researched in this pass (gap).**
- **Cost of reading CNTVCT_EL0 per switch:** the Arm register reference describes the virtual count as physical count minus a hypervisor-controlled offset. [df.lth.se AArch64 CNTVCT_EL0 page] Linux's arm64 timer code reads it after an ISB and an ordering barrier; the "stable" accessor adds erratum-workaround retries. [LKML arch_timer patch 2026-02] On ARMv8.6+ CNTVCTSS_EL0 is the self-synchronised variant preferred for timing. [kernel mailing list]
- **No published cycle count for an MRS read of CNTVCT_EL0 was found (gap).** Measure on the target CPU. Under a hypervisor, a trap would make the cost far higher; the trap case is documented for PMCCNTR (cycle counter), not CNTVCT, so it does not transfer directly.
- Implication for C2O: an ARM64 generic-timer read per context switch is cheap in principle (one system-register read plus barrier), but this needs a measurement before a design decision.

---

## 3. Per-core load, idle time and PSI (Linux)

- Per-core load in Linux comes from `/proc/stat` per-CPU lines (tick counters), so it has the tick-sampling limit above. [kernel docs; unverified field details]
- **PSI (Pressure Stall Information)**, by Johannes Weiner. Files `/proc/pressure/cpu`, `memory`, `io`. [kernel PSI docs]
  - Each file has a `some` line (share of time at least some non-idle task is stalled on that resource) and, for memory and io, a `full` line (all non-idle tasks stalled at once). The CPU `full` line is defined only at cgroup level; at system level it is reported as zero for compatibility (since 5.13). [kernel docs; mirror note]
  - Averages over 10, 60 and 300 seconds, plus a cumulative total in microseconds.
  - Triggers: write a threshold such as "some <stall_us> <window_us>" to get a poll/notify when the stall exceeds it. Window bounds: newer docs say 500 ms to 10 s, with monitoring update interval 50 ms to 1 s; unprivileged users need multiples of 2 s. [kernel PSI docs; mirror versions differ, check the version]
  - Cgroup v2 has a `cpu.pressure`, `memory.pressure`, `io.pressure` per cgroup with the same format.
- Why useful for a monitor: PSI answers "is the system short of resource" directly (latency loss) where utilisation% does not. It is cheap to read (a few lines) and the trigger form avoids polling.

---

## 4. Memory accounting: RSS, PSS, USS

- **RSS**: pages of a mapping currently resident in RAM for this process. Counts shared pages in full in every process that maps them. [proc(5) man, smaps_rollup]
- **PSS**: each shared page's size divided by the number of processes mapping it, summed. Needs per-page map counts from the kernel. [proc_pid_smaps(5)]
- **USS**: not defined in the sources read. Commonly taken as Private_Clean + Private_Dirty (memory unshared with other processes). [smaps fields; the exact definition is **unverified** against the kernel docs]
- Kernel support: `/proc/<pid>/smaps` has per-mapping fields (Rss, Pss, Private_Clean, Private_Dirty, Shared_*, etc.). `/proc/<pid>/smaps_rollup` (since Linux 4.14) merges all mappings into one synthetic entry, each field summing the per-map values. [kernel ABI procfs-smaps_rollup]
- Cost: the upstream motivation for smaps_rollup reported 0.03 s user time vs 8.28 s for smaps over 1000 iterations (for summing PSS) — shows that full per-mapping walks are the expensive path. [kernel patch note, via search]
- Pss_Anon, Pss_File, Pss_Shmem split exists in newer kernels. [man page]

---

## 5. Event-driven vs polling

- **Polling cost**: a 1-second refresh of a full process scan costs one full walk per second regardless of change. The cost is proportional to (process count x fields read). Sampling only while the monitor is visible removes this cost when hidden.
- **Process start/exit notification**:
  - Linux **proc connector** (`cn_proc`, netlink group CN_IDX_PROC): events for fork, exec, exit (and others), sent to a bound listener after it subscribes; event payloads carry pid and tgid, exit adds exit code and signal. The kernel does not report multiple event types in one message. [connector docs via search; cn_proc.h mirror]
  - Linux **pidfd + poll**: per-process; readable on exit; race-free because the pid is not recycled while the fd is open. Does not tell you about new processes; combine with a scan or the connector. [man7 pidfd_open(2)]
  - **kqueue EVFILT_PROC** (BSD): NOTE_EXIT (exit status in data), NOTE_FORK, NOTE_TRACK (follows children). An anecdotal forum report says the event is removed after the process terminates (EV_ONESHOT-like behaviour); **not documented in the page read; unverified.** [OpenBSD kqueue(2); FreeBSD test sources]
- Taskstats exit-data (section 1b) is also an event source for exit with per-process totals.

---

## 6. I/O counters

- **Per-process** `/proc/<pid>/io` (since Linux 2.6.20): `rchar`, `wchar` (bytes passed through read/write-family syscalls, including page-cache hits), `syscr`, `syscw` (syscall counts), `read_bytes`, `write_bytes` (bytes that reach the storage layer), `cancelled_write_bytes` (truncation correction; can make net I/O look negative). Read requires ptrace read access. Counters may tear on 32-bit-style systems. [proc_pid_io(5)]
- **Per-disk** `/proc/diskstats` and `/sys/block/<dev>/stat`: cumulative counters per device (reads/writes completed, sectors, ms spent, etc.); the field count grew over versions (15 in older docs, 17 in 6.15 docs). Field 9 is the number of in-progress I/Os, not a counter. Partitions carry fewer fields. Counters reset on boot or device reattach; readers must handle resets. Times have ns precision since 4.19, truncated to ms in the file. [kernel admin-guide iostats; version-specific field counts — verify against target kernel]
- **Per-interface network counters**: out of scope for this pass (C2O has no networking yet).

---

## 7. Energy, thermals, battery on ARM64

- **SCMI sensor protocol (ID 0x15)**: under the SCMI firmware node, `#thermal-sensor-cells`; a thermal zone references a sensor by phandle and sensor ID. [kernel DT binding arm,scmi.yaml]. Also SCPI (older) has a similar thermal-sensors pattern. [kernel DT binding arm,scpi]
- **ACPI** (battery, thermal zones, `_TMP` etc.) exists on ARM64 server/desktop platforms; not researched in detail in this pass (**unverified details**).
- **Apple SMC** on Apple silicon: described only as existing; no documentation was retrieved in this pass; any detail would come from reverse-engineered sources and is **unverified**.
- **QEMU virt board**: documented as PCI/PCIe, flash, PL011 UART(s), RTC, fw_cfg, PL061 GPIO, optional SMMUv3, virtio-mmio transports. No thermal sensor, battery, or hwmon device is in its device list. [QEMU virt.rst] So a C2O QEMU target exposes none of these; the power/thermal surface would need either an emulated device we add or be reported as "unavailable".

---

## Gaps and things to measure ourselves

1. No measured CPU% for top/htop with many processes. Needs our own sweep if we want to justify a sampling rate.
2. No cycle count for a CNTVCT_EL0 read on real hardware or under a trap.
3. Darwin proc flavor layout and FreeBSD kinfo_proc field list not checked against official pages.
4. Linux statmount/listmount first-shipping version not confirmed (believed 6.8, unverified).
5. "procfs binary" proposals not researched.
6. IRQ time accounting (`irqtime`) not researched.
7. USS definition not confirmed in kernel docs.

## Sources

- https://docs.kernel.org/6.8/accounting/taskstats.html (read 2026-12-01)
- https://docs.kernel.org/accounting/taskstats.html (read 2026-12-01)
- https://docs.kernel.org/6.14/accounting/psi.html (read 2026-12-01)
- https://docs.kernel.org/7.0/accounting/psi.html (read 2026-12-01)
- https://man7.org/linux/man-pages/man2/listmount.2.html (read 2026-12-01)
- https://man7.org/linux/man-pages/man2/statmount.2.html (read 2026-12-01)
- https://man7.org/linux/man-pages/man2/pidfd_open.2.html (read 2026-12-01)
- https://man7.org/linux/man-pages/man5/proc_pid_io.5.html (read 2026-12-01)
- https://man.archlinux.org/man/core/man-pages/proc_pid_smaps_rollup.5.en (read 2026-12-01)
- https://sources.debian.org/src/linux/6.16.9-1/Documentation/ABI/testing/procfs-smaps_rollup (read 2026-12-01)
- https://docs.kernel.org/admin-guide/iostats.html (mirror: https://docs.kernel.org/6.15/admin-guide/iostats.html) (read 2026-12-01)
- https://lkml.indiana.edu/1301.2/01194.html (vtime generic accounting patch, read 2026-12-01)
- https://tangled.org/tjh.dev/kernel/blob/v6.0/include/linux/vtime.h (read 2026-12-01)
- https://lists.infradead.org/pipermail/linux-arm-kernel/2026-February/1105607.html (arch_timer virtual counter accessor, read 2026-12-01)
- https://df.lth.se/~getz/ARM/SysReg/AArch64-cntvct_el0.html (read 2026-12-01)
- https://fuchsia.dev/reference/syscalls/object_get_info (read 2026-12-01)
- https://fuchsia.googlesource.com/fuchsia/+/67fec6d/docs/syscalls/object_get_info.md (read 2026-12-01)
- https://cgit.freebsd.org/src/tree/lib/libkvm/kvm_proc.c (read 2026-12-01)
- https://man.freebsd.org/kinfo_getproc (read 2026-12-01)
- https://lists.freebsd.org/archives/dev-commits-src-all/2024-October/046451.html (read 2026-12-01)
- https://opensource.apple.com/source/xnu/xnu-7195.81.3/libsyscall/wrappers/libproc/libproc.h.auto.html (read 2026-12-01)
- https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntquerysysteminformation (read 2026-12-01)
- https://ntdoc.m417z.com/system_process_information (read 2026-12-01)
- https://man.openbsd.org/man2/kqueue.2 (read 2026-12-01)
- https://www.kernel.org/doc/Documentation/devicetree/bindings/arm/arm%2Cscmi.txt (read 2026-12-01; current file is arm,scmi.yaml in the kernel tree)
- https://qemu.googlesource.com/qemu/+/refs/heads/block/docs/system/arm/virt.rst (read 2026-12-01)
- https://salivity.github.io/htop/article/how-does-htop-read-metrics-from-proc (secondary, read 2026-12-01)
- https://netdata.cloud/blog/netdata-processes-monitoring-comparison-with-console-tools (secondary, read 2026-12-01)
- https://android.googlesource.com/kernel/common/+/56aae8ee7423204abd10d796420a6a2c61567b61/drivers/connector/cn_proc.c (cn_proc source mirror, read 2026-12-01)
