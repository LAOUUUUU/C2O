# 029: c2o-text, our own text library, in steps

**Date:** 2026-12-23 · **Status:** accepted (G7; steps T1 and T2 built)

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

## T2 as built (2026-12-23)
- **The font stays immutable.** The chosen place is a separate `txt_instance`
  of 16 normalised numbers, passed to `txt_glyph_outline_at`,
  `txt_advance_at` and `txt_metrics_at`. It holds no pointer, so
  `txt_instance_set` takes the font too. The default instance skips the
  variation tables, so it is T1's output bit for bit.
- **Integer arithmetic.** Normalising is 16.16 then 2.14 as the specification
  says; region scalars are 16.16; moves are summed in units of 1/2^32 and
  saturate at 2^28 font units. Nothing is rounded until a coordinate becomes a
  float, or an advance a whole unit.
- **Work bound.** A glyph can have 4095 tuples and each can cover every point,
  so the tuples that apply may look at or list `TXT_MAX_VAR_WORK` (2^22)
  points in all, for one glyph with its components. Past it: `TXT_ELIMIT`.
  Inter's and JetBrains Mono's glyphs stay far below it.
- **No memory for advances.** Point lists and deltas are read as streams; only
  outlines need scratch arrays, from the path's allocator.
- **`HVAR` wins over the phantom points**, also for a composite with
  `USE_MY_METRICS`, as the specification says. Without `HVAR` such a composite
  takes the component's phantom points. In Inter 4.1 the two disagree for two
  glyphs, by up to 317 units: the font's data, not the reader.
- **`MVAR` only with `USE_TYPO_METRICS`.** Its tags name `OS/2`'s sTypo
  values; `hhea`'s ascender, descender and line gap have none.
- **Versions.** A variation table of an unknown major version is not used; a
  known one with a broken header makes the font bad.
- **Tests:** `test_text_var`, 2,540 checks in about 1.3 s: every rule with
  exact numbers, every table cut at every length, a refusing allocator and
  320,000 mutated variable fonts at random places, under ASan and UBSan.
- **Real fonts:** every glyph of Inter 4.1 (16 places) and JetBrains Mono
  2.304 (4 places) outlines with no error, and `HVAR` agrees with the phantom
  points within one unit of rounding (except the two glyphs above).
- **Against static fonts:** JetBrains Mono at eight weights against its static
  files, 1,363 glyphs each: every advance equal. Where a glyph has the same
  points, they are within 0.5 units at weights 100 and 800, 0 at 400, and
  1.45 between, since both fonts round their numbers and composites round
  twice. Glyphs with other points (the static fonts have overlaps removed)
  differ, filled at one pixel per unit, by at most 2 peels of the difference:
  slivers where a curve was split.
- **Mutation checks:** 72 mutants, 70 caught, 2 equivalent (one was a line of
  dead code, now removed).
- **Review:** a second model read every bound and the arithmetic limits;
  nothing to fix.

## T4 as built (2026-12-23)
Built before T2 and T3: it needs no font.
- **UTF-8 in, byte offsets out.** Bad bytes become U+FFFD and always advance.
- **`txt_next_grapheme`** (UAX #29) and **`txt_linebreaks`** (UAX #14), the
  default rules of Unicode 18.0.0 with nothing tailored. One pass, no memory:
  what a rule remembers is a few bytes of state, and it looks at most three
  units ahead.
- **Tables** made by `tools/mkucd.py` from Unicode's files (46,084 bytes: two
  stages, blocks of 128). They already hold what the bidi step needs. The
  generated file and `UNICODE-LICENSE.txt` carry Unicode's notice.
- **Tests:** all 19,346 lines of LineBreakTest.txt and all 853 of
  GraphemeBreakTest.txt (`make test-ucd UCD_DIR=...`; the files aren't
  committed), 202 hand-written checks and a fuzz in `make test-host`. 40
  mutants, all caught; two redundant conditions were removed on the way.
  A second model read the code; nothing to fix.

## T5 as built (2026-12-23)
- **`bidi.h`:** split into paragraphs, resolve levels once per paragraph, then
  ask for the visual runs of each line. `txt_bidi_is_ltr` answers "nothing to
  reorder" for plain left-to-right text without any memory.
- **Memory** is the caller's: one byte of levels per byte of text, and six of
  work space that is free again afterwards. The two stacks are fixed (126
  levels, 63 brackets), as the annex limits them.
- **Linear time**, also for hostile text: isolates are jumped over through a
  stored link, and what a bracket pair encloses is gathered on the way, never
  read again.
- **Our choices** where the annex is silent: characters it removes take the
  level of the one before; CR LF is one paragraph end. A mark after an isolate
  takes the isolate's type instead of ON, which gives the same levels.
- **Tests:** all 490,846 lines of BidiTest.txt (770,241 cases) and all 91,707
  of BidiCharacterTest.txt, 137 hand-written checks, and a fuzz with 1 MB
  hostile texts. Parts of lines are checked only against a second, simple
  version of our own. 69 mutants, 67 caught, 2 equivalent.
- **Review:** a second model read the code; nothing to fix.
