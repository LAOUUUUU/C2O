# 029: c2o-text, our own text library, in steps

**Date:** 2026-12-23 · **Status:** accepted (G7; steps T1 to T6 built)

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

## T3 as built (2026-12-23)
- **A plan, then runs.** `txt_plan_init` finds the lookups of a script,
  language and feature set into 4 KB of the caller's; `txt_shape` reads only
  that. Features apply to the whole run: there are no per-glyph masks yet, so
  turning `frac` on affects every digit of the run.
- **No memory.** Glyphs live in the caller's array, which holds a gap where
  the last edit was, so a run that grows or shrinks stays linear. The notes a
  glyph needs are members of `txt_glyph`. Shaping uses about 4 KB of stack.
- **Contexts without recursion:** a fixed stack of 6 matched contexts.
- **Limits.** 4 glyphs per character and 64 more (real fonts decompose a
  letter into two or three); 6 nested contexts and 64 input glyphs (far above
  what the two fonts use); a mark's base at most 256 glyphs back, so a long
  pile of accents can't cost the square of its length; 512 lookups per table
  (JetBrains Mono uses 157); 65,536 + 4,096 steps per character for a run.
  Inter takes about 114 steps a byte of mixed text, JetBrains Mono about 313.
  Work never fails a run: what is left undone stays undone.
- **Variation data is paid for too.** A delta set may list 65,535 regions, so
  a store lookup costs regions times axes, charged before the loop: to the
  run's steps for `GPOS` values and anchors, and for advances to an allowance
  of their own, so that a hostile `GPOS` can't take the widths away (and the
  reverse). Region scalars aren't remembered between lookups: it isn't needed
  for the bound, and the plan stays small.
- **Lookup flags** are applied to the glyphs around the current one, not to
  the current one, as the specification says.
- **Marks that attach lose their advance.** The specification doesn't say so,
  but Inter 4.1 needs it: its combining dot below is 495 units wide.
- **Default-ignorable characters** are dropped after `GSUB`, so kerning
  reaches across a soft hyphen. A soft hyphen still blocks a ligature.
- **Left out:** cursive attachment (nothing in our scripts uses it, and it
  belongs with the Arabic pack), `FeatureVariations` (neither font has it),
  the old `kern` table (both fonts kern in `GPOS` or are monospaced).
  `curs`, `dist`, `rclt` and `rvrn` are not on by default; neither font has
  them. Check them against the feature registry before adding scripts.
- **JetBrains Mono 2.304 has no `www` ligature:** no contextual lookup takes
  `w`.
- **Tests:** `test_text_shape`: every lookup type, format and flag on fonts
  built in memory with exact glyphs and positions, the limits, every layout
  table cut at every length and 320,000 mutated fonts with random text, under
  ASan and UBSan. Real fonts: kerning, accents at three weights and code
  ligatures; values checked against a separate reading of the fonts' tables.
- **Review:** a second model read the code: memory-safe; it found the
  uncharged variation data and a NULL class table read as a table. Both fixed,
  with tests.
- **Mutation checks:** 66 mutants of `otl.c` and `shape.c`, 65 caught, 1
  equivalent; two other equivalent ones pointed at dead code, now removed.
  The tests added for the survivors found one bug: a mark after a ligature's
  last letter didn't note which part it was on.
  After the review, 30 more on the changed parts: 29 caught, 1 that only
  saves time.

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

## T6 as built (2026-12-23)
- **Where:** `layout.h` with `layout.c`, `hit.c` and `draw.c`, next to the
  rest. The environment is c2o-gfx's allocator, as for paths.
- **Lines are shaped alone**, and what fits is decided by that. The paragraph
  is shaped once for an estimate, which picks a candidate line with 1 px of
  slack (so that rounding can never cost a word); the line is then shaped and
  made shorter while it is too wide, at most 8 times and within a budget of 2
  bytes a byte of text and 4 KiB. A step back removes at least one cluster
  with a width, so clusters without one can't use up the steps.
- **The ellipsis is judged per end.** It takes the style before it, so its
  width changes along a line. Every possible end is tried with the ellipsis
  it would get, in one pass, and the longest that fits wins. Measuring again
  with the ellipsis found at a first cut isn't enough: a huge first letter's
  own ellipsis leaves no room at all, and the small one further on is then
  never tried.
- **Reading an outline is paid for**, in the ink bounds and in a draw, also
  when nothing comes out: tens of thousands of one-point contours, or a glyph
  that fails at its end, cost as much as they take to read. It has a count of
  its own, so ordinary text's variation steps and points lose nothing.
- **Reuse over speed:** a line's pieces are shaped again instead of being cut
  out of the paragraph's glyphs: one code path, correct kerning and ligatures
  at both edges, twice the shaping.
- **A change of style ends a piece**, colour included: simpler, and hit
  testing needs no glyph to belong to two styles.
- **Fallback is per cluster** in chain order; spaces take the first font too.
- **Script runs** are found by block ranges for the five scripts that are told
  apart; there is no Script property table.
- **A separator only the bidi rules know** (U+001C to U+001E) also ends a
  line, so that one line is always in one bidi paragraph.
- **The cache keeps what the current draw used** and leaves new glyphs out
  instead. Dropping them would rasterise the same glyphs again and again when
  a page doesn't fit.
- **Positions are 32-bit and saturate**; the fuzzer found an overflow when two
  saturated values were added.
- **The demo's fonts are not committed.** `make FONT_DIR=<dir>` packs them.
  Development builds also carry two small block fonts made by
  `tests/host/g7/mktestfonts.c`, so the boot case needs no download. With
  `FONT_DIR`, the case compares the screen with the host's frame of the real
  fonts.
- **The small-RAM boot cases moved from 9 to 10 MiB:** the initfs is held
  twice and `/bin/textdemo` (160 KiB) didn't fit at 9. With `FONT_DIR` the
  image needs 12 MiB.
- **Tests:** `test_text_layout` (6,601 checks by hand), a slow simple model on
  30,000 random paragraphs (lines, glyph places, hit testing, caret,
  selection), `test_text_draw` (a model of the cache, masks against outlines
  within their 8-bit rounding, golden frames), 12,000 random and damaged
  layouts with clipped draws, and the bounds on 29 hostile paragraphs, all
  under ASan and UBSan. Real fonts: a measured width laid out again stays one
  line, caret round trips. The boot case compares the screen with the host.
- **Found by the tests:** a character that shows nothing took a share of its
  neighbour's width; stepping a line back could stop at a hanging space, or
  use up its steps on clusters without width; two saturated positions added
  together overflowed.
- **Mutation checks:** 125 mutants; 123 caught, 2 equivalent. Dead code they
  showed (two `max_lines` checks, a caret branch, a style override) was
  removed.
- **Review:** an Opus review (11 findings, fixed) and a Sonnet second round (2
  important, 4 minor, fixed).

