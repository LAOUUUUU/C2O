# 029: c2o-text, our own text library, in steps

**Date:** 2026-12-23 · **Status:** accepted (G7; step T1 built)

## Decision
- **One freestanding C library, `user/lib/text/`,** next to `c2o-gfx`: it
  reads fonts and gives outlines as `gfx_path`; `c2o-gfx` fills them. There is
  no second rasteriser. As the desktop plan says, all of it is our own code.
- **TrueType outlines only** for now. Inter and JetBrains Mono have them; a
  CFF font is refused with its own error (`TXT_EUNSUPPORTED`).
- **A font is untrusted.** Opening checks that every table is inside the file
  and long enough; everything else is checked where it is read. Work on one
  glyph is bounded: 8 levels of composites, 256 components, 65,536 points.
- **Checksums aren't checked:** they protect against accidents, not attacks,
  and the bounds checks stand without them.
- **A `txt_font` points into the caller's bytes** and never changes after it
  is opened, so threads and processes can share one mapped font.
- **An error leaves the caller's path as it was.**
- **No hinting.** Font programs aren't run: they are a second interpreter for
  hostile input, and coverage in linear light at our sizes doesn't need them.
- **Steps** T1 to T6: [research/g7-text/RESEARCH.md](../../research/g7-text/RESEARCH.md).

## T1 as built (2026-12-23)
- `font.c`: the table directory and collections, `head`, `maxp`, `hhea`,
  `hmtx`, `OS/2`, `cmap` formats 4 and 12, `loca`, `glyf` with composites.
- **Tests:** `test_text_font`, 55,539 checks in about a second: every rule on
  fonts built in memory, every truncation, a refusing allocator at each step,
  320,000 mutated fonts with every glyph outlined, all under ASan and UBSan.
- **Real fonts, by hand:** all 2,937 glyphs of Inter 4.1's variable font (its
  default instance) and all 1,743 of JetBrains Mono 2.304 give outlines with
  no error, 9 ms for both on the M3 with sanitizers on. Latin, Greek,
  Cyrillic, Vietnamese and box drawing looked right.
- **Review:** a second model read every bounds check; nothing to fix.
- **Mutation checks:** 42 mutants, 41 caught, 1 equivalent.
- **Not read:** glyphs placed by matching points (refused), format 4 subtables
  whose length field overflowed (ignored).
