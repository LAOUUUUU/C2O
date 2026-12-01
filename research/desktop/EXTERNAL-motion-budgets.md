# Motion, frame budgets and memory budgets: external research

Read 2026-12-01 by a Haiku research agent.

Conventions: "READ" = the page was opened and the figure is in its text. "SNIPPET" = seen only in search results, not opened. "DERIVED" = arithmetic on figures that were read. "UNVERIFIED" = no source was read; treat as a hypothesis.

---

## 1. Spring physics

### 1.1 Model
- Mass-spring-damper: m * x'' = -k * x - c * x'. (READ: Juckett, https://www.ryanjuckett.com/damped-springs/ , article dated 2012-07-20, last updated 2020-11-29)
- Juckett's names: m = mass, k = stiffness, c = damping coefficient, x0 = position relative to rest, v0 = velocity.
- omega = sqrt(k / m)  (undamped angular frequency). (READ, same page)
- zeta = c / (2 * sqrt(m * k))  (damping ratio). (READ, same page)
- alpha = omega * sqrt(1 - zeta^2)  (damped frequency, under-damped case only). (READ, same page)

### 1.2 Closed-form solutions (READ: Juckett, same page)
- Under-damped (0 <= zeta < 1):
  x(t) = e^(-omega * zeta * t) * ( x0 * cos(alpha * t) + ((v0 + omega * zeta * x0) / alpha) * sin(alpha * t) )
- Critically damped (zeta = 1):
  x(t) = ( (v0 + x0 * omega) * t + x0 ) * e^(-omega * t)
  Juckett: "A critically damped spring will reach equilibrium as fast as possible without oscillating."
- Over-damped (zeta > 1):
  z1 = -omega * zeta - omega * sqrt(zeta^2 - 1)
  z2 = -omega * zeta + omega * sqrt(zeta^2 - 1)
  c1 = (v0 - x0 * z2) / (z1 - z2)
  c2 = x0 - c1
  x(t) = c1 * e^(z1 * t) + c2 * e^(z2 * t)
- Juckett integrates analytically per step, not numerically. The coefficients depend only on dt, omega and zeta, so they can be precomputed and cached when dt is fixed. (READ)

### 1.3 Parameterising by period and damping ratio (DERIVED from 1.1, not quoted)
- Undamped period: T0 = 2 * pi / omega = 2 * pi * sqrt(m / k).
- Given a target period T and damping ratio zeta, with mass m = 1: omega = 2 * pi / T, k = omega^2, c = 2 * zeta * omega.
- Consequence: a "bounce" setting is a change of zeta at a fixed period. zeta = 1 has no overshoot; zeta < 1 overshoots.
- UNVERIFIED: the conversion formulas that a library uses to map a duration/bounce pair to stiffness and damping. The motion.dev page (section 1.5) describes the options but gives no formula, and no other source with the formula was opened.

### 1.4 Android platform description (READ: https://developer.android.com/guide/topics/graphics/spring-animation , no date shown)
- Damping ratio: > 1 overdamped (returns gently); = 1 critical (fastest return without overshoot); < 1 underdamped (overshoots several times); = 0 undamped.
- "The damping ratio must be a non-negative number. If you set the damping ratio to zero, the spring will never reach the rest position."
- Stiffness must be positive.
- Start velocity: must be in pixels per second. Use a velocity tracker on the touch gesture (computed in px/s); fixed values should be given in dp/s and converted to px/s. Default start velocity is 0.
- Retargeting: animateToFinalPosition() sets the new rest position and starts the animation if it has not started. The guide says it "can be called any time to change the course of an animation", so an in-flight spring can be retargeted without a restart.
- Cancelling: cancel() stops at the current value; skipToEnd() jumps to the target and "causes a visual jump". canSkipToEnd() is false for undamped springs.
- The property value is updated once per animation pulse, before the draw pass.

