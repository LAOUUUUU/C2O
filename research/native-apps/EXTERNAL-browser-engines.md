# External notes: browser engines

**Date:** 2026-12-01
**Researcher:** Haiku agent for session apps

Scope: facts for the C2O browser decision (port an open engine into our browser shell, or write our own). No code. Items marked **unverified** were not confirmed in a primary source during this session. Search-snippet-only facts are marked **(snippet)**. Dates in sources are as reported; several 2026 items come from secondary pages.

## Summary of what matters for C2O

- **No engine is small.** The lightest options (litehtml, NetSurf) are layout or HTML/CSS-only and cannot run modern JavaScript sites. Every engine that runs the modern web is tens of millions of lines.
- **JIT is the main porting question.** V8 has a documented no-JIT mode (2019 data). JavaScriptCore has an assembly and a portable C-loop interpreter. Ladybird's LibJS has no JIT as of its June 2026 update. Servo uses SpiderMonkey, whose no-JIT configuration was not checked.
- **GPU is not a hard requirement on paper for any engine**, but no engine's software path was verified for a no-GPU, no-OpenGL target. Treat this as open.
- **Ladybird** is the only engine built from scratch that is at alpha. Its alpha (announced 2026-11-23) runs on Linux and macOS only.
- **Servo** is an embeddable Rust engine with a changing API. It is pre-1.0.
- **WPE WebKit** is the embedded-oriented WebKit port. Its libwpe API is being retired from 2.54, replaced by WPEPlatform.

## 1. Servo

- **Licence:** MPL-2.0 (GitHub repo; Wikipedia infobox). Requirement for shipping in a pack: MPL-2.0 is file-level copyleft. Modified MPL files must stay MPL; the rest can be combined. Keep the licence text and notices. Source offer applies to modified MPL files.
- **Status (2026):** Described as a "prototype web browser engine" in its README. Monthly releases: 0.1.0 on crates.io 2026-04-13 (snippet). 0.4.0 posted 2026-07-31 with 558 commits in June (June post). Wikipedia lists 0.8.0 released 2026-11-09. Embedding API is under change: ServoBuilder and WebView (0.1.0); later breaking changes to WebView methods; a C wrapper API "in design", not yet available (June post). **No API stability promise.**
- **WPT:** no numeric pass rate in the 2026 release posts (June post). **Unverified** whether wpt.fyi publishes a Servo figure (the dashboard page is JavaScript-rendered and showed no numbers to a static fetch).
- **Size:** repo lines of code not published in sources read. **Unverified.** Binary size and RAM for a simple page: **unverified, no published figure found.**
- **Port requirements:**
  - Platforms in the README: 64-bit macOS, Linux, Windows, OpenHarmony, Android.
  - Language: Rust. Needs Rust std and threads.
  - JS: SpiderMonkey (upgraded to 140.11.0 and 140.12.0 for security fixes, June 2026 post). Whether SpiderMonkey can run JIT-less in Servo was **unverified**.
  - Rendering: WebRender, which the GitHub repo describes as GPU-based and OpenGL-based internally. No software path for Servo was verified. Firefox's copy of WebRender has a software GL backend (swgl) in its own tree (snippet); **Servo's equivalent is unverified**.
  - WebGPU support is via wgpu (book.servo.org, snippet).
  - Networking, fonts, TLS: not researched (**unverified**).
  - Porting experience for a new OS: Servo's own README lists five platforms only. No third-party small-OS port was found in this session.

## 2. Ladybird (LibWeb / LibJS)

- **Licence:** BSD-2-Clause (GitHub repo "Ladybird is licensed under a 2-clause BSD license"; Wikipedia). Requirement: keep the copyright and licence text and disclaimer in binary docs. No copyleft.
- **Status (2026):**
  - Alpha announced by Andreas Kling on **2026-11-23**. Available for **macOS and Linux**. Rolling channel with automatic updates. "Some websites won't work, and it will crash sometimes." "We make no promises about security today." Engine described as homegrown, written from scratch. Supports WebDriver and the Firefox DevTools protocol (ladybird.org/posts/alpha).
  - Beta planned 2027; stable general release 2028 (Wikipedia, citing project plans). Windows is not a priority; WSL2 for Windows developers.
  - Sandboxing: Linux seccomp and Landlock; macOS Seatbelt (June 2026 newsletter).
