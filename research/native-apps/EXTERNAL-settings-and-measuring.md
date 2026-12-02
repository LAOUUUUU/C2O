# External notes: settings stores and measuring performance

**Date:** 2026-12-01
**Researcher:** Haiku agent for session apps

Scope: technical prior art only (store designs and kernel/test mechanisms). No OS settings GUI is used as a model. Facts are cited; items not confirmed in a fetched source are marked **unverified**. Where a source page was unreachable or truncated, that is stated.

---

## Part A: settings stores

### A1. GSettings schemas and dconf
- GSettings schemas are authored as XML and compiled to a binary form by `glib-compile-schemas`. Each schema has a dotted ID. A schema has a fixed path (`/.../`) or is relocatable (no path; objects are created with an explicit path). [gtk.org Gio Settings]
- Key names: lowercase letters, digits, `-`; must start with a letter, not end with `-`, no doubled `-`. [gtk.org]
- Key types are GVariant types. Enum and flags keys have string underlying types, converted to numbers by accessors. [gtk.org]
- Defaults live in `<default>` elements. Translated defaults must stay valid serialized GVariants or runtime errors occur. `get_default_value()` returns the schema default; `get_user_value()` returns a user-set value if present. [gtk.org]
- Constraints: `<range>` (min/max) and `<choices>` with `<aliases>`. The range accessors are deprecated since 2.40. [gtk.org]
- Vendor overrides: `.gschema.override` files change default values without editing the schema XML. [gtk.org]
- Change signals: `changed` (per key, "potentially changed"), `change-event` (once per change event on the object), `writable-changed`, `writable-change-event`. [gtk.org]
- Backend: the `backend` property names the storage context. The page cites dconf as an example of lazy initialization: if no setting changes, its D-Bus service need not start. Writes return quickly to the caller but can be costly for other threads and processes. `sync()` waits for pending operations on the default backend. [gtk.org]
- Read cost and lock-free reads: **unverified**. The dconf README fetch failed (HTTP 406). From general knowledge only: dconf stores its tree in a GVDB file that readers mmap, so reads need no IPC and no locks, while one service writes and emits change signals. Re-check against the dconf source before relying on it.

### A2. Windows registry as a store
- `RegNotifyChangeKeyValue(hKey, bWatchSubtree, dwNotifyFilter, hEvent, fAsynchronous)` reports changes to a key or its subtree. Filter flags: NAME (subkey add/delete), ATTRIBUTES, LAST_SET (value add/delete/change), SECURITY. [MS Learn]
- The call detects a **single** change. The caller must call it again after each notification. [MS Learn]
- Pitfalls per MS docs: the same parameters must not be re-registered while a wait is pending (each call adds a wait, a resource leak). Changing filter or subtree flags requires closing and reopening the key. Calls from non-persistent thread-pool threads fire every time the thread exits. Changes from `RegRestoreKey` are not reported. A closed key signals the event. [MS Learn]
- Bloat: hives can grow large; MS documents a 2 GB limit per hive (except the system hive) and reports restarts blocked by hives over 2 GB. Its fix is manual compression of bloated hives. [MS KB 2498915 / MS Learn "Compress bloated registry hives"]
- Corruption: MS attributes hive corruption to unclean shutdowns and mid-write power loss, and to faulty RAM, cache or disk. Windows 10 1803 and later no longer auto-backs up the system hive to RegBack. [MS Learn]
- Security: Google Project Zero describes hive corruption under HKLM as a privilege-escalation route in most hives. [projectzero.google, 2025 registry series]
- Design note: the registry was meant as one central database-like store for applications and system settings. The critique is secondary (Coding Horror, unverified as a current view).

### A3. Android Settings provider and system properties
- `android.provider.Settings` exposes three namespaces: **System** (miscellaneous system preferences), **Secure** (system preferences apps can read but not write), **Global** (preferences that apply identically to all users). [developer.android.com]
- Permission detail: `WRITE_SETTINGS` and `WRITE_SECURE_SETTINGS` gate writes. The fetched page was truncated before the per-namespace sections; the exact permission matrix is **unverified** here.
- Change observation via ContentObserver on the settings URIs: **unverified** (not in the fetched portion).
- System properties (`getprop`/`setprop`): a device-wide key/value store. Each SELinux context has its own file under `/dev/__properties__/`, mapped `MAP_SHARED`. Reads go straight to the shared memory with no IPC. Writes go through a property service in init over a Unix socket. Only one process writes the area. [AOSP internal book; bionic source. Older snapshots; layout may differ by version.]
- Takeaway: split "read by memory map, write by one service" is the same shape as dconf.