### 1.5 Motion library spring options (READ: https://motion.dev/docs/spring , no date shown)
- duration: default 800 (ms).
- bounce: default 0.25; range -1 to 1; 0 = no bounce; negative = overdamped.
- visualDuration: no default stated; overrides duration when set.
- damping: default 10; at 0 the spring oscillates indefinitely.
- mass: default 1; higher = more sluggish.
- stiffness: default 1; higher = more sudden.
- velocity: default is the current value's velocity; ignored when duration is set.
- restSpeed: default 0.1 (units per second); end-of-animation speed threshold.
- restDelta: default 0.01; end-of-animation distance threshold.
- Precedence (READ): physics options (damping, mass, stiffness, velocity, restSpeed, restDelta) override time options (duration, bounce). visualDuration overrides duration.
- A duration-based spring starts from rest and ignores velocity. A visualDuration spring incorporates the velocity of an interrupted animation.
- DERIVED: with the raw defaults (k = 1, m = 1, c = 10), zeta = 10 / (2 * sqrt(1 * 1)) = 5, i.e. strongly overdamped. The bounce/duration path is what gives the default feel, so do not read the raw numbers as a feel.
- UNVERIFIED: the formula for damping ratio shown in a Mintlify guide (SNIPPET only, https://www.mintlify.com/motiondivision/motion/guides/spring-animations ) gives zeta = damping / (2 * sqrt(stiffness * mass)). It matches Juckett's definition, but I did not open the guide.

### 1.6 Interpolation defaults in a secondary blog (READ: https://blog.maximeheckel.com/posts/the-physics-behind-spring-animations/ , posted 2020-06-23, updated 2022-08-04)
- The blog lists older framer-motion defaults as stiffness 100, damping 10, mass 1. This conflicts with motion.dev's stiffness 1 in section 1.5. The blog's wording suggests it is describing an older API, so check the version you pin.
- Its integrator: a = -k * x / m (with damping, a = (F_spring + F_damp) / m); v = v + a * dt; p = p + v * dt; dt = 1/60. This is explicit Euler at a fixed step.
- Its damping is written as F_damp = -d * v (d called a damping constant in kg/s in the code).
- The blog does NOT cover under/critical/over-damped solutions or settle thresholds.

### 1.7 Fixed timestep vs closed form at 60 / 120 Hz
- Closed form (Juckett): no step-size error; cost is an evaluation of sin/cos/exp per spring per frame, or precomputed coefficients when dt is constant. (READ)
- Fixed-step integration (Heckel blog): dt = 1/60 in the example. (READ)
- UNVERIFIED: how much explicit Euler error at dt = 1/120 vs 1/60 for the stiffness values above. Not measured here. Recommendation for the plan: use the closed form for interruptible springs, because retargeting and velocity carry-over are exact with it.
- Frame-rate independence: at 120 Hz the same closed form gives the same curve; only the sampling changes. (DERIVED from the closed form, which is in t, not in frames.)

### 1.8 Settle thresholds
- Motion: restDelta 0.01 (distance), restSpeed 0.1 (speed). (READ, section 1.5)
- Android: minimum visible change = 1 pixel for TRANSLATION_X/Y/Z, SCROLL_X/Y. Rotation: 1/10 pixel (MIN_VISIBLE_CHANGE_ROTATION_DEGREES). Opacity: 1/256 (MIN_VISIBLE_CHANGE_ALPHA). For custom properties: minimum visible change = (range of property value) / (range of animation in pixels). The guide's example: a 0-100 property over 200 px gives 0.5. (READ, https://developer.android.com/guide/topics/graphics/fling-animation , no date shown)

### 1.9 Android spring constants (SNIPPET from the Android reference search, not opened)
- Default damping ratio: DAMPING_RATIO_MEDIUM_BOUNCY = 0.5 (the default for SpringForce).
- DAMPING_RATIO_HIGH_BOUNCY = 0.2; DAMPING_RATIO_LOW_BOUNCY = 0.75; DAMPING_RATIO_NO_BOUNCY = 1.0.
- Default stiffness: STIFFNESS_MEDIUM = 1500.0.
- STIFFNESS_HIGH, STIFFNESS_LOW, STIFFNESS_VERY_LOW: numeric values UNVERIFIED (the snippet gave only HIGH and MEDIUM values, and LOW/VERY_LOW were not shown). Do not borrow the Compose spring values (200, 50), which belong to a different API.
- DERIVED, assuming mass = 1 (UNVERIFIED): stiffness 1500 with ratio 0.5 gives c = 2 * 0.5 * sqrt(1500) = 38.7.

---

## 2. Gesture physics

### 2.1 Rubber-band (overscroll) resistance
- Kivy's damped-scroll effect (SNIPPET-READ: https://kivy.org/doc/master/api-kivy.effects.dampedscroll.html , no date shown) lists these defaults: rubber_band_coeff = 0.55, min_overscroll = 0.5, spring_mass = 1.0, spring_stiffness = 100.0.
- The same page describes: logarithmic resistance while dragging past an edge; a critically damped spring to bounce back; exponential friction for momentum. It gives no formula. Note that "logarithmic" differs from the rational curve below, so the label is probably loose.
- Its wording says lower coefficient values (0.3-0.4) feel stiffer and higher (0.6-0.8) more elastic. (READ)
- Our own resistance curve (DERIVED here, to be tuned by hand): a rational curve b = (1 - 1/(x*c/d + 1)) * d, with x the distance past the edge, d the view size and c a stiffness constant, starts with slope c and approaches d, so overscroll has a ceiling of one view size. Kivy's coefficient 0.55 above is the starting value.

### 2.2 Fling / momentum deceleration
- Android fling guide (READ, no date shown): "a friction force that is proportional to an object's velocity". Start velocity from the gesture, in px/s. Default friction = 1. Example uses setFriction(1.1). The animation ends when the velocity is low enough to cause no visible change. Setting min and max values ends the animation when a bound is reached.
- Exponential decay (DERIVED): if v(t) = v0 * e^(-k * t), the total distance travelled is s = v0 / k.
- Per-frame form (DERIVED): if velocity is multiplied by q each frame, the total distance from one frame's velocity v is v * (1 + q + q^2 + ...) = v / (1 - q) (in units of frames), so projected rest position = x + v / (1 - q).
- UNVERIFIED: the exact mapping from a platform friction value to q or k. A Rust crate doc (SNIPPET, https://docs.rs/crate/uzor/1.0.7/source/src/animation/decay.rs ) shows velocity = v0 * friction^(t * 60), which matches the per-frame form at 60 Hz, but I did not open the file's full context.
- UNVERIFIED: a published typical value for the decay rate; tune by hand.

### 2.3 Snapping to targets
- Android (READ): animateToFinalPosition retargets an in-flight spring. A fling with min/max values stops at the bound.
- UNVERIFIED: the common pattern of a fling that projects to the nearest snap point and then springs there, with the projection taken from the formula in 2.2. Not sourced.

---

## 3. Reduced motion

- WCAG 2.3.3 Animation from Interactions (READ: https://www.w3.org/WAI/WCAG21/Understanding/animation-from-interactions , page shows "Updated 16 November 2026"; fetched from the W3C editor copy, https://w3c.github.io/wcag/understanding/animation-from-interactions ):
  - Level AAA.
  - Motion animation triggered by interaction can be disabled, unless the animation is essential to the functionality or the information being conveyed.
  - Essential means: removing it would fundamentally change the information or functionality, and it cannot be achieved another way.
  - Sufficient techniques: C39 (CSS prefers-reduced-motion query), SCR40 (the same query read from JavaScript), and a user preference that disables animation (no ID given on the page).
- MDN prefers-reduced-motion page: not read. UNVERIFIED wording.
- Replacement practice (UNVERIFIED design guidance, not sourced): replace springs and zooms with cross-fades; shorten durations; disable parallax and looping motion; keep any essential motion. Test by enabling the OS setting and confirming motion stops.

---

## 4. Frame budgets

- 60 Hz: 1000 / 60 = 16.67 ms. 120 Hz: 1000 / 120 = 8.33 ms. (DERIVED)
- Weston repaint-window (SNIPPET: weston.ini(5) man pages on Arch, Ubuntu and Debian; not opened):
  - Default 7 ms in these pages. Ranges reported: -10 to 1000 ms (Arch and Ubuntu pages) and 1 to 1000 ms (a raw Arch page). Negative values force the compositor to always miss the vblank.
  - READ: Collabora blog by Pekka Paalanen (https://www.collabora.com/about-us/blog/2015/02/12/weston-repaint-scheduling/ , dated 2015-02-11 by its byline). "The repaint window is the time from starting repaint to the deadline." Delay = frame period minus repaint window. If the repaint window is longer than a frame period, the old behaviour is used. The post does NOT state a default; it uses 7 ms only in its worked example at 60 Hz.
  - Conclusion: "Weston defaults to 7 ms" is UNVERIFIED for current releases (the 2015 post is not a default source, and the man pages were not opened).
- Input-to-photon latency (SNIPPET from search, not opened; secondary summaries):
  - One Linux write-up reports that stacking X11, VRR and a low-latency fork moved the median by only 0.72 ms over plain Wayland (as summarised by an It's FOSS article, https://itsfoss.com/news/x11-vs-wayland-input-latency/ ).
  - A KDE Plasma patch series reports about 1.1 to 1.2 ms recovered in the best case, measured with a USB HID injector and a light sensor on the screen (SNIPPET, https://phoronix.com/news/kde-kwin-gaming-latency-2026 ).
  - An NVIDIA photodiode test (SNIPPET, https://hwbusters.com/news/nvidia-puts-wayland-vs-x-org-latency-to-a-photodiode-test-and-neither-side-wins/ ) reports that input polling and monitor processing are significant, and the compositor is only one part. One GPU and one vendor driver; not generalisable.
  - Measurement method used across these: an external input injector, a photodiode or light sensor on the display, time between the two events.
- "Composite just before vblank" and the margin: the Weston repaint window is the documented example of this approach (READ, Collabora post). The margin number is UNVERIFIED for a new compositor; the 7 ms example implies about 9.67 ms of slack per frame at 60 Hz (DERIVED: 16.67 - 7).
- Budget split between compositor, app rendering and input: no source read. UNVERIFIED planning hypothesis: reserve roughly a fixed slice of each frame for compositing (for example 2-3 ms at 60 Hz), leave the rest for app rendering, and sample input as late as possible before the compose step.

---

## 5. CPU pixel throughput (software compositing)

### 5.1 Memory bandwidth (READ: Wikipedia's article on the M3 chip, table, undated; vendor press material not read for these figures)
- M3 (8-core GPU and 10-core GPU): 102.4 GB/s, LPDDR5-6400, 8 controllers.
- M3 Pro (14- and 18-core GPU): 153.6 GB/s, 192-bit bus.
- M3 Max (30-core GPU, 14-core CPU): 307.2 GB/s.
- M3 Max (40-core GPU, 16-core CPU): 409.6 GB/s.
- M3 Ultra: "over 800 GB/s" per the vendor's March 2025 announcement (SNIPPET, not opened).

### 5.2 Full-screen alpha blend cost (DERIVED, not measured)
- Source-over blend of one RGBA8 layer onto a RGBA8 destination: read src 4 B + read dst 4 B + write dst 4 B = 12 B per pixel (ideal streaming, no cache reuse).
- 1920x1080 = 2,073,600 px -> 24.9 MB per full-screen layer per frame.
- 2560x1600 = 4,096,000 px -> 49.2 MB per full-screen layer per frame.
- At 60 Hz: 1.49 GB/s (1080p) and 2.95 GB/s (2560x1600) for one full-screen layer. At 120 Hz: 2.99 and 5.90 GB/s.
- Share of the M3 base peak (102.4 GB/s): about 1.5% (1080p, 60 Hz) and 2.9% (2560x1600, 60 Hz) per layer. Sustained bandwidth is below peak, so the real share is higher.
- Overdraw multiplies this: N full-screen layers cost N times the bytes. Clip and damage tracking reduce it to the changed region.

### 5.3 Published software-renderer throughput
- tiny-skia (SNIPPET from docs.rs search; not opened): docs say it is 20-100% slower than Skia on x86-64 and 100-300% slower on ARM. Benchmark link exists but numbers not read.
- Blend2D bl-bench includes an axis-aligned rectangle fill test (SNIPPET, https://github.com/blend2d/blend2d/issues/3 area). Could be run on target ARM64 for numbers; not run here.
- An older Skia NEON patch set (SNIPPET, Cortex-A53/A57 era) reports 22-37% gains on several xfermodes (multiply, exclusion, difference). Old C++ code on old cores; does not transfer.
- ctx.graphics 2D rasterizer comparison (SNIPPET, https://ctx.graphics/performance/ ): x86-64 only (Ryzen AI 7 at a fixed 2.0 GHz), 256x256 shapes, SrcOver and SrcCopy only. Not usable for ARM64 planning.
- NEON: no published ARM64 blend-throughput figure found. UNVERIFIED that NEON blending gives a specific gain for this case.
- Conclusion: no published ARM64 pixels-per-second number was read. Measure on target hardware.

---

## 6. Memory budgets

### 6.1 Framebuffer sizes (DERIVED: width * height * 4 bytes for RGBA8)
- 1920x1080: 8,294,400 B = 8.3 MB.
- 2560x1600: 16,384,000 B = 16.4 MB.
- 3024x1964: 23,756,544 B = 23.8 MB.
- RGB565 at 1920x1080: 4.15 MB. 8-bit alpha at 1920x1080: 2.07 MB. (DERIVED, 2 B and 1 B per pixel.)

### 6.2 Buffers per output (DERIVED totals, buffer count UNVERIFIED)
- Buffer count of 2 (double) or 3 (triple) is the common compositor pattern; no source read. UNVERIFIED.
- 1920x1080: double 16.6 MB, triple 24.9 MB.
- 2560x1600: double 32.8 MB, triple 49.2 MB.
- 3024x1964: double 47.5 MB, triple 71.3 MB.
- Per-window buffers: a 1000x700 window at RGBA8 is 2.8 MB; double-buffered 5.6 MB. (DERIVED)

### 6.3 RAM of minimal desktop stacks
- No measured idle RSS for weston, sway or labwc was read. The nearest result (SNIPPET, OpenBenchmarking labwc vs Wayfire run on a Raspberry Pi) shows memory graphs under a GLmark2 workload, not idle, with labels that are hard to map. Do not use these numbers.
- Method that would give a real number: run each compositor at idle on the same wlroots version and read VmRSS from /proc/<pid>/status, several runs each. Not run here.
- The 200 MB whole-base-system target is a design target, not a sourced figure. UNVERIFIED that it is achievable with a desktop.

---

## 7. Image and texture formats (RAM savings)

- RGB565: 2 B per pixel (DERIVED). Halves RGBA8 for opaque content; no alpha.
- 8-bit alpha mask: 1 B per pixel (DERIVED). Good for glyph and icon coverage masks.
- ASTC: a GPU texture format. Decode happens on the GPU, so it reduces VRAM and bandwidth on the GPU path, not CPU-side blending.
  - The GPU vendor's feature-set tables (a PDF) could not be decoded; not read.
  - SNIPPET: a developer-forum answer says M1-based Macs support ASTC. Not official.
  - UNVERIFIED: ASTC bit rates and which block sizes are supported on the target GPU. RGB565 support on M-series GPUs UNVERIFIED.
- Lazy loading of icons and wallpapers: standard practice; no source read. UNVERIFIED sizing guidance. Keep decoded wallpapers out of RAM when idle; decode at the output's pixel size.

---

## 8. Spring defaults from libraries (table)

| Source | Stiffness | Damping / ratio | Mass | Other | Status |
|---|---|---|---|---|---|
| motion.dev spring docs | 1 | damping 10; bounce 0.25; duration 800 ms | 1 | restSpeed 0.1; restDelta 0.01 | READ, no date |
| Framer-motion defaults as quoted in Heckel blog (2020/2022) | 100 | damping 10 | 1 | older API | READ (secondary, conflicts with row 1) |
| Android SpringForce | 1500 (STIFFNESS_MEDIUM) | ratio 0.5 (MEDIUM_BOUNCY) | UNVERIFIED (assumed 1) | ratio constants 0.2 / 0.75 / 1.0 | SNIPPET from reference (not opened) |
| Kivy damped scroll | 100 | not given | 1.0 | rubber_band_coeff 0.55; min_overscroll 0.5 | READ |
| Compose FloatSpringSpec | Medium (value UNVERIFIED) | NoBouncy (1.0) | UNVERIFIED | not a DynamicAnimation value | SNIPPET |

---

## 9. UNVERIFIED list (summary)

1. Duration/bounce to stiffness/damping conversion formulas (no source read).
2. Mapping of a platform friction value to per-frame or per-second decay rate.
3. Typical fling decay constant values.
4. Weston repaint-window current default (7 ms in man-page snippets only; the 2015 post does not state one).
5. Explicit Euler error at 60 vs 120 Hz for the spring defaults.
6. Reduced-motion replacement durations and MDN wording.
7. Compositor budget split (2-3 ms compose; rest app and input).
8. Buffer counts (double or triple) for compositors.
9. Idle RAM of weston, sway, labwc, Xfce, or any embedded GUI.
10. ASTC support, block sizes, and RGB565 support on M-series GPUs.
11. ARM64 blend throughput figures for any software rasteriser (none found).
12. Android spring constants other than MEDIUM and the bounce constants (snippet only).
13. Motion damping-ratio formula (from a snippet, not opened).
14. The 0.72 ms and 1.1-1.2 ms latency results (secondary summaries and snippets).