- **WPT:** newsletter (Oct 2025) reported over 90% of WPT subtests passing (snippet). June 2026 newsletter: subtest total 2,078,912, up 3,366 in the month, **no percentage given**. October 2026 newsletter (snippet, Buttondown) gives absolute totals: Chrome 2,244,397; Firefox 2,189,315; Ladybird 2,184,722; a Safari Technology Preview total of 2,172,990. These are absolute counts from one month, not normalised pass rates. Test262 (JS conformance) figure of 97.8% in an April 2026 newsletter was reported only by a third-party blog (**unverified**).
- **JS (LibJS):**
  - Swift code removed in Feb 2026; complete Rust reimplementation of the LibJS frontend (about 25,000 lines in two weeks, per Kling, snippet/Wikipedia).
  - June 2026: optimized assembly interpreter now enabled on every platform (Windows included); older generic bytecode interpreter removed. **No JavaScript JIT mentioned.** The Cranelift JIT mentioned is for WebAssembly.
- **Size:** no size or memory figures in the alpha post or newsletters. **Unverified.** LoC not found.
- **Port requirements:**
  - Language: C++ (main) plus Rust (LibJS frontend since 2026). C++ standard and CMake details: **unverified** in this session.
  - Platforms: Linux, macOS, Windows via WSL2 (README).
  - Assumes a Unix-like OS for sandboxing (seccomp, Landlock, Seatbelt). A new OS would need its own sandbox layer.
  - Ladybird grew out of the SerenityOS project (Kling; widely reported, snippet). No public record of a SerenityOS port in this session beyond that.
- **Team/funding:** nonprofit Ladybird Browser Initiative; donation-funded; sponsors named on Wikipedia (Cloudflare, FUTO, Shopify, Proton, 37signals). Small full-time team (June 2026 announcement); early 2024 headcount reported as 3–4 developers (heise, NewsBytes; snippet). Runway goal of 18 months.

## 3. WebKit, incl. WPE WebKit (embedded port)

- **Licence:** WebKit sources are BSD-2-Clause with LGPL parts (general knowledge; **unverified here**, the GitHub page fetch showed no licence). WPE WebKit: LGPL-2.1 with BSD parts (**unverified**). Shipping in a pack: LGPL requires that users can relink or replace the LGPL library, which for a static or closed build is a real constraint; a dynamic link with a shipped library satisfies it.
- **Status (2026):**
  - WPEWebKit 2.52: released **2026-03-18** (wpewebkit.org). Adds WPEPlatform APIs (create toplevel, disconnected signal, clipboard read); WPEPlatform now usable on Android. libwpe API kept in 2.52.
  - Plan: legacy libwpe API sunset from **2.54**; build option `ENABLE_WPE_LEGACY_API` to disable it. Cog moves to maintenance (last stable in 0.18.x).
  - 2.54.0 expected around **September 2026** per Igalia pre-release statements (snippet). A final 2.54.0 announcement was **not found**.
  - Upstream WebKit GitHub: about 328k commits on main; 10.4k stars (repo page, read 2026-12-01).
- **WPT:** no published WPT figure for WPEWebKit read in this session. The wpt.fyi dashboard loads data with JavaScript; static fetch gave no numbers (**unverified**).
- **Size:** Open Hub estimate for the WebKit tree: about 37.3M total lines, 28.2M code lines (openhub.net, date unknown, snippet). Binary size and RAM for WPE: **unverified**.
- **JS engine (JavaScriptCore) and JIT:**
  - LLInt is the bytecode interpreter. It has a hand-written assembly form and a portable C-loop form (`ENABLE(C_LOOP)`). The C loop dates back to a 2012 commit (snippet).
  - Snippet from WebKit bug 189778 says the assembly LLInt can now run in non-JIT builds on x86_64 and ARM64 (**snippet, unverified against current build flags**).
  - W^X requirements for JSC JIT: **unverified**.
- **GPU / rendering:** WPE documents GPU and software rendering modes; layer tile sizes depend on whether GPU compositing is enabled (wpewebkit 2.52 post). Exact software-only backend name: **unverified**.
- **Port requirements:** WPEPlatform targets Linux-style display stacks (Wayland/DRM etc.; **unverified** list). Android support added in 2.52. New-OS porting cost: **not estimated in any source**.
- **Porting experience for small OSes:** Haiku's WebKit work. WebPositive still runs on WebKit1 (WebKitLegacy API) (Haiku discuss/trac). WebKit2 port was a 2024 GSoC project. Haiku added to WebKit's build scripts (WebKit bug 290172, committed April 2025, snippet). Upstream commit access for Haiku maintainers was an open question (snippet).