### A4. Plain-file layering (systemd drop-ins)
- A unit `foo.service` may have `foo.service.d/`; every `*.conf` there is merged after the main file. [systemd.unit(5)]
- Precedence: `/etc/` overrides `/run/`, which overrides `/usr/lib/`. Drop-ins anywhere take precedence over the unit file itself. [systemd.unit(5)]
- Drop-ins with different names are applied in lexical order across directories. [systemd.unit(5)]
- Type-wide `type.d/` directories apply with lower precedence than name-specific ones. [systemd.unit(5)]
- Pattern: vendor defaults in a read-only location, user/admin overrides in a writable location, merged in a fixed order.
- Atomic write: write to a temp file in the same directory, fsync it, rename over the target. The fsync(2) page says fsync on a file does not guarantee the directory entry reached disk, so the directory must also be fsynced for the rename to be durable. [man7 fsync(2)] (Rename-specific wording is an inference from that statement.)

### A5. Change notification options
- **inotify watch on the file or directory.** Rename produces `IN_MOVED_FROM`/`IN_MOVED_TO` with a shared cookie. The pair is racy: other events may interleave, and it can be missing if renamed from outside the watched directory. Queue overflow drops events and emits `IN_Q_OVERFLOW` (wd = -1); the recommended recovery is rebuilding caches. Limits: `max_user_watches`, `max_queued_events`, `max_user_instances` per user. [man7 inotify(7)]
  - Pitfall: a reader must handle lost events by re-reading full state.
