# External notes: terminal emulators

**Date:** 2026-12-01
**Researcher:** Haiku agent for session apps

Scope: open-source terminal emulators only (foot, Alacritty, kitty, st, WezTerm, VTE-family, xterm, rxvt, mlterm, iTerm2 as a third-party data point). Terminal apps bundled with other operating systems are excluded. Figures are as published in the cited sources; the date of each read is 2026-12-01. "Unverified" marks anything I could not confirm in a source I opened.

## 1. Input latency

- **Luu, "term latency" (2017-era, MacBook Pro 2014 class, own image-recognition rig, not Typometer):** median idle / median loaded / 99.9th idle / 99.9th loaded, ms: alacritty 31 / 28 / 36 / 56; st 25 / 27 / 63 / 111; iterm2 44 / 45 / 60 / 81; hyper 32 / 31 / 49 / 53. Measured keypress to internal screen capture, 10k keypresses per run, terminal fullscreen. Loaded = a Rust compile in the background. Conclusion in the article: medians are low for all, but tails are perceptible. Source: https://danluu.com/term-latency/
- **Fatin's Typometer, as run by anarc.at (2018, Linux, LWN-linked series):** mean / 90th percentile, ms: uxterm 1.7 / 2.0; mlterm 1.8 / 2.2; Vim (GTK2) 3.9 / 4.8; Alacritty 15.1 / 15.9; st 15.7 / 19.4; urxvt 18.3 / 18.7; VTE-based terminals 27 to 28 ms mean. The author's conclusion: GTK3 seems to add latency (Vim on GTK3 mean 16.5 ms vs 3.9 ms on GTK2). Source: https://anarc.at/blog/2018-05-04-terminal-emulators-2/ (LWN parts 1 and 2 are https://lwn.net/Articles/751763/ and https://lwn.net/Articles/752057/; I read the anarc.at text, not the LWN pages).
- **kitty project, own hardware measurement (default input_delay 3 ms):** kitty is at or near the front of its own comparison; the project's own recommended low-latency settings are input_delay 0, repaint_delay 2, sync_to_monitor no. Source: https://sw.kovidgoyal.net/kitty/performance/
- **Camera-based third-party blog (macOS, date unclear, unverified):** kitty 29.2 ms, WezTerm 45.8 ms, Alacritty 57.9 ms. Source: cited in the search summary; the original post was not opened, so treat as unverified.
- **2026 secondary claims (unverified, no methodology):** Ghostty about 1.2 ms, iTerm2 about 4.1 ms (Creeta News, Feb 2026). Treat as unverified.
- **Design choices that lower latency (from the kitty page above and general practice):** do not wait for vsync before rendering the echo (kitty's sync_to_monitor option is off in the low-latency setting); keep input handling and child I/O on a thread separate from rendering (kitty says this also helps scrolling smoothness); configurable repaint delay to trade CPU for latency.
- **Double vs triple buffering and damage-only redraw:** I could not confirm specific latency numbers for double vs triple buffering in an opened source. Alacritty's partial-redraw work (PR #5863, buffer age) is a source for damage-only redraw; no latency figure was in the results. Unverified.

## 2. Memory

- **st (2018, anarc.at):** about 8 MB RSS average. Source as above.
- **mlterm, xterm, rxvt (2018, anarc.at):** about 12 MB RSS. Source as above.
- **Alacritty (2018, anarc.at):** about 30 MB RSS. Source as above.
- **VTE-family desktop terminals (2018):** 40 to 60 MB RSS. Source as above.
- **Alacritty scrollback (changelogs and config docs):** default scrollback 10,000 lines, maximum 100,000 lines. Older versions initialised the whole scrollback at startup; since 0.2.6 only part of it is initialised at startup, and a later changelog entry reports up to about 30% lower memory with a full buffer. Sources: https://man.archlinux.org/man/alacritty.5 (read 2026-12-01); https://docs.rs/crate/alacritty/0.13.2/source/CHANGELOG.md (read 2026-12-01). A 2022 LinuxLinks test (https://linuxlinks.com/essential-system-tools-alacritty-hardware-accelerated-terminal-emulator, read 2026-12-01) found Alacritty the highest at default startup in its ps_mem test; no MB figure was in the results (unverified).
- **foot scrollback allocation (foot.ini man page):** allocated lines = configured scrollback (default 1000) + visible rows, rounded up to a power of two. This implies a ring buffer of rows. Source: https://man.archlinux.org/man/foot.ini.5.en (read 2026-12-01).
- **foot server mode:** one process hosts several windows and they share fonts and the glyph cache, which the project says reduces memory and startup time. Trade-offs: one busy window can slow the others, and a crash closes every window. Source: foot man page via https://manpages.debian.org/unstable/foot/foot.1.en.html (read 2026-12-01).
- **foot per-line bytes, idle RSS, WezTerm RSS:** not found in any source I opened. Unverified. The foot grid and scrollback source would answer this.
- **kitty:** no memory figure in the performance page. Unverified.

## 3. Rendering

- **Glyph cache in video memory (kitty):** each rendered glyph is cached in GPU memory, so font rendering is not a bottleneck; screen updates typically send only a few bytes to the GPU. Byte-stream parsing uses SIMD on the CPU. Source: https://sw.kovidgoyal.net/kitty/performance/ (read 2026-12-01).
- **Alacritty atlas (source code, not a blog):** a single glyph texture atlas of 1024 px per side; a new atlas is created when the current one fills; each cell's glyph is looked up in a glyph cache and glyphs are batched by font key and character. Damage from the terminal core is converted to rectangles for the renderer (display/damage.rs). Sources: https://docs.rs/crate/alacritty/0.17.0/source/src/renderer/text/atlas.rs and https://docs.rs/crate/alacritty/0.17.0/source/src/display/damage.rs (read 2026-12-01). Partial redraw via buffer age: https://github.com/alacritty/alacritty/pull/5863 (read 2026-12-01).
- **foot (CPU renderer, per the task brief; not confirmed in an opened source):** foot renders on the CPU with pixman and tracks damage per row. The search results confirmed only these items: scroll damage is recorded only when the viewport is at the bottom, scroll-damage accumulation is protected against integer overflow, and a double-buffer change pre-applies the previous frame's damage. Sources: foot git history links from https://codeberg.org/dnkl/foot (read 2026-12-01, search only). Pixman use and the cell-level damage scheme are unverified.
- **Throughput (kitty, its own benchmark, kitty 0.33 MB/s):** ASCII 121.8, Unicode 105.0, CSI 59.8, images 251.6, average 134.55; the project says it is "twice as fast as the next best" (no competitor numbers given). Source: https://sw.kovidgoyal.net/kitty/performance/ (read 2026-12-01).
- **vtebench:** measures only how fast a terminal reads from the PTY; the project says it does not measure frame rate or latency and is not enough for overall judgement. No published per-terminal numbers were found in the README. Source: https://github.com/jwilm/vtebench (read 2026-12-01). A third-party CuTTY project reports vtebench results against Alacritty and kitty from 2026-03-18 but the per-terminal numbers were not in the snippet (unverified).
- **CPU vs GPU:** kitty and Alacritty are GPU (OpenGL) renderers. foot is CPU-based (pixman, per brief, unverified in source). Measured CPU use while scrolling in `less` (kitty page): kitty 6 to 8%, versus 15 to 17% and 29 to 31% for two other terminals (unnamed here; see page).

## 4. Escape-sequence parsing

- **DEC parser state machine (Paul Flo Williams):** page "A parser for DEC's ANSI-compatible video terminals", first published 2002, last modified 2017. It is a description (a state diagram plus text: ground, escape, CSI entry/param/intermediate/ignore, DCS entry/param/intermediate/passthrough/ignore, OSC string, SOS/PM/APC string). The author says it is complete (every byte handled in every state) and matches DEC's VT220 to VT525 behaviour, and that "DEC defined the recoveries for their terminals, so emulators should match these exactly". Licence: the page metadata says CC BY-NC-SA 3.0; a commented footer says CC BY 4.0; the terms are inconsistent (unverified which is current). It is a description, so the rule is to implement it from the description, not copy any project's code. Source: https://vt100.net/emu/dec_ansi_parser (read 2026-12-01).
- **Rust implementations (for reference of design, not code):** the vte crate uses this model with 7-bit codes only; a UTF-8-modified variant exists. Sources: https://docs.rs/vte/latest/src/vte/lib.rs.html, https://docs.rs/crate/vtparser (read 2026-12-01, search only).
- **Feature expectations for a modern terminal (each to check against the source in the next step):**
  - xterm control sequences reference (Thomas Dickey, revised through Patch #407, Feb 2026 in one Debian copy): https://sources.debian.org/src/xterm/407-1/ctlseqs.txt (read 2026-12-01, search only; not fetched in full).
  - Bracketed paste (mode 2004) and SGR mouse (mode 1006): listed in the foot ctlseqs man page https://man.archlinux.org/man/extra/foot/foot-ctlseqs.7.en (read 2026-12-01, search only). The xterm document is the primary source (unverified in full).
  - OSC 8 hyperlinks: not confirmed in any source I read (unverified).
  - Synchronized output (DECSET 2026): `CSI ? 2026 h` starts a batch and `CSI ? 2026 l` ends it; query with `CSI ? 2026 $ p`. No consensus on a timeout. Analysis dated 2026-09-28 says 7 terminal apps and 5 headless backends support it, including foot-adjacent and WezTerm-class projects; the contour write-up (undated) lists foot, WezTerm, iTerm2, kitty as supporting and VTE as not yet. Sources: https://terminfo-dev.pages.dev/modes/decset-2026-synchronized-output (read 2026-12-01); https://github.com/contour-terminal/vt-extensions/blob/master/synchronized-output.md (read 2026-12-01).
  - Kitty keyboard protocol: enable/query by `CSI = flags ; mode u`, push `CSI > flags u`, pop `CSI < number u`, query `CSI ? u`. Flags: disambiguate (1), report event types (2), alternate keys (4), all keys as escapes (8), associated text (16). Reason given: the legacy encoding cannot tell a lone Esc from a sequence start and cannot separate press, repeat and release. Source: https://sw.kovidgoyal.net/kitty/keyboard-protocol/ (read 2026-12-01).
  - 24-bit colour: not checked in a source this session (unverified in this file).

## 5. Pseudo-terminals

- **What a pty pair provides (man page pty(7)):** a pair of virtual character devices with a master and a slave end; the slave behaves like a classical terminal; data moves asynchronously; writing the interrupt character to the master raises SIGINT for the foreground process group on the slave. Device names on Linux: /dev/ptmx (master clone) and /dev/pts/* (slaves). Source: https://man7.org/linux/man-pages/man7/pty.7.html (read 2026-12-01).
- **Not on that page, so unverified in this session:** the line discipline (termios), TIOCSWINSZ window size, SIGWINCH on resize, controlling terminal setup via setsid, job-control signals SIGTSTP and SIGTTIN. Those are in termios(7), setsid(2) and ioctl_tty(2), which the pty page references but I did not open.
- **What a new OS kernel must provide for a terminal app (derived from the above; treat as a checklist, not sourced fact):** a master/slave pty pair with a clone device; a termios line discipline with canonical and raw modes and echo; window-size storage with an ioctl and a SIGWINCH on change; session and process-group support so Ctrl-C and Ctrl-Z reach the foreground job; pty read/write that does not block the renderer.

## 6. Text: box drawing and fallback

- **Procedural box drawing:** kitty draws all box-drawing characters in code, not from the font, so they align with cell edges and the font's own glyphs are ignored. Source: https://github.com/kovidgoyal/kitty/discussions/3972 (read 2026-12-01). Ghostty's box-drawing code is said to be based on logic from kitty and foot (its source, read 2026-12-01: https://git.uoc.run.place/Applied-Software/ghostty/src/commit/f92f5f7cfd6ff8ba72939f4f7562cc390ef9b037/src/font/sprite/Box.zig, a mirror; unverified against the upstream repo).
- **Why:** glyph outlines from fonts rarely fill the cell exactly, so lines break or gap between rows and columns. Drawing them as cell-exact geometry avoids that.
- **Glyph fallback for missing characters:** the kitty discussion shows that the terminal chooses a font per code point; the mechanism beyond that is unverified in this session.
- **Block elements (U+2580 to U+259F):** treated the same way as box drawing in the Ghostty source above; the kitty source, which I did not open, is the primary reference.

## Open items (not confirmed)

- foot per-line scrollback bytes, idle RSS, pixman and damage details: read the foot source (grid and render code).
- Typometer figures for a 2023 to 2026 run on the same machine: not found.
- vtebench per-terminal numbers: not found in an opened source.
- Double vs triple buffering latency numbers: not found.

## Sources

- https://danluu.com/term-latency/ (read 2026-12-01)
- https://anarc.at/blog/2018-05-04-terminal-emulators-2/ (read 2026-12-01)
- https://lwn.net/Articles/751763/ (search result only, read 2026-12-01)
- https://lwn.net/Articles/752057/ (search result only, read 2026-12-01)
- https://sw.kovidgoyal.net/kitty/performance/ (read 2026-12-01)
- https://sw.kovidgoyal.net/kitty/keyboard-protocol/ (read 2026-12-01)
- https://github.com/kovidgoyal/kitty/discussions/3972 (read 2026-12-01)
- https://man.archlinux.org/man/alacritty.5 (read 2026-12-01)
- https://docs.rs/crate/alacritty/0.13.2/source/CHANGELOG.md (read 2026-12-01)
- https://linuxlinks.com/essential-system-tools-alacritty-hardware-accelerated-terminal-emulator (read 2026-12-01)
- https://man.archlinux.org/man/foot.ini.5.en (read 2026-12-01)
- https://manpages.debian.org/unstable/foot/foot.1.en.html (read 2026-12-01)
- https://codeberg.org/dnkl/foot (search only, read 2026-12-01)
- https://docs.rs/crate/alacritty/0.17.0/source/src/renderer/text/atlas.rs (read 2026-12-01)
- https://docs.rs/crate/alacritty/0.17.0/source/src/display/damage.rs (read 2026-12-01)
- https://github.com/alacritty/alacritty/pull/5863 (search result only, read 2026-12-01)
- https://github.com/jwilm/vtebench (read 2026-12-01)
- https://vt100.net/emu/dec_ansi_parser (read 2026-12-01)
- https://docs.rs/crate/vtparser (search only, read 2026-12-01)
- https://sources.debian.org/src/xterm/407-1/ctlseqs.txt (search only, read 2026-12-01)
- https://man.archlinux.org/man/extra/foot/foot-ctlseqs.7.en (search only, read 2026-12-01)
- https://terminfo-dev.pages.dev/modes/decset-2026-synchronized-output (read 2026-12-01)
- https://github.com/contour-terminal/vt-extensions/blob/master/synchronized-output.md (search only, read 2026-12-01)
- https://man7.org/linux/man-pages/man7/pty.7.html (read 2026-12-01)
