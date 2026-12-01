# Research: the C2O desktop (design language and GUI stack)
**Date:** 2026-12-01
**Status:** Plan only, waiting for Lao's approval. Every open question is decided (Lao named Twinlight; Lao asked the `gui` session to decide the rest, 2026-12-01). No code.
**Researcher:** Claude Code (session `gui`, Opus; web research by Haiku agents; critique by Sonnet, effort high, and its findings fixed)

## Question
What does C2O's desktop look and feel like, and what has to be built, in
what order, to get from today's serial console to that desktop? That
covers C2O's own design language (material, geometry, type, colour,
motion, accessibility, fonts, icons), the rendering stack (window server,
compositing, the translucent material, frame and memory budgets), the
drivers and kernel pieces underneath, the native toolkit that native apps,
our AppKit (Mac track M9) and our user32/gdi32 (Windows track W8) all sit
on, the shell and the first apps; then a milestone list (G1...) and the
questions only Lao can answer.

## Context
- **Targets** ([docs/roadmap.md](../../docs/roadmap.md), Lao 2026-12-01):
  C2O boots to a GUI; the image stays under 700 MB; the base system runs in
  under 200 MB of RAM. Every milestone reports what it costs.
- **Today:** K1-K7 on `dev` (boot, interrupts, MMU, SMP, EL0 processes,
  VFS and shell, modules and signed packs) and W0. Output is a PL011 serial
  console. There is no display, input, shared memory between processes,
  threads in a process, pipes or wait-on-many. K8 (exec hooks, then user
  `mmap`) is being built; K9 (threads, futex, signals, pipes) and K10 (VFS
  limits, ns time, CSPRNG) are next.
