# External research: window server and compositor architecture

Read 2026-12-01 by a Haiku research agent.

Scope: protocol docs, design docs and published write-ups only. No source code was read or copied. Where a claim comes from a search-result summary rather than a page I opened, it is marked (from search summary). Anything not read is UNVERIFIED.

---

## 1. Wayland core model and protocols

### 1.1 wl_surface: state, commit, frame callbacks
- wl_surface state is double-buffered: requests change *pending* state, and `wl_surface.commit` makes it current as one atomic step. (https://wayland.freedesktop.org/docs/html/apa.html ; no date shown, copyright 2008-2013)
- `attach` sets the pending buffer; the surface size comes from the buffer size adjusted for buffer transform and scale. Attaching NULL removes content on the next commit. (same page)
- From wl_surface version 5, non-zero x/y in `attach` is an error; use `wl_surface.offset`. (same page)
- `damage` takes surface-local rectangles and accumulates as a union until commit; `damage_buffer` takes buffer-local rectangles and is the preferred form for new clients. (same page)
- `frame` creates a callback that marks a good moment to draw the next frame; it applies on the next commit and fires once per request. The callback carries a time in ms with an undefined base. Servers should not send them for invisible surfaces. (same page)
- Once a buffer is committed, there is no pending buffer until the next attach. (same page)

### 1.2 wl_buffer.release and wl_shm pools
- The compositor sends `wl_buffer.release` when it no longer uses the buffer; only then may the client reuse that memory. A buffer that was attached and replaced before a commit gets no release. (https://wayland.freedesktop.org/docs/html/apa.html ; no date)
- A release may arrive before the frame callback of the commit that used the buffer; the book notes this is typical when the compositor keeps a GPU copy of the contents. (https://wayland-book.com/ , page date not shown)
- A `wl_shm_pool` is a shared-memory object created from a file descriptor. Buffers created from one pool share its mapping. A buffer keeps the pool alive; `resize` may only grow the pool. (https://wayland-book.com/ protocol chapter, no date shown)
- wl_shm formats: argb8888 (0) and xrgb8888 (1) must be supported by every renderer; rgb565 (0x36314752) and c8 are optional. Unless another extension says otherwise, pixel values are pre-multiplied alpha. (https://wayland.freedesktop.org/docs/html/apa.html ; no date)
- An 8-bit alpha-only format (a8) exists in newer wayland.xml; I did not confirm it on a page I read. UNVERIFIED.

### 1.3 Wire format
- Each message starts with two 32-bit words: sender object id; then upper 16 bits = total message size in bytes (header included, minimum 8), lower 16 bits = opcode. (http://wayland.freedesktop.org/docs/book/Protocol.html ; no date)
- Argument types are not tagged on the wire; the receiver knows them from the XML.
- Every argument is 32-bit aligned, padding is undefined. Types: int/uint (32-bit), fixed (signed 24.8), string (32-bit length incl. NUL, bytes, pad), object (32-bit id, 0 = null), new_id, array (32-bit byte length, bytes, pad), fd. (same page)
- fds are NOT in the body: they travel as ancillary data on the UNIX socket, in the same order as the fd arguments. Receivers must queue incoming bytes until whole messages are present because ancillary data can attach to any byte. (same page)
- Object ids: client ids 2 to 0xfeffffff; server ids 0xff000000 to 0xffffffff; id 1 is wl_display; ids are densely allocated. (same page)

### 1.4 Presentation feedback and timing
- `wp_presentation.feedback(surface, callback)` asks for timing of the commit that is current on that surface. Each feedback object delivers once; several for the same commit receive the same data. (https://wayland.app/protocols/presentation-time ; footer © 2026, no specific date)
- `presented` carries: tv_sec_hi/lo, tv_nsec (0..999999999), refresh (ns to next refresh; 0 if unknown), seq_hi/lo (vblank counter, MSC-compatible), flags (vsync 0x1, hw_clock 0x2, hw_completion 0x4, zero_copy 0x8, fixed_rate 0x10, variable_rate 0x20). (same page)
- `discarded` means the content was superseded or the surface was destroyed. Feedback objects end after `presented` or `discarded`. (same page)
- The clock id is sent on bind; it is a POSIX clockid_t on POSIX, does not jump, and applies to presentation timing only. (same page)

### 1.5 Pacing protocols (staging)
- `wp_fifo_v1`: a `set_barrier` attached to a commit makes later updates wait for the display refresh; clients must still use frame callbacks or timestamps for throttling in all cases. (https://wayland.app/protocols/ ; search summary, not read directly)
- `wp_commit_timing_v1`: attaches a target timestamp to a surface commit; only one commit timer per surface, else `commit_timer_exists`. Both were added in wayland-protocols 1.38 as staging protocols. (https://www.phoronix.com/news/Wayland-Protocols-1.38 , search summary; https://wayland.app/protocols/commit-timing-v1 , page not read)
- A KDE bug report says KWin supports fifo-v1 from Plasma 6.4; commit-timing support in KWin was not confirmed. UNVERIFIED.

### 1.6 xdg_shell: configure / ack / synchronized resize
- `xdg_surface.configure` ends a configure sequence; state events before it are applied atomically when it arrives. (https://wayland.app/protocols/xdg-shell ; footer © 2026, no page date; xdg_wm_base v7 listed)
- The client must `ack_configure` (with the serial) before its next `commit`. Acking one serial consumes all earlier ones; reusing or inventing a serial raises `invalid_serial`. (same page)
- A width or height of 0 in configure means the client picks the size. Configured states "should not be applied immediately". (same page)
- States include maximized, fullscreen (client must obey geometry), resizing (size is a maximum), activated, tiled_*, suspended, constrained_* (since v7). (same page)
- Synchronized resize: window geometry and surface content are double-buffered and take effect on commit; the ack step lets the compositor wait until the client has drawn at the new size. (same page)

### 1.7 xdg-decoration (client vs server side decorations)
- Not read in this pass. UNVERIFIED for protocol details; general fact (decoration mode negotiated between client and compositor) is widely used but I did not open its page.

### 1.8 linux-dmabuf-v1
- Lets a client hand the compositor GPU buffers as dmabuf file descriptors, one fd per plane, each with offset, stride and a 64-bit modifier (opaque layout/tiling/compression token). Created with `create` (async) or `create_immed`. (https://wayland.app/protocols/linux-dmabuf-v1 ; footer © 2026, no page date; protocol copyright 2014-2015)
- Format advertisement via the `format`/`modifier` events is deprecated from version 4; clients use feedback objects instead. (same page)
- Feedback objects send a format table, then tranches in descending preference, each with a target device, flags (`scanout` = direct scan-out likely, `sampling` = efficient sampling, v6+), and format/modifier indices. (same page)

### 1.9 Explicit sync (linux-drm-syncobj-v1)
- Client attaches an acquire timeline point (compositor waits on it before sampling) and a release timeline point (compositor signals it when done with the buffer). (https://wayland.app/protocols/linux-drm-syncobj-v1 ; no page date, footer © 2026)
- Both points must be set if and only if a non-null buffer is attached in that commit. Same timeline: acquire value must be lower than release, or `conflicting_points`.
- The compositor may release out of order and may release without reading; separate timelines per buffer are recommended.
- While a sync object exists, implicit sync may be ignored and `wl_buffer.release` delivery becomes undefined. The protocol is in testing.

### 1.10 Viewporter and fractional scale
- `wp_viewporter`: `set_source` = crop rectangle in buffer coordinates (fixed point), `set_destination` = integer surface size; both apply on commit; bad values raise `bad_value`. Unset source = whole buffer; unset destination = buffer size. (https://wayland.app/protocols/viewporter ; no page date, protocol copyright 2013-2016)
- `wp_fractional_scale_v1`: `preferred_scale` is a numerator over 120 (180 = 1.5x). Pattern: buffer is logical size times scale, viewport destination = logical size, buffer_scale stays 1. Example on page: 100x50 surface at 1.5x uses a 150x75 buffer. Toplevel rounding is half away from zero. (https://wayland.app/protocols/fractional-scale-v1 ; protocol copyright 2022, page footer © 2026)

### 1.11 Security model
- The `wp_security_context_v1` staging protocol lets a sandbox engine register a new connection (its own listening socket) with metadata; the compositor "can then restrict the features that the sandboxed connections can use." It warns that nested security contexts can allow escalation and recommends withholding the global or raising an error. The page does not list what is restricted. (https://wayland.app/protocols/security-context-v1 ; copyright 2021, footer © 2026)
- The general claim "a Wayland client cannot read other clients' pixels or inject input into them" is the usual design intent, but I did not read a page that states it explicitly in the protocol docs. UNVERIFIED as a documented guarantee; the restrictions are compositor policy.

---

## 2. Other architectures (from design docs)

### 2.1 Fuchsia Scenic / Flatland
- Flatland is Scenic's 2D composition API; clients build a retained scene graph that Scenic merges into one global graph. Layers are rectangles positioned in X/Y. (https://fuchsia.dev/docs/concepts/ui/scenic/flatland ; page shows no date, only a 2021 roadmap URL)
- Images must be allocated through the `Allocator` protocol; transferring an image resource does not copy pixels. (same page)
- Clients queue changes and commit with `Present()`; the scene is stateful, so incremental changes between presents are allowed. (same page)
- A child Flatland instance gets a View to join the global View Tree; ParentViewportWatcher and ChildViewWatcher carry parent/child info. Input flows through ViewBoundProtocols. (same page)
- Flatland's transform nodes and images are listed in its scene dump doc. (https://fuchsia.dev/fuchsia-src/development/ui-input/flatland_scene_dump ; search summary)
- "Present credits" (a per-client budget of outstanding presents, with an error when exceeded) is referenced in a FIDL definition (`additional_present_credits`). The mechanism was NOT confirmed from a current page; treat as UNVERIFIED.

### 2.2 Haiku app_server
- Server-side drawing: BView draw calls are sent as messages to a ServerWindow in the app_server; the server executes them with its own painter (AGG-based software rendering). (https://haiku-os.org/docs/develop/servers/app_server/graphics.html ; page shows © 2021, no revision date; search summary for the message model)
- Double buffering per drawing session: all drawing from one BView::Draw() goes to the back buffer and is copied to the front when the session ends. Unbatched draws outside a session are copied to the front immediately, causing flicker. (same page)
- Newly exposed areas are filled with the view colour at once to avoid "stamping". (same page)
- Design rationale recorded there: single-buffer design came from BeOS-era RAM limits; the layer abstraction allows remote drawing and direct framebuffer access; hardware 2D acceleration is little used because CPUs are often faster at 2D. (same page)

### 2.3 Plan 9 rio and devdraw
- rio is a window system implemented as a 9P file server: each client gets its own /dev/cons and /dev/mouse-style files, so it is network-transparent without network-specific code. (https://plan9.io/sources/contrib/uriel/doc/misc/rio_slides.pdf ; Pike slides, date not read; Wikipedia summary; search summary)
- The predecessor 8½ served files such as cons, mouse and screen in /dev. (search summary of 8½ paper, https://plan9.io/sys/doc/8%C2%BD/8%C2%BD.pdf)
- devdraw (plan9port) is a Unix-hosted draw-device shim with its own protocol, not 9P; its own man page says it should probably be a standard 9P server. (https://9fans.github.io/plan9port/man/man1/devdraw.html ; search summary, date not shown)

### 2.4 Arcan (SHMIF)
- Arcan's clients ("frameservers") run as separate processes and talk to the engine over SHMIF, a shared-memory segment with control metadata, input and output event ring buffers, and dynamically sized video and audio regions. (https://github.com/letoram/arcan/wiki/Shmif ; wiki page not opened, from search summary)
- The site describes SHMIF as "a lock-stepped data model with a C API" and the display-server role as central, with crash resilience through relaunching clients. (https://www.arcan-fe.com/ ; page dates: last post 2026-10-23, release 0.7.1 tagged 2025-12-27)
- No page titled "A12" was found; I cannot confirm what "A12" refers to. UNVERIFIED.

### 2.5 Redox OS Orbital
- Orbital is the display server, window manager and compositor in one userspace service, reached through an `orbital:` scheme. (https://doc.redox-os.org/book/ch04-09-graphics-windowing.html ; search summary; no date shown)
- Redox book states there are no GPU drivers yet; LLVMpipe (CPU GL) and VirtIO 2D are the working paths. (search summary of the Redox book, UNVERIFIED for the current state)
- The Orbital internal design (window protocol message formats) was not read. UNVERIFIED.

### 2.6 Server-side drawing vs client buffers (trade-off summary)
- Server-side drawing (Haiku, rio): apps send drawing ops; the server rasterizes. Gains: one place to change the backend, remote drawing is natural, small clients. Costs: every op crosses IPC; the server must hold drawing state; toolkit freedom is limited to the server's primitives; server-side cost scales with clients.
- Client buffers (Wayland, Fuchsia, Arcan): apps rasterize (or GPU-render) into buffers; the compositor only composes and scans out. Gains: toolkit freedom, GPU use by the client, the compositor stays simple. Costs: each window owns a full-size buffer (memory); synchronization is needed (release, sync points); remoting requires shipping pixels or an extra protocol layer.
- Latency: client buffers add at least one buffer copy or handoff; server-side ops add a message per batch. Both trade-offs above are design reasoning from the sources, not measured numbers.

---

## 3. Damage tracking

- `damage` / `damage_buffer` are the client's declaration of what changed; the compositor repaints only the union of damage on each output. (https://wayland.freedesktop.org/docs/html/apa.html ; no date)
- EGL_EXT_buffer_age: `eglQuerySurface(EGL_BUFFER_AGE_EXT)` returns the number of frames since the back buffer's contents were defined. Age 0 = undefined contents. Double-buffer exchange usually gives 2, triple usually 3, a copy gives 1. The age must be queried before drawing. (https://registry.khronos.org/EGL/extensions/EXT/EGL_EXT_buffer_age.txt ; spec revision 12 (2013), revision 13 (2021))
- Accumulating damage across a swap chain: with age N, the app must redraw the union of damage from the last N frames for that buffer. The app tracks this itself; the spec says ownership must follow window system events. (same spec)
- EGL_KHR_partial_update: `eglSetDamageRegionKHR` sets the area to redraw before any drawing; after posting, the region resets to the whole surface; drawing outside the region gives undefined contents (not an error). Works with buffer age. (https://registry.khronos.org/EGL/extensions/KHR/EGL_KHR_partial_update.txt ; Version 14, dated 2025-04-24)
- Damage expansion through effects: a blur (or any sampling effect) changes pixels inside its radius, so the damaged area must grow by the effect's sampling footprint. Evidence:
  - KWin bug 515568 (informal comment): damage-tracking changes meant the blur effect no longer expanded its repaint area; the team said it needs a better fix. (https://bugs.kde.org/show_bug.cgi?id=515568 ; date not read)
  - `ext-background-effect-v1`: the blur region is given in surface-local coordinates, clipped to the surface, applied on commit; the blur algorithm and its sampling footprint are compositor policy. (https://wayland.app/protocols/ext-background-effect-v1 ; date not read)
  - A blur-protocol merge request (ext-blur-v1 proposal) is still open per search summary. UNVERIFIED status.
- Practical consequence: damage for a window with blur = window damage dilated by the blur footprint, clipped to the blur region, and the occluded content behind it must be redrawn too.

---

## 4. Frame scheduling and display budgets

### 4.1 Repaint window (Weston)
- Weston delays repaint so that the composite finishes just before the vblank deadline. The repaint window is the time from the start of repaint to the deadline; the delay is frame period minus the window. Default 7 ms in the 2015 patch notes, configurable as `repaint-window` in weston.ini. (https://www.collabora.com/about-us/blog/2015/02/12/weston-repaint-scheduling/ ; dated 2015-02-11 (page-stated 2015-02-12 URL))
- Too short: the vblank can be missed; too long: the compositor itself misses the vblank. If the window exceeds a frame period, it falls back to the old repaint-on-vblank behaviour. (same post)
- Frame callbacks are sent at post-repaint, so clients get almost a full frame to draw. Driving repaint from presentation feedback gives the lowest latency but raises the risk of clients missing the deadline. (same post)
- A 2018 Weston bug report (bug 106736) says a visible frame rate near half the app rate appeared without vsync; tuning advice in the thread was to try larger or smaller windows. (https://bugs.freedesktop.org/show_bug.cgi?id=106736 ; 2018, search summary)

### 4.2 KWin and Mutter
- KWin's render loop delays compositing until close to the next vblank and exposes an estimated next presentation time to effects. (search summary of KWin write-ups; https://invent.kde.org/plasma/kwin/-/issues/22 "Better compositing timing algorithm", date not read)
- KWin measures render time with GL query objects to start compositing later. (search summary, https://planet.kde.org/xavers-blog-2024-06-24-fixing-kwins-performance-on-old-hardware , 2024-06-24 URL date)
- Mutter WIP MR 1620 adds automatic frame-clock dispatch and frame-callback delaying to reduce input and presentation latency (WIP; status unknown). (https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/1620 ; search summary)
- Double vs triple buffering: KWin historically double-buffers; an issue proposes falling back to triple buffering on low-end hardware. Mutter had WIP triple-buffer work. The KMS/DRM atomic path allowed only one queued frame, which KWin had to patch to queue two (search summary). (https://invent.kde.org/plasma/kwin/-/issues/124 ; date not read)

### 4.3 Budgets
- Frame period is 1000/Hz: 16.67 ms at 60 Hz, 8.33 ms at 120 Hz (arithmetic).
- A compositor that misses one vblank slips the frame by a full refresh period (Weston post; KWin write-ups).
- Input-to-photon latency numbers: no measured figures were read. A Phoronix article reports NVIDIA's X.Org vs Wayland latency testing with KWin 6.7.4 and Mutter 49.7; I did not read the numbers. UNVERIFIED.

### 4.4 Adaptive sync (VRR)
- wp_presentation's `refresh` is 0 when the output is variable-rate, and `variable_rate` flag exists (see 1.4). Behaviour of VRR scheduling was not read. UNVERIFIED beyond the flag definitions.

### 4.5 Direct scanout and planes
- For a fullscreen client, the compositor can point the scanout address at the client's buffer instead of compositing on the GPU (Wayland book, search summary). (https://wayland-book.com/ ; no date)
- KMS planes: primary (main output), overlay (extra layers), cursor (pointer). Compositors put the cursor on the cursor plane and may place some surfaces on overlays with GL for the rest (Weston mixed mode). (search summary; NVIDIA Weston doc https://docs.nvidia.com/jetson/l4t/... not read)
- Opaque, single-surface fullscreen is the usual trigger; non-opaque or multi-surface windows block scanout (KDE bug report, search summary). Mutter added scanout for cropped/scaled surfaces on the primary plane only (MR 3177, search summary).
- Cursor plane: KWin treats the cursor as its own plane and runs one atomic test for primary + cursor + overlays, falling back if it fails (search summary, KWin write-up).
- Known driver/game regressions with direct scanout exist (user reports in Hyprland discussion 14843). UNVERIFIED as current.

---

## 5. Memory

- Per-buffer cost is width * height * bytes-per-pixel. Examples (arithmetic, not measured): 1920x1080 xrgb8888 = 8,294,400 bytes (about 7.9 MiB); double-buffered = two of those. 1280x720 = 3,686,400 bytes per buffer. rgb565 halves the cost (2 bytes/pixel). An 8-bit alpha mask is 1 byte/pixel if a8 is available (UNVERIFIED).
- Triple buffering adds one more full-size buffer per window.
- Published RSS numbers for compositors: none found. A Gentoo forum post reports "about 70M RAM" for cage with no method or version given (single anecdote, UNVERIFIED). Weston, sway and labwc: no measured numbers found. UNVERIFIED.
- Measurement method (from practice, not a source): read VmRSS and PSS (smem) from /proc/<pid>/status for the compositor and its helpers, with no clients, after the process has settled, using identical versions and backend.

---

## 6. Scene graph, animation and input routing

### 6.1 Retained layer tree
- Flatland: retained scene graph, transform and image nodes, a single global graph built from client graphs (section 2.1). (https://fuchsia.dev/docs/concepts/ui/scenic/flatland ; no date)
- Animations inside the compositor: the compositor can keep moving an element while the client is stalled, because the client only sets targets. Evidence: KWin exposes a presentation-time estimate so effects can time animations (section 4.2). Specific animation APIs were not read in this pass. UNVERIFIED for specific systems.
- "Implicit animation" (property changes on a layer interpolate automatically when set) is a generic concept; no source read in this pass beyond this note. UNVERIFIED.

### 6.2 Input routing (Wayland)
- Input region: `wl_surface.set_input_region` sets the area that receives pointer/touch; the effective region is the intersection of the buffer region and the input region; a NULL region means the whole surface. (GNOME Bugzilla 762661 snippet, search summary; https://bugzilla.gnome.org/show_bug.cgi?id=762661 ; date not read)
- Pointer focus: the surface under the pointer gets enter/motion/leave. At the start of a grab the previous focus gets leave events (2015 wayland-devel grab patch, search summary).
- Keyboard focus: a separate concept from pointer focus; the compositor chooses the keyboard focus surface. Mutter sets keyboard focus to the active grab's surface (xorg-devel thread 2017, search summary).
- Exclusive layer surfaces with an empty input region can still capture pointer focus in some compositors (Hyprland discussion 14136, search summary) — compositor policy, not protocol.
- Full grab semantics are in wayland.xml (wl_seat/wl_pointer); not read in full here. UNVERIFIED in detail.

---

## 7. IPC and shared memory

- Shared memory: wl_shm pools are a file descriptor mapped by both sides (section 1.2). Dmabuf and syncobj fds use the same ancillary-data path (sections 1.3, 1.8, 1.9).
- fd passing: UNIX socket SCM_RIGHTS-style ancillary data, in order with the message fd arguments (wayland book; the book does not name SCM_RIGHTS — UNVERIFIED that the term is used there, the mechanism is UNIX fd passing).
- Wakeups: Wayland is a byte stream read by an event loop (epoll-style); no futex or eventfd requirement is in the protocol. The Arcan SHMIF uses ring buffers in shared memory (section 2.4). Futex/eventfd specifics were not read. UNVERIFIED for the wakeup mechanism in Arcan.
- Ring buffers for commands: Haiku sends drawing ops as messages (section 2.2); Arcan's SHMIF has input/output event rings (section 2.4).

---

## 8. Accessibility plumbing

- AT-SPI over D-Bus: historical design — a registry daemon forwards global events; apps and AT clients talk through object references; moved from CORBA/Bonobo to D-Bus because the older stack was too large for embedded devices; a separate accessibility bus was used. (https://live.gnome.org/Accessibility/Documentation/GNOME2/ATSPI2-Investigation/Background ; ~2008, historical; search summary). Current AT-SPI bus docs were not read. UNVERIFIED for present-day behaviour.
- AccessKit design: the provider pushes a tree of nodes (integer ids, roles, attributes, actions) to a platform adapter, which keeps a full copy and implements the platform API (AppKit, AT-SPI over D-Bus, UI Automation). Pull is avoided; the adapter calls back only when an assistive technology requests an action. Node ids must be stable. (https://accesskit.dev/how-it-works/ ; footer © 2024)
- Update granularity differs by toolkit: some send changed nodes only, others rebuild the tree on structural change; one uses per-node hashes to rebuild only changed nodes (search summary of adapter sources, not copied). (https://github.com/AccessKit/accesskit ; date not read)
- For a window server: it must expose each app's tree to the AT bus, route AT actions back to the owning client, carry focus and keyboard routing across apps, and survive clients that do not provide a tree (fallback). These are design requirements derived from the sections above; no single source states them.

---

## Lessons for C2O

1. Make the window-server protocol double-buffered with an explicit commit, as Wayland does. It gives atomic resize and a clear point where the compositor may read client buffers.
2. Use a configure/ack pair for resizes so the compositor can wait for the client to draw at the new size; avoid stretching stale content.
3. Put buffer lifetime under an explicit release event (per buffer) and a per-buffer count of in-flight frames. The memory bound depends on it.
4. Budget RAM per window as width*height*bpp per buffer; with a ~200 MB base-system cap, prefer xrgb8888 for opaque windows, rgb565 only where colour loss is acceptable, and cap double/triple buffering by policy.
5. Use frame callbacks for pacing and a separate presentation-feedback path for measuring; do not drive repaint from feedback alone (Weston post: lower latency, more missed deadlines).
6. Keep a repaint window (Weston-style): start compositing late, sized by measured GPU/CPU repaint time, so the compositor does not miss vblank.
7. Track damage per surface and carry buffer age per swap-chain buffer; any blur or shadow effect must dilate damage by its sampling footprint, and the blurred region must be redrawn from what lies beneath.
8. Give the scene graph retained transforms and opacity owned by the compositor, so motion continues when a client stalls. Keep the client's role to content updates.
9. Route input through an input region per surface (intersection with the buffer region), separate pointer focus, keyboard focus, and grabs; test grabs with popups early.
10. Use fd-passing for buffers and sync objects, with a message stream that queues bytes until full messages arrive; keep ids dense and reserve a range for server-allocated ids.
11. Design accessibility as a push tree with stable node ids and a per-platform adapter; expose it over a bus that the compositor can reach without polling the client.
12. Expose direct scanout for one fullscreen opaque surface, and a cursor plane, from the start; the compositor must fall back to composition when the atomic test fails.
13. Keep one sandbox/security-context concept: clients in a sandbox get a restricted connection, and nested restriction is forbidden (security-context-v1).
14. Measure RSS and PSS on the real hardware before committing to a budget; no published numbers were found for the candidates.

---

## UNVERIFIED (summary)

- xdg-decoration protocol details (section 1.7): not read.
- "Clients cannot read other clients' pixels or inject input" as a documented guarantee: not found in a protocol page.
- wl_shm a8 format: not confirmed on a page read.
- Fuchsia "present credits" mechanism: not confirmed.
- Arcan "A12": no source found.
- Orbital internal message format: not read.
- Redox GPU state: only a search summary.
- Input-to-photon numbers: none read.
- Adaptive sync (VRR) scheduling behaviour: not read.
- Direct scanout regressions: user reports only.
- Per-compositor RSS numbers (Weston, sway, labwc, cage): none measured or published; the cage 70 MB figure is a single anecdote.
- Specific implicit-animation APIs: not read.
- Futex/eventfd wakeup in Arcan SHMIF: not read.
- AT-SPI present-day bus behaviour: only 2008-era pages read.
- ext-blur-v1 status: open merge request per search summary only.
- KWin commit-timing-v1 support: not confirmed.
- Frame-callback pacing in Mutter/KWin beyond the cited WIP MRs: status not confirmed.