## 4. Blink / Chromium (incl. CEF and Fuchsia)

- **Licence:** BSD-3-Clause. Verified in Chromium's LICENSE file header ("Copyright 2015 The Chromium Authors" and three standard conditions). Requirement for a pack: keep copyright, conditions and disclaimer in source and binary docs; no endorsement by Google's names. Third-party components carry their own licences (large dependency tree; **unverified** list).
- **Status:** Chromium is the reference engine. WPT: the leading absolute subtest count in the October 2026 newsletter (snippet). No normalised pass rate read in this session.
- **Size:** Chromium codebase over 39 million source lines excluding comments and blanks, as of 2026 (Wikipedia, snippet). Blink-only count **unverified**. Minimal-build binary size and RAM: **unverified**.
- **Chromium Embedded Framework (CEF):** BSD-licensed open source project (cef README, read 2026-12-01). Exact BSD variant not named on the page; **unverified** as BSD-3. CEF is described as off-screen rendering for apps with custom drawing. No size or version figures on the page read.
- **JS (V8) and JIT:**
  - V8 Jitless mode (`--jitless`) runs JS on Ignition with no executable memory allocation at runtime (V8 blog, 2019-03-13). It disables TurboFan and regexp native compilation; WebAssembly unsupported in that mode at that date.
  - Measured cost in 2019: Speedometer 2.0 about 40% slower; Web Tooling Benchmark about 80% slower; "Simulated Living Room" YouTube browsing about 6% slower in JS. Median heap down 1.7%. **These are 2019 figures; current values unverified.**
- **GPU:** Chromium's raster and compositing have GPU and software paths (general knowledge, **unverified** here).
- **Fuchsia port:**
  - Google stopped bringing the full Chrome browser to Fuchsia (report dated 2024-01-15, 9to5google). A Chromium code note said the Chrome browser on Fuchsia would no longer be maintained (date not seen).
  - What remains: **WebEngine** (a WebView-like system service) and **Runners** (for example Cast). Targets Smart Display-class devices; ARM64 and X64 builds. Few new platform features planned; support centred on stability and security (chromium fuchsia_web README, read 2026-12-01).
  - Flatland/Scenic and Zircon: older Chromium and Fuchsia source notes only. **No 2025 or 2026 source on the Flatland port was found.**
  - Lesson for C2O: Google's Fuchsia port kept the engine but dropped the general-purpose browser shell. The engine was kept as a service.

## 5. Small engines

### NetSurf
- **Licence:** GPL-2.0-only (Wikipedia; Flathub: GPL v2 only; Debian copyright). Bundled libraries (e.g. libparserutils) MIT. Pack requirement: GPL-2.0 copyleft applies to the whole linked program. This conflicts with a closed pack; source must be offered.
- **Status:** latest release found 3.11, dated 2023-12-28 (Wikipedia and a snippet). No 2025 release found. Scope: own layout engine in ANSI C; most of HTML 4 and CSS 2.1; partial HTML5 (snippet). Not a modern-web engine.
- **Size/RAM/JS:** **unverified**. No JavaScript engine in scope from the sources read.

### Ultralight
- **Licence:** Proprietary core. Free for non-commercial use; free for indie companies with annual revenue under $100K; paid commercial and enterprise licences. Components: UltralightCore and Ultralight proprietary; WebCore LGPL/BSD; AppCore LGPL (ultralight-ux GitHub page).
- **Status:** latest version not stated on the page (docs point to 1.3.0). ARM64 "coming in 1.4".
- **Rendering:** CPU renderer (Skia-based, outputs BGRA buffer, SIMD multi-thread) and GPU renderer (tessellated geometry, pixel shaders).
- **JS:** JavaScriptCore via its API.
- **Platforms:** Windows, macOS, Linux, Xbox, PS4, PS5 (console SDKs need vendor contact).
- **Size/RAM:** none stated on the page.