- **Version counter in a shared mmapped page (seqlock style).** Reader checks a sequence number before and after reading; odd = write in progress. Costs: writer must be a single writer; readers retry on torn reads; polling or a wake channel is still needed for "notify" (the counter alone does not wake a sleeping process). Lock-free reads, no syscall per read. General technique; no source fetched, so **unverified** for C2O-specific trade-offs.
- **Messages from a single writer service.** Simple and ordered; costs a round trip for each read unless the value is cached by the client, and the service must be running (dconf's lazy-start idea trades this off). [gtk.org for the write-cost note]

### A6. Schema validation, permissions, history
- Schema validation: GSettings checks types at compile time and ranges/choices at write time (range and choices are part of the schema XML). [gtk.org]
- Per-key permission: Android splits namespaces by permission (System/Secure/Global). [developer.android.com]
- Per-key admin-only: no source fetched for a general model. **Unverified** beyond the namespace split above.
- Rollback/history: MS notes that the system hive has no automatic RegBack since 1803 and recommends restore points, i.e. no per-key history in the registry. [MS Learn]. dconf history: **unverified**.

---

## Part B: measuring performance in tests

### B1. Input-to-screen latency in emulators and headless
- QMP: JSON protocol; command = `execute` + optional `arguments` + optional `id`; capability negotiation must run first; wrong-type or unknown arguments are rejected before side effects; some commands allow out-of-band execution (`query-qmp-schema` shows `allow-oob`). [qemu.org qmp-spec]
- `input-send-event` (Input section) and `screendump` (Remote desktop section) exist in the QMP reference. Their arguments and output format were **not** readable in the fetched page (truncated). Check the QMP reference (`qemu-qmp-ref`) directly before writing tests. **Unverified** details.
- Typometer (open source, Java): generates OS key events, captures the screen, and queries a single pixel per symbol; reports a frequency distribution of keystroke-to-character delay. This is the reference method for end-to-end latency measured by screen capture. [github.com/frarees/typometer]
- Host display refresh in QEMU or UTM does not reflect guest frames timing: the host window repaints at the host refresh and the guest framebuffer is copied; neither gives guest frame deadlines. **Unverified** (general reasoning, no source fetched). Use guest-side timestamps plus QMP screendumps of the guest framebuffer instead.
- Guest-side timestamps: the test must log when the input was injected (host clock or guest counter) and when the frame containing the change was presented. Compare on one clock.

### B2. Idle wake-ups and idle CPU
- The scheduler tick runs every 1 to 10 ms depending on configuration. On an idle CPU the tick is wasted work and blocks deep idle states whose target residency exceeds the tick period. [kernel.org cpuidle]
- Tickless idle (`CONFIG_NO_HZ_IDLE`, boot `nohz=off` to disable) stops the tick on idle CPUs when the governor predicts a long idle. [kernel.org cpuidle]
- Target residency: minimum time in a state to save energy. Exit latency: delay until the first instruction after wakeup. Wakeups that cut idle short waste energy; an early wakeup after tick stop reprograms the timer, which the doc calls expensive. [kernel.org cpuidle]
- Implication for C2O: "0% idle CPU" needs no periodic timer and no polling loop. Every component must block on an event (input, timer deadline, IPC). A measurable test: count timer and IRQ wakeups over a fixed idle window with no input. powertop-style wakeup counts are the usual tool; the exact powertop command is **unverified** here.

### B3. Start-up time (exec to first frame or output)
- No fetched source gives a standard procedure. Recommended definition (ours, **unverified** as an industry standard): timestamp at exec entry, at first frame present, and at first output byte; report cold (page cache empty) and warm (repeated runs) separately.
- Cold start needs cache dropping or a fresh image boot; in QEMU the first run after boot is the cold case.

### B4. Memory per process and budget gates
- RSS = resident pages; VmRSS = RssAnon + RssFile + RssShmem. PSS divides shared pages across the processes sharing them. `smaps_rollup` gives the summed fields plus Pss_Anon/Pss_File/Pss_Shmem and is cheaper than smaps. RSS accounting is asynchronous on SMP, so values can be imprecise; smaps is exact but slower. [kernel.org proc(5) filesystem doc]
- Chromium: binary-size monitoring combines a perf alert system, a commit-time trybot and a sheriff rotation. Older doc snapshots give alert thresholds of about 100 KB (desktop) and 16 KB (Android); the trybot checker has a `MAX_PAK_INCREASE` and normalized APK growth limit, and a commit footer can bypass the check with a justification. Current numbers must be checked on the live doc. [chromium.googlesource.com apk_size_regressions.md; trybot checker]
- Firefox AWSY ("Are We Slim Yet"): tracks memory across builds in CI (TaskCluster), with metrics in Perfherder. Test types: TP5/TP6 page loads and base memory. A resident-memory regression not explained by memory reporters can point to uncovered allocations (graphics, shared memory); JS-metric regressions can point to JS engine or GC issues. Regressions are tracked in bugs by tags. [firefox-source-docs AWSY]
- Fuchsia: memory_monitor / memory_monitor2 report memory by configured buckets; `ffx profile memory` captures VMO data. Whether per-component budgets are enforced in CI: **unverified** (search gave no enforcement source).
- rust perf.rust-lang.org and similar: **unverified** (not fetched in this session).
- Pattern to copy for a test harness: record a metric per commit, compare to a stored baseline with a small tolerance, fail on the threshold, and require a written override to bypass (Chromium's footer; AWSY's regression bug tags).

### B5. Published budgets (numbers and sources)
- 60 Hz frame budget: 1000 ms / 60 = 16.67 ms per frame (arithmetic).
- RAIL [web.dev/articles/rail]:
  - Response: complete a user-input transition within **100 ms**; process input events within **50 ms**.
  - Animation: produce each frame in **10 ms or less** (browsers need about 6 ms to render, leaving 10 ms for the app).
  - Idle: work in chunks of **50 ms or less**; user input interrupts idle work.
  - Load: interactive within **5 s** on mid-range mobile with slow 3G (first load); under **2 s** for later loads. The page notes that 1000 ms is a perception threshold, not a RAIL load budget.
- Nielsen response-time limits [nngroup.com]: **0.1 s** feels instantaneous (only the result is needed); **1 s** keeps flow of thought (delays need an indicator beyond 1 s); **10 s** holds attention (longer needs progress and interruption).

---

## Notes for the C2O plan (facts only, no design)
- Two shapes appear in prior art: (1) memory-mapped read with one writer service and an event (dconf-like, Android property-like); (2) file with layered defaults and an atomic write (systemd-like). Both need an explicit change-notification path; inotify queues can overflow, and a version counter alone does not wake a sleeper.
- Registry downsides in sources: hive size growth, power-loss corruption, and a large privilege-escalation surface when any writable store is shared.
- Latency and idle tests: use QMP input injection with guest timestamps, and count wakeups in an idle window. Keep the RAIL 50 ms input and 10 ms frame figures as the candidate budget numbers, marked as external guidance.

## Sources
- https://docs.gtk.org/gio/class.Settings.html (read 2026-12-01)
- https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regnotifychangekeyvalue (read 2026-12-01)
- https://learn.microsoft.com/en-us/troubleshoot/windows-server/performance/compress-bloated-registry (search result, read 2026-12-01)
- https://projectzero.google/2025/05/the-windows-registry-adventure-7-attack-surface.html (search result, read 2026-12-01)
- https://developer.android.com/reference/android/provider/Settings (read 2026-12-01, partial)
- https://aospbooks.github.io/aosp-internal-book/06-system-properties/ (search result, read 2026-12-01)
- https://www.freedesktop.org/software/systemd/man/latest/systemd.unit.html (read 2026-12-01)
- https://man7.org/linux/man-pages/man2/fsync.2.html (read 2026-12-01)
- https://man7.org/linux/man-pages/man7/inotify.7.html (read 2026-12-01)
- https://www.qemu.org/docs/master/interop/qmp-spec.html (read 2026-12-01)
- https://www.qemu.org/docs/master/interop/qemu-qmp-ref.html (read 2026-12-01, truncated)
- https://github.com/frarees/typometer (search result, read 2026-12-01)
- https://www.kernel.org/doc/html/latest/admin-guide/pm/cpuidle.html (read 2026-12-01)
- https://www.kernel.org/doc/html/latest/filesystems/proc.html (read 2026-12-01)
- https://chromium.googlesource.com/chromium/src/+/main/docs/speed/apk_size_regressions.md (search result, read 2026-12-01)
- https://firefox-source-docs.mozilla.org/performance/memory/awsy.html (search result, read 2026-12-01)
- https://fuchsia.googlesource.com/fuchsia/+/main/src/performance/memory/sampler/ (search result, read 2026-12-01)
- https://web.dev/articles/rail (read 2026-12-01)
- https://www.nngroup.com/articles/response-times-3-important-limits/ (read 2026-12-01)
- Not reached: dconf README (gitlab.gnome.org returned 406), kernel.org and GNOME pages returning 404 (one URL guess was wrong).