- **Who needs a window server:** the Mac track's M9 (an AppKit subset over
  the C2O window server, [research/mac-track](../mac-track/RESEARCH.md)
  section 7.4 and its open question 5), the Windows track's W8
  (user32/gdi32 over the window server,
  [research/windows-track](../windows-track/RESEARCH.md) section 3 and
  [EXTERNAL-user32-gdi.md](../windows-track/EXTERNAL-user32-gdi.md)),
  roadmap phase 6 (a Wayland bridge for Linux programs) and phase 8
  (virtio-gpu, then our own 2D/3D API). The Hub (K7's `hub` command) gets a
  GUI too.
- **The old project's lessons.** [LESSONS-from-MacxOS.md](../../docs/LESSONS-from-MacxOS.md)
  lists HVF and kernel traps (I-cache sync, plain LDR/STR for MMIO, GICv3
  only, UTM uses PCI and USB devices, no shared scratch buffers in system
  calls). The old project also had a small window server; what it learned,
  read from its decision records (no code reused):
  - one damage *bounding box* failed: a top bar plus a bottom bar made it
    the whole screen; a short list of rectangles (it used 8, merging the
    pair that grows least) fixed it;
  - screenshot tests must check right after each redraw step, because a
    later full redraw hides missed damage;
  - every shape loop must be clipped before it runs (a 16x16 redraw once
    walked a whole window's shadow);
  - menus that are drawn and menus that are hit-tested must come from one
    layout function (they drifted apart once);
  - handle 0 must never name an object (a hover to "no window" wrote
    through a free slot);
  - a clipboard written into the kernel would have crashed it: clipboard
    and drag-and-drop belong in user space;
  - fonts pre-rasterised at build time were a cheap first step;
  - UTM gives an ARM VM a USB 3 controller (qemu-xhci) with a USB tablet
    and keyboard, plus Intel HDA sound, all on PCI; QEMU `ramfb` worked as
    a first display on `virt`.

## Findings

### Internal: what exists and what doesn't
| Piece | State | Where it comes from |
|---|---|---|
| Driver registry (C++ drivers from the DTB) | yes, K1 | display and input drivers register here |
| `ioremap`, GICv3 SPIs, wait queues | yes, K2-K6 | device MMIO and interrupts (all SPIs on CPU 0) |
| Buddy allocator | yes, K3, **up to order 10 = 4 MiB contiguous** | virtqueues; a 1080p ramfb frame (7.9 MiB) does not fit one block |
| Device files (`/dev`), fds, blocking reads | yes, K6 (devfs, 32 fds) | `/dev/display0`, `/dev/input/*` |
| Scheduler | one run queue, 20 ms round-robin slices, 100 Hz tick (K4) | a compositor can be delayed by a whole slice |
| User `mmap` | K8 part b (private anonymous and file-backed) | mapping buffers into a process |
| **Shared** mappings between processes | **missing** | client buffers, the core of the design |
| Threads in a process, futex | K9 | render threads, toolkit threads |
| A channel with handle passing, wait on many | **missing** (K9 pipes carry bytes only) | the window-server protocol |
| Kill a process from outside | K9 (Mac plan K-d) | hung apps, "force quit" |
| ns clock, short deadline timers | K10 (ns time) | frame pacing, springs |
| `fdt_reg` through `ranges`, `interrupt-map` | `ranges` on the `harden` branch, `interrupt-map` missing | PCIe |
| PCIe host bridge, virtio-pci, xHCI | **missing** | UTM's devices, `virtio-gpu-pci` |
| Pseudo-terminals | **missing** | the Terminal app |
| Users, sessions, permissions | **missing** | login screen, device ownership |

### External: graphics output ([EXTERNAL-gpu-display.md](EXTERNAL-gpu-display.md))
- **ramfb:** a guest writes a small big-endian config (`addr` u64,
  `fourcc`, `flags`, `width`, `height`, `stride`) to the fw_cfg file
  `etc/ramfb` through the fw_cfg DMA register; QEMU then shows that RAM. It
  wants **one physically contiguous** buffer, has no vsync and no damage.
  QEMU's `virt` page recommends `virtio-gpu-pci` and doesn't mention ramfb;
  the old project used ramfb on `virt` (observed, not documented).
- **virtio-gpu 2D** (command names and numbers from a Linux header; the spec
  text, section 5.7, still has to be read in full): `GET_DISPLAY_INFO`,
  `RESOURCE_CREATE_2D`, `RESOURCE_ATTACH_BACKING` (a scatter list of guest
  pages, so no large contiguous block is needed), `SET_SCANOUT`,
  `TRANSFER_TO_HOST_2D` (rectangles), `RESOURCE_FLUSH`, a cursor queue
  (`UPDATE_CURSOR`, `MOVE_CURSOR`) and a display-change event. Feature bits:
  VIRGL, EDID, RESOURCE_UUID, RESOURCE_BLOB, CONTEXT_INIT. **No vblank event
  was found in the command set** (to confirm in section 5.7); the guest
  paces itself from its own timer and treats a completed `RESOURCE_FLUSH`
  as handed over, not as shown: QEMU's own UI refreshes on a timer the guest
  can't see.
- **virtio-gpu 3D** (as of 2026-12-01): virgl (OpenGL) and Venus (Vulkan)
  each need a whole GL or Vulkan driver stack in the guest plus blob
  memory. Mesa documents them for Linux hosts; Venus on Mac hosts was still
  patches under review upstream (RFC Dec 2025, series March 2026); UTM calls
  GPU acceleration experimental for Linux guests. QEMU 11.1.4 is the
  current stable (2026-11-28).
- **Bare-metal M-series display:** the firmware brings up the display
  coprocessor and leaves a framebuffer; the GPU is driven through a firmware
  coprocessor whose structures change between firmware versions (Asahi's
  public write-ups, facts only). A boot framebuffer is the realistic first
  step there; a GPU driver is far off and needs its own clean-room decision.

### External: input ([EXTERNAL-input.md](EXTERNAL-input.md))
- **virtio-input:** an event queue of 8-byte events (`type`, `code`,
  `value`, little-endian) using the evdev numbering (`EV_KEY`, `EV_REL`,
  `EV_ABS`, `SYN_REPORT`, `BTN_LEFT`, `REL_WHEEL`, `REL_WHEEL_HI_RES`), a
  status queue (LEDs), and a select/subsel config space (name, ids,
  supported events, absolute axis ranges). Device id and queue order still
  to be confirmed in spec section 5.8, and QEMU's device names in its docs
  (the page found was a 404).
- **USB (UTM):** `qemu-xhci` plus `usb-kbd`/`usb-tablet`; an absolute
  tablet avoids grabbing the host pointer. HID 1.11 boot protocol for
  keyboards and mice, report descriptors for tablets. A lone tablet with no
  keyboard has been reported to lose the keyboard on ARM64 guests.
- **Keyboard layouts:** CLDR 49's keyboard spec (UTS #35 part 7,
  2026-10-21) has layers, modifiers and dead-key transforms; we use the
  spec and check the Unicode terms before shipping layout data.
- **Pointer feel:** a public description of an adaptive acceleration model
  (deceleration floor 0.3, acceleration cap 3.5, speed from recent deltas;
  documentation only, no code read) is a starting point; ours is tuned by
  hand.
- **Text input methods:** pre-edit text with a cursor, commit, surrounding
  text, the cursor rectangle (for the candidate window) and the field's
  purpose (password, number, URL).

### External: window servers ([EXTERNAL-compositor.md](EXTERNAL-compositor.md))
- Client-buffer designs: surface state is double-buffered and applied
  atomically on `commit`; damage accumulates until commit; a frame callback
  says "draw the next frame now"; a release event says "you may reuse this
  buffer"; presentation feedback reports when a frame reached the screen,
  or that it was discarded; resizes go through configure → ack → commit so
  content and frame change together.
- One protocol's wire format: object id, then size and opcode in one word,
  32-bit aligned untagged arguments; file descriptors travel beside the
  bytes, not in them; client and server ids in separate ranges.
- Server-side drawing (the client sends drawing commands) saves a buffer
  per window and remotes well, but every toolkit must speak the server's
  drawing model, which our AppKit and GDI layers can't afford.
- Repaint scheduling: start compositing late, a "repaint window" before
  the deadline (one compositor's example value is 7 ms at 60 Hz), sized
  from measured composite time.
- Damage must be widened by any effect's sampling footprint (blur radius);
  one compositor shipped a bug where it wasn't.
- Accessibility: a push model (the app sends a tree of nodes with stable
  ids; an adapter answers the screen reader and forwards actions back)
  keeps the compositor out of the hot path.
- No published RAM measurements of small compositors were found.

### External: rendering the material ([EXTERNAL-material-rendering.md](EXTERNAL-material-rendering.md))
- **Dual filtering** (Bjørge, SIGGRAPH 2015): downsample passes of 5
  fetches and upsample passes of 8; four of each give a very wide blur for
  about 12 fetches per source pixel; reported fastest on a mobile GPU in
  that talk (7% of the bandwidth of a linear-sampled Gaussian), with Kawase
  slightly ahead on quality. A GPU result: CPU costs must be measured.
- **Kawase:** 5 passes at offsets 0,1,2,2,3 approximate a 35x35 Gaussian.
- **CPU:** running-sum (box/extended box) Gaussians cost a constant number
  of adds per pixel at any radius; one NEON library reports a radius-77 box
  blur of a 12-megapixel image in 3.71 ms (about 0.31 ms per megapixel,
  multithreaded, hardware not stated). Blurring at 1/4 or 1/8 resolution
  divides the area by 16 or 64.
- **Optics:** rounded-rectangle signed distance functions (Quilez), Snell's
  law, Schlick's Fresnel approximation (r0 ≈ 0.043 for an index of 1.52).
  C2O's lens (section 1.2) is built from these.
- **Banding:** blurred backdrops band in 8 bits; triangular-distribution
  dither or interleaved gradient noise (ALU only) hides it.
- **Corners:** a continuous-curvature corner can be a superellipse or an arc
  joined to the edges by Euler-spiral segments (curvature rising linearly),
  so curvature has no jump where the edge meets the corner.

### External: motion and budgets ([EXTERNAL-motion-budgets.md](EXTERNAL-motion-budgets.md))
- Springs as a damped oscillator have exact closed forms (under-,
  critically and over-damped), so they don't depend on frame rate; with
  mass 1, a spring is set by its period T (stiffness = (2π/T)²) and damping
  ratio ζ (damping = 2ζω). Gesture velocity carries into the spring;
  retargeting in flight keeps velocity. One platform's documentation stops
  animations at a one-pixel (translation) or 1/256 (opacity) change.
- Rubber-banding: a rational resistance curve b = (1 − 1/(x·c/d + 1))·d
  has a ceiling of one view size; one open toolkit uses c = 0.55. Flings
  decay exponentially; the rest point x + v/k is known at release, so the
  target can snap.
- Frame budgets: 16.67 ms at 60 Hz, 8.33 ms at 120 Hz. M3 memory bandwidth
  102.4 GB/s (Wikipedia's table); one full-screen RGBA blend at 1080p moves
  about 25 MB, about 1.5% of that at 60 Hz.
- Buffer sizes (computed): 1920x1080x4 = 7.9 MiB; 2560x1600 = 15.6 MiB;
  3024x1964 (a 14-inch laptop panel) = 22.7 MiB; 3840x2160 = 31.6 MiB.

### External: type, icons, accessibility ([EXTERNAL-type-icons-a11y.md](EXTERNAL-type-icons-a11y.md))
- Open UI families (SIL OFL 1.1, from each family's metadata and licence
  file): **Inter** (wght 100-900 and an **opsz 14-32** axis; Latin,
  Cyrillic, Greek, Vietnamese; its README declares the Reserved Font Name
  "Inter", so a subset or modified build must be renamed);
  **Geist / Geist Mono** (no reserved name; wght only; Latin, Cyrillic,
  Vietnamese, no Greek); **IBM Plex** (reserved name "Plex"); **JetBrains
  Mono** (no reserved name; wght 100-800; Latin, Cyrillic, Greek,
  Vietnamese); Manrope (no reserved name; Greek and Cyrillic); Figtree and
  Instrument Sans (Latin only). Noto Color Emoji and Noto Sans CJK are OFL
  1.1. Tabular figures and box-drawing coverage weren't checked yet.
- Unicode 18.0 (2026-09-16) is current; a text stack needs UAX #9 (bidi),
  #14 (line breaking), #29 (segmentation) and UTS #51 (emoji).
- FreeType is FTL or GPLv2 (FTL is the usable one); HarfBuzz's licence must
  be re-read before any use.
- Icon sets for reference only (which symbols an OS needs): Tabler (MIT,
  24 grid, 2 px stroke), Lucide (ISC, part MIT), Phosphor (MIT); variable
  icon fonts exist with optical-size, weight and fill axes.
- WCAG 2.2: text 4.5:1 (large 3:1), non-text 3:1, targets at least 24x24.
  WCAG 3 is a working draft and APCA isn't normative, so WCAG 2.2 is the
  gate.

### Clean-room trail
The research read specs, docs, papers and articles. Exceptions, flagged in
the notes: QEMU's `hw/display/ramfb.c` and Linux UAPI headers
(`virtio_gpu.h`, `virtio_input.h`, `input-event-codes.h`) were read for
interface constants, and a Fuchsia driver header was cited.
[docs/CLEANROOM.md](../../docs/CLEANROOM.md) prefers specs, so G1-G3 start
by re-deriving every constant from the OASIS virtio spec and QEMU's
documentation (decision 15: no exception is needed or asked for). No code
is taken from any
of them, from any compositor, or from any toolkit.

## Sources
The six `EXTERNAL-*.md` notes in this folder carry every URL with its
date. The main ones: OASIS virtio 1.2 (CS01, 2022-07-01) and 1.3 (CSD01);
QEMU 11.1 docs (`virt`, USB, fw_cfg); Mesa's virgl and Venus pages; Asahi
Linux's public docs and blog; the Wayland protocol docs and the
`presentation-time`, `xdg-shell`, `viewporter`, `linux-dmabuf` and
`text-input-v3` protocol pages; EGL_EXT_buffer_age; a 2015
repaint-scheduling write-up; AccessKit's "how it works" page; Bjørge,
"Bandwidth-Efficient Rendering" (SIGGRAPH 2015); Intel's 2014 blur
article; Elboher and Werman (2011); Quilez's 2D distance functions; Schlick
(1994); Wronski (2016) on dithering; Ryan Juckett on damped springs; the
Android fling and spring guides; Kivy's damped-scroll docs; WCAG 2.2;
CLDR 49 / UTS #35; HID 1.11 and HID Usage Tables 1.7; Unicode 18.0; each
font family's licence and metadata files.

## Recommendation

### 1. The design language
C2O's desktop has its own design language, **Twinlight** (named by Lao
2026-12-01, after the Twin hex mark). In short: **a black canvas, content in front, and a thin layer of
refractive glass for the things you operate.**

#### 1.1 Principles
1. **Content is opaque; controls are glass.** Apps draw their content
   opaque. Bars, sidebars, menus, popovers, the launcher, notices and
   floating controls are made of the material and sit above content,
   bending and softening it. At most two glass layers overlap.
2. **One light.** A single soft light from above sets every highlight and
   shadow, so the desktop reads as one space.
3. **Crafted, not decorated.** No decorative gradients, glows, coloured
   shadows, emoji or pill-shaped buttons. Shape comes from geometry
   (continuous corners, concentric radii), light from one hairline rim and
   one shadow, colour from a near-monochrome palette with one accent.
4. **Motion is physical.** Everything moves on springs, keeps the velocity
   the hand gave it, and can be interrupted at any frame.
5. **Every effect has a plain fallback** with the same shapes and layout
   (reduce transparency, reduce motion, more contrast, a slow machine).

#### 1.2 The material
The material is a **compositor service**: a client marks a region of its
own surface (a rounded rectangle and a variant) and the window server
renders the glass there from what lies beneath. Clients never read the
result, and nothing about the backdrop flows back to them (section 2.3).

Steps of one glass region, back to front:
| Step | What it does | Starting value (tuned by eye in G10) |
|---|---|---|
| Backdrop | the layers below the region, recomposed into a scratch buffer (never read back from the finished frame) | — |
| Blur | dual-filter pyramid from a 1/4-resolution base, 16-bit linear light; levels per variant (table below) | `standard`: 3 levels |
| Lift | saturation × 1.4, then a curve that pulls mid-tones towards the base | — |
| Tint | base colour (dark `#0B0D10` with light foreground, or light `#F5F7FA` with dark foreground) at an adaptive opacity | 40-75 %, set by the contrast floor |
| Lens | in an edge band (width ≈ 0.5 × corner radius) a height profile (an arc over the band) gives a surface normal; the view ray refracted through it (Snell, index 1.5) offsets where the backdrop is sampled: up to 6 logical px at the rim, R and B offset 1 px apart | `lens` strong, `standard` light, `thin` off |
| Rim | a 1-device-pixel highlight along the edge, brightest where the edge faces the light (Fresnel-weighted), a fainter line on the far side | white 22 % → 6 % |
| Grain | triangular dither of ±1 code value when converting back to 8 bits | always |
| Shadow | one soft drop shadow, never coloured | y +8, blur 24, black 30 % (windows) |

Variants and their reach (device px at scale 1; the reach is the single
constant used to widen damage, section 2.3):
| Variant | Used for | Pyramid levels | Blur reach | Lens | Reach total |
|---|---|---|---|---|---|
| `thin` | menus, tooltips, the top bar | 2 | ≈ 48 | off | 50 |
| `standard` | sidebars, the launcher bar, notices, popovers | 3 | ≈ 112 | ≤ 2 | 116 |
| `lens` | small floating controls, the window-controls cluster | 2 | ≈ 48 | ≤ 6 | 56 |
The blur reaches are estimates (each level roughly doubles the footprint);
G10 measures the true footprint and fixes these numbers.

**Contrast floor.** For each region the server tracks, per 64-px tile, the
mean, minimum and maximum luminance of the backdrop through every pyramid
level, and raises the tint opacity until the region's foreground tokens
(declared by the client: `text`, `text-2`, `accent-fg`) meet **4.5:1
against the worst tile** (7:1 for body text on `thin`, our own stricter
choice). The tint rises at once; the foreground flips light↔dark only after
the backdrop has stayed on the other side for 250 ms, and until then the
tint covers the gap. The floor always wins over the hysteresis.

**Foreground on glass is coloured by the server.** Text and symbols that
sit on glass are submitted as 8-bit coverage masks with a token, and the
compositor colours them from the floor's decision. So the client learns
nothing about the pixels under its glass, and the backdrop can't leak
through the light/dark choice.

**Fallback levels** (forced by a setting, or picked per frame when the
budget is blown):
| Level | Look | When |
|---|---|---|
| 0 Solid | the variant's tint at 100 %, hairline rim, shadow | reduce transparency; increase contrast; budget blown |
| 1 Frosted | blur + tint + rim, no lens | large regions on the CPU renderer |
| 2 Lensed | level 1 + the lens at 1/2 resolution | small regions (controls, bars) on the CPU renderer |
| 3 Full | lens at full resolution, dispersion, a rim that follows the pointer's light | GPU renderer |

#### 1.3 Geometry
- 4 px base unit; spacing scale 4, 8, 12, 16, 24, 32, 48.
- Radii: 6 (small controls), 10 (controls, fields), 14 (menus, popovers),
  18 (windows), 26 (overlays). Nested shapes are **concentric**: inner
  radius = outer radius − inset (never below 4).
- Corners are **continuous-curvature**: an arc joined to the edges by
  Euler-spiral ramps (C2O's own blend, chosen by eye in G6), rasterised with
  analytic coverage; plain arcs below 6 px.
- No capsules except truly round controls (a switch knob, an avatar).
- The Twin hex appears as a mark, not as ornament: the system menu in the
  top bar, the boot and login screens, and the app-icon tile, a soft
  hexagon (decision 8).

#### 1.4 Type
- UI family: **Inter** (OFL; opsz axis for small and display sizes; Latin,
  Cyrillic, Greek, Vietnamese; shipped **unmodified** under its own name;
  a subset, if ever needed for size, ships renamed). Monospace:
  **JetBrains Mono** (OFL, no reserved name; same scripts). Decision 3.
- Scale (logical px, size/line height): caption 11/14, footnote 12/16,
  **body 13/18 (the UI default)**, callout 14/20, headline 15/20 semibold,
  title-3 17/22, title-2 20/26, title-1 24/30, display 32/38. Mono 13/18.
- Weights 400, 500, 600, 700 only; tabular figures for numbers that change
  (clock, sizes, progress), once `tnum` support is confirmed (G7).
- Text on glass is never lighter than weight 400.

#### 1.5 Colour
Dark is the default (fully black base); light is a full theme. Ratios
computed with the WCAG 2.x formula:
| Token | Dark | Light | Notes |
|---|---|---|---|
| `canvas` | `#000000` | `#F5F7FA` | behind everything |
| `surface-1/2/3` | `#0B0D10` / `#14171B` / `#1C2026` | `#FFFFFF` / `#EEF1F5` / `#E4E8EE` | opaque content; told apart by `outline`, not by fill |
| `text` | `#F2F4F7` (14.8:1 on `#1C2026`) | `#0B0D10` (15.8:1 on `#E4E8EE`) | |
| `text-2` (steel) | `#A8B9CC` (8.2:1 on `#1C2026`) | `#3A4757` (7.7:1 on `#E4E8EE`) | secondary text, icons |
| `text-3` | `#7C8A99` (4.6:1 on `#1C2026`) | `#56667A` (4.8:1 on `#E4E8EE`) | hints and captions; passes 4.5:1 on every surface |
| `outline` | `#7C8A99` (≥ 4.6:1 on every surface) | `#56667A` | field and control boundaries (non-text 3:1) |
| `accent` | `#00599C` fill, white label (7.2:1) | same | buttons, selection; on dark surfaces the fill gets a 1 px `accent-fg` rim (4.5:1 on `#1C2026`) because the fill alone is only 2.3-2.9:1 |
| `accent-fg` | `#418AD1` (5.4:1 on `#0B0D10`, 4.5:1 on `#1C2026`) | `#00599C` (5.9:1 on `#E4E8EE`) | links, focus rings, accent text |
| `hairline` | white 10 % | black 10 % | decorative separators only, never the only boundary of a control |
- `#00599C` is only 2.9:1 on black: never text or a focus ring on the dark
  theme; `accent-fg` is the same hue lifted in OKLCH (L 0.457 → 0.62).
- Only disabled controls are exempt from the ratios.
- Palettes are built in OKLCH (even lightness steps across hues). Client
  buffers are 8-bit sRGB; **all compositing, blur and scaling inside the
  server run in 16-bit linear light** (8-bit linear crushes near-black,
  where the dark theme lives), converted back with dither.
- State colours (error, warning, success) come later, built the same way,
  and never carry meaning alone (an icon or text goes with them).
- A G11 test checks every token pair actually used, in both themes.

#### 1.6 Motion
- Every animation is a spring set by **period** and **damping ratio**,
  evaluated in closed form at presentation time (exact at 60 or 120 Hz):
  | Name | Period | Ratio | Used for |
  |---|---|---|---|
  | `snappy` | 0.25 s | 1.0 | toggles, presses, focus |
  | `standard` | 0.40 s | 0.9 | menus, popovers, window open/close |
  | `gentle` | 0.55 s | 0.85 | the window overview, launcher reveals |
  | `bouncy` | 0.45 s | 0.7 | only where something lands after a throw |
- Gestures hand their velocity to the spring; a new target mid-flight keeps
  the current velocity; flings project their rest point at release and
  snap to the nearest target; edges resist with the rational curve
  (c = 0.55 to start).
- Animations run **in the compositor** on layer properties (position,
  scale, opacity, corner radius, material strength), so a busy app never
  stalls motion.
- **Cheap paths:** on the CPU renderer, scaled window animations draw a
  half-resolution snapshot of the window; if a frame still won't fit, the
  animation drops to translate and opacity only.
- **Reduce motion:** springs become 150 ms cross-fades; no zooms, parallax
  or rubber-banding.

#### 1.7 Accessibility
- Settings: a **glass strength** slider (from clear to solid: it scales the
  tint and lowers the blur; the contrast floor holds at every position),
  reduce transparency (level 0), reduce motion, increase contrast (level 0,
  2-px rims, `text-3` raised to `text-2`), bigger text (the scale × 1.15 or
  × 1.3), pointer size, sticky keys, key repeat delay and rate, full
  keyboard navigation (every control reachable with Tab and arrows; the
  focus ring is 2 px `accent-fg` outside the shape, concentric).
- Gates checked by tests: WCAG 2.2 text 4.5:1 and non-text 3:1 for every
  token pair in use; targets at least 24x24 logical px (controls are 28
  tall by default); the contrast floor on glass.
- Each window pushes an accessibility tree (role, name, value, state,
  bounds, actions; stable ids). The server hands trees only to a
  **privileged assistive-technology client** started by the system (the
  same trust as screen capture), never to ordinary apps (speech: decision 12).

#### 1.8 Icons, cursors, sounds, wallpapers
- **Own icon set** ("C2O Icons"), drawn in Atelier on a 24-unit keyline
  grid with optical-size masters at 16, 20 and 24 (strokes 1.25, 1.5,
  1.75 units), outline at rest and filled when selected, rounded joins.
  Stored in our own small vector format (a spec and a host converter from
  SVG are part of G11), rasterised on demand and cached. First batch about
  120 symbols. Open sets are a checklist of needed symbols, never traced.
- **App icons:** each app's mark on C2O's own tile, a **soft hexagon**
  (rounded corners, flat top and bottom) derived from the Twin hex, with one
  light (decision 8).
- **Cursors:** own set (arrow, text, hand, resize ×4, move, busy, not
  allowed, crosshair) at 24/32/48 with hotspots, white with a steel outline
  on dark and the inverse on light.
- **Sounds:** a small own set (start-up, notice, error) made for C2O;
  off by default except the error tick.
- **Wallpapers:** own: dark abstract studies in steel and blue, made for
  C2O with Lao. Until the phase 7 decoders exist, wallpapers are stored in
  our own simple format (a host tool converts PNG into our own simple
  run-length format) so G9 and the lock screen don't wait on them.

### 2. Rendering stack

#### 2.1 Shape
```
 app ──(c2o-ui → c2o-gfx → c2o-win)───────────────┐
 app (our AppKit, M9) ──(c2o-gfx + c2o-win)────────┤  channel: messages + handles
 app (our user32/gdi32, W8) ──(c2o-gfx + c2o-win)──┤  shared memory: pixel buffers
 Linux app (phase 6) ── Wayland bridge ── c2o-win ─┘
                         │
                 window server (user space, one process)
          scene tree · damage · material · input routing · animations
                         │ display + input handles (from init)
                 kernel: display + input drivers (C++), shm, channels
                         │
         ramfb → virtio-gpu 2D → (later) virtio-gpu 3D / M-series GPU
```
- **Client buffers, not server-side drawing.** Each app renders its own
  pixels (CPU now, GPU later) into shared-memory buffers and commits them
  with damage. AppKit, GDI and a Wayland bridge each keep their own drawing
  model, a slow app can't slow the server, and damage maps onto
  `TRANSFER_TO_HOST_2D` rectangles.
- **The server owns the screen and input.** Init starts it first and hands
  it the display and input handles; the kernel then refuses every other
  open of those devices while the server holds them (no first-come race, no
  keylogger). Until users exist (G13), this is the whole permission model.
- **The shell is a separate privileged client** (top bar, launcher bar,
  overview, notices, quick settings, search, lock screen), spawned by the
  server itself, which knows it by that private channel, not by name. If
  the shell crashes, windows survive and it restarts.
- **If the server crashes,** the kernel takes the display back (the text
  console reappears), init restarts the server, and apps see their channel
  close: the toolkit can reconnect and re-create its windows or exit.
- **The kernel console and panics share the scanout** through one kernel
  display API: the console draws until the server acquires the device; a
  panic may take the scanout back without taking any lock (the panic-QR
  work wants the same hook).

#### 2.2 The protocol (`c2o-win`)
Our own message set over a kernel channel (section 3), versioned and with
size-prefixed structs from the first message, shaped so the three foreign
layers translate thinly. One connection per process (the server sees one
client); `c2o-win` routes each window's events to the thread that created
it.

**Core**
- **Objects with ids** (connection, output, surface, buffer, region, popup,
  frame callback, data offer); id 0 is never valid; server-made ids in
  their own range.
- **Outputs:** geometry, scale, refresh, work area (minus the shell's
  bars), hot-plug and scale-change events.
- **Surfaces** with double-buffered state applied on `commit`: buffer,
  buffer damage, opaque region, input region, **material regions** (rounded
  rect + variant + declared foreground tokens), **glass foreground masks**
  (A8 coverage + token), scale and a **viewport** (crop + destination size)
  from the start, and a sub-surface list (a toolbar layer can float over
  the app's own scrolling content with glass between them). Material
  regions live only inside the client's own surfaces.
- **Buffers** in shared-memory pools: `XRGB8888`, premultiplied `ARGB8888`
  and `A8`; every buffer's offset, stride and size checked against its pool
  (no overflow); a `release` event per buffer; two in flight per surface
  unless the app asks for a third.
- **Pacing:** `frame` callbacks (draw now) and presentation feedback (time,
  refresh, or discarded). Under virtio-gpu the time is "handed to the
  host", and the feedback says so.

**Windows**
- Title, app id, min/max size, parent/owner (dialogs and owned tool
  windows stay above their owner), **sheets** attached to a parent, modal
  flag, levels (normal, floating panel, popup/menu; overlay and lock levels
  belong to the shell only), skip-switcher, per-window opacity and
  click-through.
- **States:** normal, minimised, filled (maximised), full screen, with
  requests and events; **configure → ack → commit** for every size change.
- **Absolute positions** for an app's own windows: Win32 and AppKit
  programs read and set them. Rules against abuse: no focus stealing (a new
  window takes focus only after recent input to that app), positions kept
  on an output, popups clamped below shell levels, nothing over the shell's
  reserved areas, and no client window may take the lock screen's level.
- **Frames drawn by the server** (decision 6): material, shadow,
  corner mask, title and window controls. An app may extend its content
  under the title area and declare **drag regions** and **control regions**;
  apps whose caption is irregular instead call **`begin_move`** or
  **`begin_resize(edge)`** on a button press (the Win32
  `WM_NCLBUTTONDOWN` path and AppKit's window drag), so no synchronous
  hit-test is needed.
- **Liveness:** the server pings; a window that doesn't answer for 5 s gets
  a dimmed frame and a "force quit" offer (needs kill-from-outside, K9).

**Input**
- Pointer enter/leave/motion/button/scroll (high-resolution steps, a
  "finger lifted" mark for momentum), keyboard keys with modifiers and the
  layout's text, focus in/out. **Key repeat, layouts, dead keys and LEDs
  live in the server** (settings in section 1.7).
- **Pointer grab** while a button is down (Win32 `SetCapture`, AppKit
  drags); popup grabs that close on an outside click; **pointer lock** and
  relative motion (games) on request while focused; **warp** only inside
  the app's own focused window.
- **Cursors:** named shapes and **custom images** with a hotspot, show and
  hide; the hardware cursor queue for up to its size limit (to be read in
  spec 5.7), a composited cursor above it.
- **Global state page:** a read-only shared page per client with the
  pointer position (only while over that client's windows), modifier and
  button state (only while focused) and the focused window id, so
  `GetCursorPos`, `GetKeyState`, `NSEvent.mouseLocation` and friends are
  plain reads, not round trips.
- **Text input:** pre-edit, commit, surrounding text, cursor rectangle,
  purpose. Input-method engines run in a **privileged input-method client**
  that sees keys first while a text field is focused and places its
  candidate popup at the cursor rectangle.

**Data and the shell**
- **Menus exported to the top bar:** an app may publish its menu model;
  the shell draws it and sends back the chosen item. Native apps and our
  AppKit always export; Windows programs keep their in-window menus
  (decision 7).
- **Clipboard and drag-and-drop:** typed offers (type list, bytes on
  request through a channel, which fits Win32 delayed rendering), owned by
  the server; reads allowed only to the focused app or right after input.
- **Other apps' windows:** enumeration and their geometry are refused by
  default (Win32 `EnumWindows`/`FindWindow` see only the caller's own
  windows) unless a capability is granted.
- **Screen capture** only through a consent prompt run by the shell.
- **Limits per client:** surfaces, shm bytes, material regions, damage
  rectangles and pending callbacks are capped; over the cap the client gets
  an error, then is disconnected.

Before G9 starts, this protocol is reviewed with the M9 and W8 owners
against their fixture apps (windows, sheets, floating panels, Win32
dialogs and owned windows, caption dragging, capture, IME).

#### 2.3 Compositing, damage and the material
- A **scene tree** in the server: per output, layers (wallpaper, windows,
  shell, overlays, cursor), each with a transform, opacity, clip
  (continuous-corner mask) and a source (a client buffer or a server
  drawing). Animations change layer properties, not pixels.
- **Damage:** per-surface damage from commits, plus layer changes (a move
  damages the old and new bounds, shadow included), kept as a list of up to
  16 rectangles (merge the pair that grows least when full; never one
  bounding box). Damage under a glass region is widened by the variant's
  **reach** (blur reach + lens offset + 2 px, section 1.2), and the whole
  glass region is redrawn.
- **Glass never reads the finished frame.** For each damaged glass region
  the server recomposes the layers *below* it (region + reach) into a
  scratch backdrop, blurs and lenses from that, then draws the glass onto
  the frame. That is what makes one guest frame safe.
- **Caches:** the wallpaper's pyramid is built once per wallpaper and size;
  a glass region's pyramid stays valid while nothing below it changes; any
  damage below it (a window moving, content scrolling) invalidates exactly
  the tiles within reach.
- **The render loop** per output: wake at *deadline − repaint window*, take
  the latest commits, compose only damaged rectangles (back to front,
  skipping what an opaque surface hides), render glass, then send all
  transfers and the flush **as one batch with one queue notification**,
  then send frame callbacks. The repaint window starts at 7 ms for 60 Hz
  and adapts to measured composite time (p95 + 1 ms).
- **One guest frame under virtio-gpu 2D:** the host keeps the displayed
  copy, so the server composes into one guest frame and transfers only
  damaged rectangles.
- **Cursor:** on the cursor queue when the image fits, so pointer motion
  never recomposes; larger or animated cursors are composited.
- **Later:** a full-screen opaque app shown straight from its own buffer
  (with GPU planes).

#### 2.4 CPU first, GPU later
- **CPU renderer (G6, G10):** NEON, 64x64 tiles spread over worker
  threads once K9 exists; client data 8-bit premultiplied sRGB, server
  maths 16-bit linear. Dual-filter pyramid; lens at 1/2 resolution on
  small regions only (level 2); level 1 elsewhere. A small own,
  deterministic maths library (`pow`, `exp`, `sin` on fixed tables) is
  part of G6, so results are identical on every run and machine.
- **GPU renderer (G16, later):** the same scene tree through a GPU backend.
  On QEMU that means virtio-gpu 3D only once a Mac-host path is real
  upstream (today it isn't) and a guest Vulkan-subset driver of our own (a
  very large project). On M-series hardware (phase 9) a GPU driver is far
  off and needs its own clean-room decision. The CPU renderer must
  therefore carry the whole desktop for a long time, which is why the
  material has CPU fallback levels.
- `c2o-gfx` keeps one API for both renderers, so apps don't change when a
  GPU arrives.

#### 2.5 Frame budget
**Unmeasured targets.** G6 and G10's first deliverable is a single-thread
table on the M3 under HVF (megapixels per second for composite, scale,
blur levels, lens and colour conversion); these targets are then
confirmed or cut. At 60 Hz (16.67 ms), one core:
| Server work | Target |
|---|---|
| Input to scene update | ≤ 0.5 ms |
| Compose damaged rects, incl. the backdrop recompose under glass | ≤ 2.0 ms |
| Glass: blur + lens of damaged regions | ≤ 1.5 ms |
| Transfers + flush, one batch (a guess until G2 measures it) | ≤ 1.0 ms |
| **Work (p95)** | **≤ 5 ms**, plus ≥ 1 ms slack in the repaint window |
- Worst case (a full-screen overlay opening over a moving backdrop):
  ≤ 12 ms at level 1 from a 1/8 base; otherwise one level lower.
- 120 Hz (8.33 ms): work ≤ 3 ms p95 with tiles over 2-4 cores; over budget,
  the material drops one level for that frame rather than missing it.
- On QEMU and UTM the host's UI refreshes on its own timer, so what the
  user sees may run below the guest's rate whatever the guest does. The
  budget is **work time measured inside the guest**, not visible frames.
- Apps get the rest; the toolkit's target is a typical damaged frame in
  ≤ 4 ms.
- **The scheduler must let the server in:** with 20 ms round-robin slices
  a busy app can delay the compositor past a whole frame. The plan needs a
  kernel item (section 3): a higher priority class (or wake-up preemption)
  for the server's render and input threads, and timers finer than the
  100 Hz tick.

#### 2.6 RAM inside the 200 MB base
Buffer rows are computed; every other row is an **estimate** until G9
measures it (no published figures for small compositors were found).
Reference scenario: one 1920x1080 output at scale 1, dark theme, three
apps open.
| Part | MiB | Basis |
|---|---|---|
| Kernel, drivers, page tables, heaps | 24 | estimate |
| Programs and libraries in RAM (initfs/ramfs until a disk) | 30 | estimate |
| Window server: one guest frame | 7.9 | computed |
| Window server: 16-bit pyramids, glass scratch backdrops | 6 | estimate (1/4-res u16 pyramid ≈ 1.3 MiB plus ping-pong and scratch) |
| Window server: wallpaper at screen size + its pyramid | 8.5 | computed |
| Window server: scene, protocol, glyph cache | 4 | estimate |
| Shell (top bar, launcher bar, overlays) | 10 | estimate |
| Fonts mapped once, read-only | 2 | estimate (file sizes not yet read) |
| Icons and cursors (vector + cached rasters) | 3 | estimate |
| Three apps: two buffers each at 1280x800 (7.8) + heap (8) | 47 | buffers computed, heap estimated |
| **Total** | **≈ 142** | |
- **At scale 2** (a 2560x1600 panel, 1280x800 logical, which is what a
  laptop's built-in display gives UTM or QEMU): the guest frame and
  wallpaper double, each app buffer is 15.6 MiB, and the same desktop comes
  to ≈ 236 MiB. **The 200 MB target therefore holds only at outputs up to
  1920x1080, unless** idle windows give up their second buffer (the server
  composites from the one it holds: no third copy), the wallpaper is kept at
  half resolution (it is blurred under glass anyway), and the toolkit uses
  `A8`/16-bit formats where it can. With those, the scale-2 scenario is
  estimated at ≈ 190 MiB. **Both scenarios are budgets from G9 on**, each
  under 200 MB (decision 5).
- Foreign apps hold more than the heap row: GDI DIB sections and AppKit
  backing stores add their own copies; their tracks report them.
- Every milestone from G9 on reports resident memory per process for both
  scenarios; a boot case fails when the total grows past its budget.

### 3. Drivers and kernel needs
| Need | For | Kernel milestone | Start |
|---|---|---|---|
| fw_cfg DMA + **ramfb** driver (C++, new files); **a boot-time contiguous carve-out** for its frame (the buddy allocator stops at 4 MiB) | first pixels | small: a reserved region at boot | **now** |
| **virtio-mmio core** (transport, split virtqueues, feature negotiation; check QEMU's modern vs legacy mmio default first) | gpu, input, the disk lane | none; shared with the "persistent disk" lane | **now** (one owner) |
| **virtio-gpu 2D** driver | resources, scanout, transfer/flush, cursor queue, display events | none | **now** |
| **virtio-input** driver (keyboard, mouse, tablet) | input | none | **now** |
| **One kernel display API** (acquire/release the scanout; lock-free panic takeover) + a text console on it | boot messages, panics and the panic QR on screen | none | now, after ramfb |
| `/dev/display0`, `/dev/input/N` with **exclusive open** + a **device-control call** (`devctl(fd, op, arg)`, typed ops). User space **never passes physical addresses**: scanout and backing memory are kernel-owned shm objects; every op checks ownership, size, alignment and rectangles; devctl is fuzzed on the host | the server drives the hardware safely | with K11a | after K8 part b |
| **K11a: shared-memory objects**: create, size (sealable), map shared in several processes, pass by handle, map from a devctl | client buffers, the scanout | **new**, right after K8 part b | after K8 part b |
| **K11b: channels**: messages + handle passing, peer-closed signal, **wait on many** (channels, devices, timers, futexes) | the protocol; also a base for Mach ports (M5) and NT LPC | **new**, after K9 | after K9 |
| Threads + **futex** | render thread, tiles, toolkit | K9 (KP2-KP3) | — |
| **Kill from outside** (by handle) | hung apps, force quit | K9 (K-d) | — |
| **ns clock + deadline timers** finer than the 100 Hz tick, as waitable handles | frame pacing, springs | K10 | — |
| **A priority class or wake-up preemption** for the server's threads | the frame budget | **new** small scheduler item | before G9 |
| **PCIe**: ECAM from the DTB, `ranges` (on the `harden` branch), `interrupt-map` (new), 64-bit windows through `ioremap`, **INTx first** (MSI-X needs an ITS or GICv2m) + **virtio-pci** | `virtio-gpu-pci`, UTM | new drivers lane; asks `harden` for `fdt.c` | now (INTx) |
| **xHCI + HID** (keyboard, mouse, tablet) | UTM's default input | new drivers lane | after PCIe |
| **Pseudo-terminals** | the Terminal app | K10/K11 | before G12a |
| Users, sessions, permissions | login screen, per-user devices | later kernel lane | before G13 |
| Boot framebuffer handover from firmware | M-series bare metal | phase 9 | later |

- Device interrupts all go to CPU 0 today; fine for one display and a few
  input devices.
- Every MMIO access uses plain LDR/STR (HVF), and virtqueues use the
  barriers the spec asks for.
- G1-G3 use `virt`'s mmio devices and ramfb; **UTM attaches PCI devices, so
  only G-utm makes the desktop run in UTM.**
- K11 is proposed to the coordinator now, with the parts the Mac and
  Windows plans already assume (Mach ports and NT objects can sit on
  channels and wait-many).

### 4. Toolkit
Four libraries, each usable alone, all C with C++ wrappers:
| Library | What | Used by |
|---|---|---|
| `c2o-gfx` | 2D drawing: paths (lines, Béziers, arcs, continuous-corner rects), fills (solid, image, linear and radial gradients for content that has them), strokes, clips, transforms, images, blend modes, text runs from `c2o-text`, the deterministic maths library; CPU (NEON) renderer, later GPU | everything; our CoreGraphics-like layer (M9) and GDI (W8) are written on it |
| `c2o-text` | OpenType parsing (glyf, CFF/CFF2, variations; COLRv1 later), our own coverage rasteriser, shaping (Latin, Cyrillic, Greek in the base; complex scripts in a pack), UAX #14 line breaking, UAX #9 bidi, UAX #29 segmentation, a glyph cache | `c2o-gfx`, editors, the terminal |
| `c2o-win` | the protocol: connection, outputs, surfaces, buffers, events, menu export, clipboard, the global state page, accessibility tree; an event loop over channels, timers and fds; per-thread routing of window events | every GUI process |
| `c2o-ui` | the native toolkit: retained view tree, layout (stacks, grids, flexible rows and columns), controls, text fields with input methods, scroll views with momentum, lists, menus, popovers, sheets, the design tokens (colour, type, radii, springs), scale 1 and 2 from the first version, the accessibility tree | native apps, the shell |

- **API style:** opaque handles (`c2o_view *`), plain structs passed by
  pointer with a leading size field (to grow without breaking binaries),
  error codes, callbacks with a `void *user`; one process-wide connection;
  each window belongs to the thread that created it (AppKit's main thread
  and Win32's per-thread windows both fit). C++ wrappers are header-only
  RAII; ObjC needs nothing extra.
- **Foreign apps wear C2O's look.** Our AppKit and comctl32 draw their
  controls through a shared **theme painter** in `c2o-ui` (button, check
  box, slider, text field, scroll bar, menu, tab, progress). Their metrics
  stay what the programs expect; only the drawing is ours.
- **How the tracks map:**
  - *AppKit (M9):* `NSWindow` → a surface (bottom-left origin and points
    converted in our AppKit); `NSView` drawing → our CoreGraphics subset on
    `c2o-gfx`; main `NSMenu` → menu export; `NSEvent` ← input events and the
    global state page; `NSScreen` ← outputs; `NSCursor` → custom cursors;
    sheets and `NSPanel` → sheets and floating levels; `NSFont` →
    `c2o-text` with OFL fallbacks.
  - *user32/gdi32 (W8):* top-level `HWND` → surface; child windows stay
    inside user32; GDI and DIB sections → `c2o-gfx` images on shared
    memory; `WM_PAINT` from the update region user32 keeps; message queues
    per thread are user32's own; `SetCapture` → pointer grab; caption
    dragging → `begin_move`; `GetCursorPos`/`GetKeyState` → the global state
    page; monitors and DPI → outputs and scale; hung windows → liveness.
    Fonts: metric-compatible OFL families, as the Windows plan says.
  - *Linux (phase 6):* the Wayland bridge maps surfaces, `xdg_shell` and
    viewports almost one to one (same commit, damage, frame, release and
    configure model).

### 5. The shell
Names decided (decision 2).
| Part | What |
|---|---|
| **Top bar** ("Topline") | thin glass along the top: the system menu (Twin hex mark), the focused app's menus when it exports them, status items (network, sound, battery, input method), the clock, buttons for quick settings and notices |
| **Launcher bar** ("Bay") | glass bar along the bottom: pinned and running apps, a state mark per running app, auto-hide option |
| **Window chrome** | server-drawn: a glass title area that can merge with the app's toolbar, three monochrome window controls (close, minimise, fill) in one `lens` cluster at the **left** end of the title area (decision 9); double-click the title to fill; drag to edges to tile halves and quarters |
| **App switcher** | a key chord shows a glass strip of app tiles; repeat to step, release to switch |
| **Window overview** ("Spread") | one gesture or key shows every window scaled out, grouped by app, with the virtual desktops; type to filter |
| **Search and launcher** ("Reach") | a key opens a glass field: apps, settings, files (once a disk exists), Hub packs, calculations; results by keyboard |
| **Notices** | banners under the top bar that stack and expire; a list from the top bar; per-app off switch; do-not-disturb |
| **Quick settings** | a glass panel from the top bar: network, sound, brightness, light/dark, glass strength, reduce motion, do-not-disturb, screen capture (with consent) |
| **Lock and login screen** | the wallpaper at level 1, the clock, the user's picture and a password field, on a level no app can reach (G13) |
| **Desktops** | several virtual desktops, switched by gesture or keys |

### 6. First native apps
| App | Needs | Milestone |
|---|---|---|
| **Terminal** | ptys, JetBrains Mono (box-drawing coverage to check), scrollback, colours, selection and copy | G12a |
| **Settings** | every shell and accessibility setting above, display (resolution, scale), keyboard layout, the Hub's settings | G12a |
| **Files** | the VFS (+ a disk for anything lasting), icons, list and grid views, previews of text and images | G12b |
| **Text editor** | `c2o-text` editing (bidi, input methods), open/save, find | G12b |
| **Image viewer** | PNG/JPEG decoders (roadmap phase 7's format plugins) | G12c |
| **Hub** | the K7 pack calls with a GUI: browse the signed index, install, remove, updates | G12c (downloads need networking) |

### 7. Milestones
Sizes as in the other plans: S (days), M (a week or two), L (several
weeks), XL (a month or more), XXL (months). "Now" = can start beside K8,
in new files only (plus one-line requests named in the row).
| # | Milestone | Prerequisites | Tests | Size | Start |
|---|---|---|---|---|---|
| **G1** | **First pixels:** fw_cfg DMA + ramfb, a contiguous boot carve-out, the kernel display API; fill, test pattern, the Twin hex drawn at boot. Step one: confirm ramfb on `virt` under HVF and re-derive fw_cfg facts from QEMU docs | none (Makefile line by request) | `screendump` after a guest "frame done" marker, compared to a golden (exact hash) at 3 sizes; EL1/EL2; HVF by hand | S | **now** |
| **G2** | **virtio core + virtio-gpu 2D:** mmio transport (modern/legacy checked), virtqueues; display info, resources, backing, scanout, batched transfer/flush, cursor queue, display-change event; ramfb kept as fallback. Step one: read spec 5.7 in full | none | goldens; damage test (only flushed rects change); hot resize; host fuzz of response parsing | M | **now** |
| **G3** | **virtio-input:** keyboard, mouse, tablet; one kernel event format; LEDs. Step one: spec 5.8 and QEMU's device names | none | QMP `input-send-event` scripts → expected event logs | S-M | **now** |
| **G4** | **On-screen console:** the text console on the display API, the shell typed from the virtio keyboard, panics (and the panic QR) on screen | G1-G3 | screendumps of `ls` and of a forced panic | S | after G1-G3 |
| **K11a** | **Shared-memory objects** (kernel lane) | K8 part b | kernel-style host and boot tests, race stress, every page back | M | after K8 part b |
| **G5** | **Display and input for one user process:** exclusive `/dev/display0` and `/dev/input/N`, devctl with kernel-owned buffers, a `/bin/paint` demo that draws and follows the pointer | K11a, G1-G3 | demo draws a known frame on a scripted pointer path; a second opener is refused; host fuzz of devctl | M | after K11a |
| **G6** | **`c2o-gfx` v1 (CPU):** paths, analytic-coverage fills, strokes, continuous corners, clips, images, 16-bit linear compositing, the deterministic maths library, NEON; **first deliverable: the single-thread speed table** | none: a user-space library tested **on the host** | goldens, 300,000-input fuzz of path data under ASan, speed benchmarks on the M3 | L | **now** |
| **G7** | **`c2o-text` v1:** OpenType parsing, own rasteriser, kerning and basic GSUB/GPOS, line breaking, bidi, glyph cache; Inter + JetBrains Mono, `tnum` and box-drawing coverage checked | none (host first) | goldens per size; Unicode conformance files (line break, bidi); font fuzzing under ASan | L | **now** |
| **K11b** | **Channels, wait-many, deadline timers, server priority** (kernel lane) | K9, K10 | kernel-style tests; a latency test (server thread wakes within 1 ms under a CPU hog) | L | after K9 |
| **G8** | **Protocol review + `c2o-win` v1:** the message set with M9/W8 owners, encoder/decoder with versioned structs | K11b for live tests | host tests: round-trips, 300,000 fuzzed messages, limits | M | spec now, code after K11b |
| **G9** | **Window server v1:** connections, outputs, surfaces, buffers, commit/damage, frame callbacks, z-order, levels, move/resize (configure/ack, `begin_move`), focus, input routing, grabs, cursors, global state page, server frames (opaque, title text), damage list, scale 1 and 2, crash recovery | G2, G3, G5, G6, G7, G8, K11b | scripted clients + screendumps after **every** step; frame-time log; RSS report for both scenarios; misbehaving clients (crash, flood, garbage, hang) never hurt others | XL | after G8 |
| **G10** | **The material:** pyramids (16-bit), lift, contrast floor per tile, server-coloured foreground masks, rim, grain, lens (levels 0-2), reach-based damage, caches, glass strength and reduce transparency. Algorithms start **now on the host** in `c2o-gfx` | G9 for the live part | host: goldens over fixed backdrops; **adversarial** contrast-floor tests (checkerboards, gradients, one hot pixel, fast-alternating backdrops; both themes); "damage-only redraw equals full redraw" property test; a client can't recover a pattern under its glass; live: frame budget, screendumps | L | **host part now** |
| **G11** | **`c2o-ui` v1:** view tree, layout, controls, springs in the compositor, theme painter, focus and keyboard navigation, accessibility tree, input methods, the icon format and converter | G9, G10, G7 | widget goldens in both themes, at scale 1 and 2, with each accessibility setting; token-pair contrast test; keyboard-only walkthroughs; event scripts | XL | after G10 |
| **G12** | **Shell + first apps:** a) top bar, launcher bar, window chrome, switcher, quick settings, Terminal, Settings; b) overview, search, notices, Files, Text; c) image viewer, Hub GUI | G11; ptys (a); a disk (b); phase 7 decoders and networking (c) | screendump scenarios, boot-to-desktop time, RAM for both scenarios within budget | XL (3 parts) | after G11 |
| **G13** | **Login, lock, sessions:** greeter, lock screen on its own level, per-user settings and devices | users and permissions | scripted login/lock/unlock, wrong-password delays, no app above the lock screen | M | later |
| **G14** | **More screens and rates:** fractional scale, several outputs, 120 Hz pacing, hot-plug | G9 | goldens at 1.25/1.5/1.75; budget at 120 Hz | L | after G12a |
| **G15** | **Foreign-app fixtures:** what M9, W8 and the phase 6 bridge still find missing, each with a test program from that track | G11 | the tracks' fixture apps, screendumps | M | with M9/W8 |
| **G16** | **GPU path:** a GPU backend for `c2o-gfx` and the server (level 3); virtio-gpu 3D on QEMU when a Mac-host path is upstream; M-series in phase 9 after its own clean-room decision | phase 8/9 | same goldens with a tolerance; budget at 120 Hz | XXL | later |
| **G-utm** | **PCIe (INTx) + virtio-pci + xHCI/HID** so the desktop runs in UTM's default VM | `ranges` from `harden`, `interrupt-map` (new) | boot cases with `virtio-gpu-pci`, `qemu-xhci`, `usb-kbd`, `usb-tablet`; UTM by hand | L | **now** (drivers lane) |

**Can start now, beside K8:** G1, G2, G3 (new files in
`kernel/drivers/`, plus a Makefile include line by request), G6, G7 and
the host part of G10 (user-space libraries with host tests and their own
`mk/*.mk`), the G8 protocol spec, G-utm (asks `harden` for the `ranges`
work), and the design work in Atelier (icon set, cursors, wallpapers, the
type scale at scale 1 and 2).

**Critical path to "boots to a GUI":** K8 → K11a → G5; K9 + K10 → K11b →
G8 → G9 → G10 → G11 → G12a. G1-G3, G6, G7 and G10's algorithms run in
parallel so they are ready when G9 starts.

**Unverified until step one of its milestone:** ramfb on `virt` (G1),
virtio-gpu device id, queues and the absence of vblank (G2), virtio-input
id, queues and QEMU's device names (G3), all speed and memory estimates
(G6, G9), font `tnum` and box-drawing coverage (G7).

## Test plan sketch
- **Screenshots:** QEMU's monitor `screendump` after each step of a
  scripted scenario, with a handshake: the guest prints a marker after the
  flush completes, the harness captures, then answers on the serial line.
  Goldens are exact hashes because everything that could vary is pinned: a
  **virtual clock** drives springs and timers in tests, the fallback level
  is forced, the repaint window is fixed, and all maths comes from our own
  deterministic library. A tool turns a failure into a diff image. Monitor
  sockets go in short paths.
- **Input scripts:** QMP `input-send-event` for keys, relative and absolute
  pointer and wheel; the server's event log is compared.
- **Frame time:** the server logs per-frame work time; boot cases check
  counts, order and "no frame missing" under TCG; budgets (p95) are checked
  under HVF on the M3 by hand, like today's HVF boots.
- **Memory:** resident pages per process at both reference scenarios; a
  boot case fails over budget.
- **Host tests:** `c2o-gfx`, `c2o-text`, the material and the protocol
  under ASan/UBSan, with fuzzing of everything that parses (fonts, images,
  protocol messages, devctl arguments, virtio responses) and mutation
  checks on scratch copies.
- **Security:** a second opener of the display or input is refused; a
  client can't learn pixels under its glass, read the clipboard without
  focus, see other apps' windows, cover the lock screen, or exhaust the
  server.
- **Accessibility:** the token-pair contrast test; adversarial
  contrast-floor tests; keyboard-only scenario scripts.

## Risks & unknowns
- **The CPU must carry the material for a long time.** No guest GPU path
  exists on Mac hosts yet, and an M-series GPU driver is far away. Budgets
  are targets until G6 measures; the fallback levels keep the desktop
  smooth if they are optimistic.
- **The glass can look cheap.** The difference is in the rim, the tint
  curve, restraint and the contrast floor; it needs Lao's eye on real
  screenshots at G10.
- **RAM at scale 2** needs the idle-window rule to stay under 200 MB.
- **Scheduling:** without a priority class the compositor misses frames
  under load; K11b carries the fix.
- **The text stack is large** (shaping, bidi, input methods); complex
  scripts go in a pack but must not be forgotten.
- **K11 isn't on anyone's board yet**; the GUI waits on it.
- **Interface constants** came partly from headers (clean-room trail);
  they are re-derived from specs first.
- **UTM** needs PCIe and USB (G-utm) before the desktop runs there.
- **Foreign toolkits are unbounded** (AppKit, user32); the G8 review and
  G15's fixtures keep the server's side driven by real needs.

## Decisions (were the open questions)
Lao named the design language and asked the `gui` session to decide the
rest (2026-12-01). Each can still be changed by Lao.
1. **Name:** **Twinlight** (Lao). A web check on 2026-12-01 found no
   conflicting use; not a legal clearance.
2. **Shell names:** Topline (top bar), Bay (launcher bar), Spread
   (overview), Reach (search), Notices, Quick settings. Plain-word names
   with no conflicting product found in the same role.
3. **Fonts:** Inter + JetBrains Mono, both shipped unmodified (no
   subsetting, so no renaming); Greek, Cyrillic and the opsz axis are why
   Inter wins over Geist. A subset, if ever needed, ships as "C2O Sans".
4. **Text stack:** our own code only, for the base (Latin, Cyrillic,
   Greek). Complex-script shaping comes later as a pack; whether that pack
   may use an outside library is decided when it starts (it would be a new
   dependency, which needs Lao's yes).
5. **RAM:** both reference scenarios are budgets, each under 200 MB: 1080p
   at scale 1, and a 2560x1600 panel at scale 2 with the idle-window rule
   and the half-resolution wallpaper. The development machine runs guests
   at scale 2, so that is the one that matters day to day.
6. **Window frames:** drawn by the server, with drag/control regions and
   `begin_move`/`begin_resize` for apps that draw their own caption.
7. **Menus:** native apps and our AppKit put their menus in the top bar;
   Windows programs keep in-window menus.
8. **App-icon tile:** a soft hexagon from the Twin hex (flat top and
   bottom, rounded corners), the same for every app.
9. **Window controls:** the left end of the title area, monochrome, in one
   `lens` cluster.
10. **GPU:** CPU-only until phase 9; the GPU path (G16) is reconsidered
    when a Mac-host virtio-gpu 3D path is upstream or bare metal starts.
11. **Ownership:** the coordinator is asked to schedule K11a, K11b and the
    scheduler item, assign the virtio-mmio core (shared with the disk lane)
    and open a PCIe/USB drivers lane (STATUS.md, this session's row).
12. **Speech:** later, as a pack with our own small synthesiser; the
    accessibility tree from G11 is ready for it.
13. **Wallpapers and sounds:** made for C2O by us (Atelier, synthesis),
    shown to Lao before they ship.
14. **Themes:** dark and light both from G11.
15. **Interface constants:** no exception. G1-G3 re-derive every constant
    from the OASIS virtio spec and QEMU's documentation before writing code;
    the headers stay only as a cross-check named in the notes.

## Next steps
- [ ] Lao approves (or changes) this plan; the decisions above stand until Lao changes one.
- [ ] Coordinator: add G1-G3, G6, G7, G10 (host part), the G8 spec and
      G-utm to "Next up"; propose K11a (after K8 part b), K11b and the
      scheduler item (after K9); assign the virtio-mmio core; tell the
      `panicqr` session about the shared display API.
- [ ] G1 starts by checking ramfb on `virt` under HVF; G2 and G3 by reading
      virtio spec sections 5.7 and 5.8 in full.
- [ ] Design work in Atelier: type scale at scale 1 and 2, the first 40
      icons, the cursor set, two wallpaper studies, a mock screen of the
      desktop in both themes, for Lao's eye before G10 is tuned.
- [ ] Add this brief to `research/README.md` (owned by the coordinator).