### litehtml
- **Licence:** BSD-3-Clause (gumbo parser vendored under Apache-2.0). Pack requirement: BSD notice; Apache-2.0 notice for the gumbo parts.
- **Scope:** HTML/CSS2/CSS3 parsing and layout only; no JavaScript. Painting is done by the host via a `document_container` interface; Cairo and Pango reference containers are optional.
- **Language:** C++17; C99 for the vendored parser.
- **Status:** latest release not shown on the GitHub page read.
- **Use for C2O:** a layout library for static content, not a browser engine on its own.

### Sciter
- **Licence:** proprietary; price list on a separate "Licensing & Prices" page (not read). Free-use terms **unverified**.
- **Engine:** own scripting ("JS-like" scripts; ECMAScript subset not confirmed). Own DOM and CSS.
- **Platforms:** Windows, Linux, macOS (sciter.com). An XP-build post (2025-09-21, snippet) says XP binaries use only the RASTER backend.
- **Version and date:** not shown on the page read. Latest dated post: 2026-09-03 (snippet/page).
- **Size/RAM/WPT:** none found.

### Flow (Ekioh)
- **Licence:** proprietary (Wikipedia). Ekioh's Embedded Browser is a separate WebKit-based product (ekioh.com, snippet).
- **Status:** beta as of April 2025; reported about 90% WPT pass rate for preview build 7.0.1 (The Register, 2025-04-30). Runs on Raspberry Pi. iOS port planned but not building per developer statement (Register). No desktop plans per a snippet.
- **Size/RAM:** none published in sources read.
- **Business model:** embedded and TV/car/smart-display market (ekioh.com, snippet). Commercial terms not public (**unverified**).

## 6. Writing our own engine: scale evidence

- **Ladybird** is the closest public data point: a from-scratch engine built by a small full-time team, nonprofit, donation-funded (about 3–4 developers at start in 2024; small team in 2026). Alpha after roughly two years of public work; beta planned 2027. Its WPT count (2.08M subtests in June 2026 newsletter vs 2.24M for Chrome in October 2026) shows the size of the test surface, but months differ and the figures are not a like-for-like percentage.
- **Flow (Ekioh)**: a commercial team; about 90% WPT in 2025 for a beta. Years of work and team size **unverified**.
- **Spec scale**: the WPT suite runs to millions of subtests across browsers (see above). Chromium alone is over 39M source lines (Wikipedia, 2026). A new engine reaching Ladybird's stage is multi-year work for a team of several.
- **C2O's own constraint**: under 200 MB RAM base and 700 MB image. No engine in this file has a published RAM figure for a simple page; this must be measured on our own build before choosing.

## Comparison table

Estimates marked (est.) or **unverified**.

| Engine | Licence | Min binary size | RAM simple page | JS engine and jitless option | Needs GPU? | Port effort for a new OS |
|---|---|---|---|---|---|---|
| Servo | MPL-2.0 | unverified | unverified | SpiderMonkey 140.x; no-JIT path unverified | WebRender is GPU/OpenGL-based; software path unverified | High: Rust std and threads; API still changing; 5 listed platforms |
| Ladybird | BSD-2-Clause | unverified | unverified | LibJS: bytecode and assembly interpreter, no JIT (June 2026) | No GPU or JIT mentioned in alpha post | High: C++ and Rust; Linux/macOS sandbox code (seccomp/Landlock/Seatbelt) would need replacing |
| WPE WebKit | LGPL-2.1 + BSD (unverified) | unverified | unverified | JSC: asm LLInt, C-loop LLInt; non-JIT build snippet-only | GPU and software modes both exist (2.52 post) | Medium-high: WPEPlatform now; libwpe sunset at 2.54 (Sept 2026 target, unverified) |
| Blink/Chromium (CEF) | BSD-3-Clause (verified) | unverified (very large) | unverified | V8: Jitless mode, 2019 data: -40% to -80% speed | Skia CPU and GPU paths (general knowledge, unverified) | Very high: 39M+ SLOC; Fuchsia port dropped general browser (2024) |
| NetSurf | GPL-2.0-only | unverified | unverified | None in scope | No | Low-medium (C, small), but not a modern-web engine |
| Ultralight | Proprietary (free non-commercial and indie under $100K) | unverified | unverified | JavaScriptCore | CPU (Skia) or GPU path | Vendor SDK; low source port effort, licence cost |
| litehtml | BSD-3-Clause | unverified | unverified | None (layout only) | No (host paints) | Low, but only HTML/CSS layout |
| Sciter | Proprietary | unverified | unverified | Own script; no-JIT unverified | RASTER backend exists (XP build) | Vendor SDK |
| Flow (Ekioh) | Proprietary | unverified | unverified | Unverified | Unverified | Commercial; no public port guide |

## Measured sizes (package listings)

Debian trixie arm64 (packages.debian.org, read 2026-12-01). "Installed" = installed size; "Download" = .deb size. Package versions are as listed on the page; note libwpewebkit and libjavascriptcoregtk show different upstream versions in trixie (2.48.3 vs 2.54.3), so they may not be from the same build.

| Package | Version | Download | Installed | Source |
|---|---|---|---|---|
| libwpewebkit-2.0-1 (WPE WebKit core) | 2.48.3-1 | 29.9 MB | 117.5 MB | https://packages.debian.org/trixie/arm64/libwpewebkit-2.0-1 |
| libjavascriptcoregtk-4.1-0 (JSC) | 2.54.3-1~deb13u1 | 6.6 MB | 31.9 MB | https://packages.debian.org/trixie/arm64/libjavascriptcoregtk-4.1-0 |
| libwebkit2gtk-4.1-0 (WebKitGTK, comparison) | 2.54.3-1~deb13u1 | 22.4 MB | 98.4 MB | https://packages.debian.org/trixie/arm64/libwebkit2gtk-4.1-0 |
| chromium (full browser) | 156.0.8078.114-1~deb13u1 | 77.6 MB | 301.7 MB | https://packages.debian.org/trixie/arm64/chromium |
| netsurf-gtk (NetSurf, GTK) | 3.11-2+b1 | 1.4 MB | 5.6 MB | https://packages.debian.org/trixie/arm64/netsurf-gtk |
| libcef | not found | n/a | n/a | https://packages.debian.org/trixie/arm64/libcef ("No such package") |

Other listings:
- litehtml: Alpine aarch64 page returned 404. Arch x86_64 (archlinux.org/packages/extra/x86_64/litehtml): version 0.10-2, licence BSD-3-Clause, package 499.2 KB, installed 1.5 MB (read 2026-12-01). Arch aarch64 not checked.
- Servo v0.8.0 release assets (github.com/servo/servo/releases, read 2026-12-01; released 9 Nov 2026 per page): linux aarch64 tar.gz 46.2 MB; macOS aarch64 dmg 109 MB; Android aarch64 apk 119 MB; OpenHarmony aarch64 hap 88.7 MB. No linux x86_64 size shown in the part read. Installed size of the tar.gz: not stated (unverified).
- Ladybird: no package listing found. The AUR page fetched was blocked by a bot-protection page (not readable). Flathub and release-artifact sizes: not checked (unverified). The alpha is Linux/macOS only (ladybird.org/posts/alpha).

## Licence split, rendering and memory (added 2026-12-01)

- **WebKit licence (webkit.org/licensing-webkit, read 2026-12-01):** the page says WebKit is "open source software with portions licensed under the LGPL and BSD licenses". It shows LGPL v2 text ("GNU LIBRARY GENERAL PUBLIC LICENSE, Version 2") and a BSD text. It does **not** map components: JavaScriptCore, WebCore and WebKit2 are not named there, and the LGPL-2.1 vs LGPL-2 split is **unverified**. Treat "JSC and WebCore LGPL, rest BSD-2" as unverified until checked against the per-directory LICENSE files in the repo.
- **Servo CPU path (read 2026-12-01):** a write-up by Simon Willison (simonwillison.net, 2026-04-13) on Servo's crates says the `servo-shot` CLI renders URLs or HTML to PNG with "a robust software-based rendering pipeline". It does not say whether this is CPU raster or software GL. No llvmpipe/OSMesa use confirmed for Servo. The same source says compiling Servo to WebAssembly is not feasible due to threads and SpiderMonkey. So a headless software path exists per that source; the GPU-free status of the WebRender path is still **unverified**.
- **WPE software raster (blogs.igalia.com/carlosgc, read 2026-12-01 via search snippets):** WPE moved from Cairo to Skia in 2024 (initial Skia painting landed 2024-02-12). Since WPE 2.46.1 (Oct 2024), Skia with **CPU rendering is the default** on the WPE port, chosen because it was faster than Cairo on typical embedded boards. Hybrid CPU/GPU threaded rendering and a Skia compositor replaced TextureMapper in WebKitGTK and WPE 2.54 (snippet). The Cairo backend remains available.
- **Memory, simple page (published measurements, read 2026-12-01):**
  - No clean like-for-like RSS benchmark found across WebKit, Ladybird, Servo, Chromium for a simple page.
  - Ladybird: WebContent process 1.72 GB (19 May 2026 screenshot) -> 623 MB (about three weeks before the latest test) -> 359 MB (early June 2026) on the developer's own X profile page (piunikaweb.com/2026/06/09/ladybird-browser-cuts-memory-usage, secondary report, heavy page, not simple). Figures are per the article.
  - Chromium vs WebKit (Tauri issue 5889, GitHub): Safari 471 MB vs Chrome 381 MB on postman.com (macOS), app page, single run; difference >90 MB across platforms (secondary).
  - Brave memory-savings write-up: simple-page Chromium usage "much higher" with large run-to-run variation (vendor blog, read as snippet).
  - Generic: a 2021 study (via a benchmarking blog) gives ~22 MB median per desktop page (extrapolation, not per engine; **unverified**).
  - Conclusion: no published simple-page RSS for any engine on an ARM embedded target. C2O must measure this itself.

## Sources

- https://github.com/servo/servo : read 2026-12-01
- https://servo.org/blog/2026/07/31/june-in-servo/ : read 2026-12-01
- https://en.wikipedia.org/wiki/Servo_(software) : read 2026-12-01
- https://book.servo.org/architecture/webgpu.html : snippet only, read 2026-12-01
- https://github.com/LadybirdBrowser/ladybird : read 2026-12-01
- https://ladybird.org/posts/alpha/ : read 2026-12-01
- https://ladybird.org/newsletter/2026-06-30 : read 2026-12-01
- https://buttondown.com/ladybird/archive/this-month-in-ladybird-october-2026/ : snippet only, read 2026-12-01
- https://en.wikipedia.org/wiki/Ladybird_(web_browser) : read 2026-12-01
- https://wpewebkit.org/blog/2026-03-18-wpewebkit-2.52.html : read 2026-12-01
- https://github.com/WebKit/WebKit : read 2026-12-01
- https://openhub.net/p/WebKit/analyses/latest/languages_summary : snippet only, read 2026-12-01
- https://bugs.webkit.org/show_bug.cgi?id=290172 : snippet only, read 2026-12-01
- https://trac.webkit.org/r236381 : snippet only, read 2026-12-01
- https://chromium.googlesource.com/chromium/src/+/main/LICENSE : read 2026-12-01
- https://en.wikipedia.org/wiki/Chromium_(web_browser) : snippet only, read 2026-12-01
- https://chromium.googlesource.com/chromium/src/+/HEAD/fuchsia_web/README.md : read 2026-12-01
- https://9to5google.com/2024/01/15/google-is-no-longer-bringing-the-full-chrome-browser-to-fuchsia/ : snippet only, read 2026-12-01
- https://github.com/chromiumembedded/cef : read 2026-12-01
- https://v8.dev/blog/jitless : read 2026-12-01
- https://www.whatismybrowser.com/guides/big-list-of-all-web-browsers/view/netsurf : snippet only, read 2026-12-01
- https://en.wikipedia.org/wiki/NetSurf : snippet only, read 2026-12-01
- https://github.com/ultralight-ux/Ultralight : read 2026-12-01
- https://github.com/litehtml/litehtml : read 2026-12-01
- https://www.sciter.com/ : read 2026-12-01
- https://www.theregister.com/2025/04/30/flow_browser_web_tests/ : read 2026-12-01
- https://en.wikipedia.org/wiki/Flow_(web_browser) : snippet only, read 2026-12-01
- https://ekioh.com/ : snippet only, read 2026-12-01
- https://wpt.fyi/results/ : fetched, no numeric data returned (JavaScript-rendered), read 2026-12-01
- https://discuss.haiku-os.org/t/webkit-status/8822 : snippet only, read 2026-12-01
- https://trac.webkit.org/wiki/HaikuWebkit : snippet only, read 2026-12-01
