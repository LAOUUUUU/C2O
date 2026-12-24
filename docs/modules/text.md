# c2o-text: the text library (G7)

Reads fonts, places glyphs, lays out paragraphs and draws them with `c2o-gfx`.
Built in steps ([decision 029](../decisions/029-text-library.md)); `/bin/textdemo`
shows it on the screen.

## Fonts (T1, T2)
- Open a TrueType font or one of a collection: `txt_font_open`.
- Characters to glyphs: `txt_glyph_index` (0 is the "missing" glyph).
- Advance widths and vertical metrics in font units.
- A glyph's outline as a `gfx_path`, scaled and placed: `txt_glyph_outline`;
  fill it with `GFX_NONZERO`.

## Variable fonts (T2)
- Ask a font what it can do: `txt_axis_count`, `txt_axis_info` (tag, minimum,
  default, maximum).
- Choose a place: `txt_instance_init`, then `txt_instance_set` per axis, for
  example `wght` 650 or `opsz` 24. Values are clamped to the axis.
- Use it: `txt_glyph_outline_at`, `txt_advance_at`, `txt_metrics_at`.
- A `txt_instance` is 32 bytes with no pointer, apart from the font, which
  stays unchanged and shareable. `NULL` or the default instance gives exactly
  the same bits as the T1 calls.
- Read: `fvar`, `avar` version 1, `gvar`, `HVAR` (else the advance comes from
  `gvar`'s phantom points), and `MVAR`'s `hasc`, `hdsc` and `hlgp`. The last
  three change `OS/2`'s sTypo values, so they apply only when the font's line
  metrics are those (`USE_TYPO_METRICS`).
- Advances are rounded to whole font units, halves up.
- Broken data: a bad table header fails `txt_font_open`; a bad glyph fails
  its outline (the path is left alone) and keeps its default advance.

## Shaping (T3)
One run of text in one font, instance, script, language and direction becomes
glyphs with their places. Latin, Greek and Cyrillic.

```c
static txt_plan plan;                 /* about 4 KB, the caller's */
txt_plan_init(&plan, &font, &instance, TXT_TAG('l','a','t','n'), 0, TXT_LTR, NULL, 0);
size_t n, cap = txt_shape_bound(len); /* a capacity that is never too small */
txt_shape(&plan, text, len, glyphs, cap, &n);
```

- **The plan** finds the lookups once: make it when the font, instance,
  script, language, direction or features change, and use it for any number
  of runs.
- **A glyph** has its number, the byte offset of its cluster, x and y advance
  and x and y offset in font units times 64, y upwards. Draw it at the pen
  plus the offset with `txt_glyph_outline_at`, then add the advance to the
  pen. `y_advance` is 0 in horizontal text.
- **Clusters** are grapheme clusters; a ligature joins the ones it covers.
- **On by default:** `ccmp`, `locl`, `rlig`, `liga`, `calt`, `clig`, `kern`,
  `mark`, `mkmk`. Others by tag, for example `tnum`, `zero`, `ss01`, `case`,
  `frac`; a value above 1 picks an alternate.
- **Room:** `glyphs` must hold one glyph per character, and more while the
  font's substitutions grow the run. `TXT_ENOSPACE` gives a capacity that is
  enough.
- **No glyph** for a character gives glyph 0. Default-ignorable characters
  (soft hyphen, joiners, variation selectors, ...) show nothing: the font's
  substitutions see them, then they are dropped.
- **Right to left:** glyphs come in visual order, with mirrored brackets
  (`txt_mirror`). No Arabic joining.
- **Marks** that attach take no advance, whatever their own width says.
- **Read:** `GSUB` types 1 to 8; `GPOS` types 1, 2 and 4 to 9; `GDEF`'s glyph
  classes, mark attachment classes, mark glyph sets and variation store.
- **Not read:** cursive attachment (`GPOS` 3), `FeatureVariations` (neither
  Inter 4.1 nor JetBrains Mono 2.304 has any), device tables for pixel sizes,
  the old `kern` table. The run is shaped alone: no context from around it.
- **Broken data:** a layout subtable that reads outside its table, or names a
  glyph the font doesn't have, changes nothing. The text is still shaped.
- **Bounds:** see `TXT_MAX_*` and `TXT_WORK_*` in `text.h`. Lookups get
  65,536 steps and 4,096 per character; they include reading a variation
  store's region lists for `GPOS` values. A run that uses them up keeps the
  glyphs it has; the remaining lookups are left out, without an error. A
  variable font's advances get 4,194,304 and 4,096 per character of their
  own; past that, glyphs keep their default advance. Within a layout all of
  these also come out of the layout's one budget (below). One `txt_advance_at`,
  outline or `txt_metrics_at` call is bounded by itself: a store lookup reads
  at most 65,535 regions of 16 axes.

## Unicode text (T4)
- `txt_utf8_next`: strict UTF-8, one code point at a time.
- `txt_next_grapheme`: where the next user-visible character ends (emoji
  sequences, accents, conjuncts, flags).
- `txt_linebreaks`: for every byte, whether a line may or must end there.
- `txt_ucd_props`, `txt_mirror`, `txt_bracket`: the properties behind them.
- Right-to-left text (T5, `bidi.h`): `txt_bidi_paragraph`, then
  `txt_bidi_levels` once per paragraph, then `txt_bidi_line` for each line's
  runs from left to right. In a run with an odd level draw from the end, and
  mirror brackets with `txt_mirror`.
- New Unicode version: `make ucd-tables UCD_DIR=<folder>`, then
  `make test-ucd UCD_DIR=<folder>`.

## Layout (T6, `layout.h`)

```c
txt_style style = { .font = &inter, .size = TXT_PX(13), .weight = 0, .colour = 0 };
txt_paragraph p = { .text = text, .len = len, .styles = &style, .nstyles = 1,
                    .fallback = fallbacks, .nfallback = 1, .direction = TXT_DIR_AUTO,
                    .width = TXT_PX(400), .wrap = 1, .ellipsis = 1, .max_lines = 2 };
txt_layout l;
txt_layout_make(&l, &p, &allocator);      /* lines, runs, placed glyphs */
txt_layout_draw(&l, &cache, &canvas, x, y, palette, ncolours);
txt_position at = txt_layout_hit(&l, mouse_x, mouse_y);
txt_layout_caret(&l, at, &caret);
size_t n = txt_layout_select(&l, from, to, boxes, room);
txt_layout_free(&l);
```

All positions, sizes and widths are in 1/64 px, from the layout's top left
corner, y downwards. The text is read by `txt_layout_make` only: the layout
keeps a bit per byte for the clusters, what shows and the breaks.

Every font `txt_font_open` opens has an id of its own, never used again in
the process (the library's one writable global, counted atomically). The
glyph cache tells fonts apart by it.

**What goes in**
- **Styles** (up to 32): font, size, weight (`wght`), optical size (`opsz`,
  by default the size in px), colour index and OpenType features. **Spans** say
  which bytes have which style; a cluster takes the style of its first byte.
  A change of style ends a piece, so there is no kerning or ligature across it,
  a change of colour included.
- **Fallback fonts** (up to 4): a cluster takes the first font of the chain
  (the style's own, then these) that has all of its visible characters, else
  the first that has the first one, else the style's font and its missing
  glyph.

**The rules**
- **Order:** the text is split into UAX #9 paragraphs, each with its own
  direction. Pieces of one style, font, script (Latin, Greek, Cyrillic, Hebrew,
  Arabic), level and kind are shaped; brackets are mirrored in right-to-left
  pieces; each line is reordered by rules L1 and L2.
- **Line breaking:** a line takes as much as fits, ending at a UAX #14
  opportunity. Spaces at its end hang: they don't count and are placed past
  the edge. A word longer than the line is cut between grapheme clusters. A
  cluster wider than the line gets a line of its own, with what follows it
  without adding width. Every line is shaped alone, so a ligature or a kern
  never reaches across two lines, and **what fits is decided by the line as
  shaped alone**: the widths found when the paragraph was shaped once pick a
  candidate (with 1 px of slack), and it is made shorter while it is too wide
  (at most 8 times). With a font made to give very different widths alone
  and in the paragraph, a line can end up wider than the width.
- **Pieces:** at most about 1 KiB is shaped at a time (`TXT_ITEM_BYTES`,
  split after a space, or at 2 KiB without one), so there is no kern or
  ligature across those points.
- **So a measured width fits:** text laid out again at the width it was
  measured with stays on one line (tested with Inter and JetBrains Mono).
- **Hard breaks:** LF, CR LF, VT, FF, NEL, U+2028, U+2029 and the separators
  U+001C to U+001E. A text that ends with one has an empty last line. Empty
  text is one empty line.
- **Tabs** go to the next stop, counted from the line's start in the text's
  order (from the right in a right-to-left paragraph). By default every 8
  spaces of the first style. A stop closer than half such a space is passed
  over (also for a width the program gives), so a text that ends a hair
  before a stop doesn't get a tab of nothing.
- **Ellipsis:** with `ellipsis`, the last line allowed by `max_lines` when
  text is left out, and without `wrap` every line wider than the width, ends
  with U+2026 (else `...`, else the missing glyph) in the style of the last
  cluster with a width before it (else the line's first), after as many
  clusters as fit; no space stays before it. Its width changes with that
  style, so every possible end is judged with the ellipsis it would get, and
  the longest that fits wins, also past one where a bigger ellipsis didn't
  fit. In a right-to-left paragraph it is on the left.
- **Alignment:** start, end or centre, within the width, or within the widest
  line when there is none. A line wider than the width starts at its start edge.
- **Line height:** the largest ascent, descent and line gap of the style at
  the line's start and of the fonts on it, ascent and descent rounded up to
  whole px, so baselines are whole pixels. Half the gap is above the text.

**Results:** `txt_line` (bytes, content end, x, width, top, baseline, height,
direction, ellipsis), `txt_run` (one face and direction, left to right, with
the box its glyphs' outlines cover and how far any one reaches from its
origin), `txt_placed` (glyph, cluster, pen position and origin). `truncated`
says text was left out or cut.

**Ink bounds** come from the outlines themselves, read once per face and
glyph while laying out (a font's own boxes can't be trusted, and variations
move points past them). They have two budgets of their own, each 4,194,304
and 64 per byte: one for variation steps, and one for reading (points,
contours and components, at least 1 a glyph, also for one that draws nothing
or can't be drawn). Past either a run is never culled.

**Hit testing, caret, selection** work on grapheme clusters; a ligature's room
is shared between its clusters. A position is a byte offset and which side it
belongs to (`upstream`): at a line wrap, or where the direction changes, one
offset has two places. Characters that show nothing take no width. A selection
gives one rectangle per continuous stretch of each line, so a range across a
change of direction gives several.

## Glyph cache and drawing (T6)
- `txt_cache_init(&cache, &allocator, limit)`: masks of 8-bit coverage, keyed
  by font, instance, size, glyph and horizontal quarter pixel. The least
  recently used go first, **never one the current draw has used**: when they
  don't all fit, the rest are drawn without being kept.
- Glyphs whose mask would be more than 256 px wide or high are drawn anew
  each time, in 256 px pieces cut from the glyph's own box, so a clipped draw
  gives exactly the pixels of a whole one. (One reaching past 32,768 px is
  filled straight into the canvas.)
- `txt_layout_draw` honours the canvas's clip and mask and not its matrix;
  glyphs sit on whole pixels vertically and quarter pixels horizontally.
  Runs and glyphs whose ink bounds miss the clip are skipped, so a partial
  redraw is exactly that part of a whole one.
- `txt_cache_drop_font` gives a closing font's room back; `txt_cache_clear`
  drops everything. A font opened later has a new id, so masks left behind
  are never used for it.

## Layout's bounds
- **Text:** at most 1 MiB; output glyphs at most 4 a byte and 64 more
  (`TXT_ELIMIT`).
- **Work:** the shaper is given at most 5 bytes a byte of text and 4 KiB more
  (usually 2), and all its calls share one budget of 8,388,608 steps and
  4,096 per byte, lookups and variable advances together; advances found are
  remembered. Past it, lookups are left out and advances are the defaults
  (real fonts use at most 15 % of it, a line a letter). Everything else is
  linear. Queries are linear in the lines they look at.
- **Memory:** at its peak, at most 512 bytes a byte of text and 8 MiB more
  (measured on hostile paragraphs of 1 MiB: 6 to 160 bytes a byte, the most
  for a text of line breaks).
- **A draw:** at most 16,384 outlines not in the cache and 4,194,304 of their
  points (what reading one takes, or what its path holds if that is more, and
  the path again for each piece of a big glyph), 67,108,864 variation steps,
  and 134 million pixels of glyphs on the clip, kept masks included (16 full
  4K screens); past that, `TXT_ELIMIT` and the rest is left out.
- **The cache:** its limit, plus about 170 KB for the table and the scratch
  canvas.
- **Positions** saturate at about 16 million px.

## Speed and memory (M3, Inter 4.1 and JetBrains Mono 2.304)
The demo page at 1280x800 (23 paragraphs, 1,510 glyphs):

| | Layout | Draw, empty cache | Draw again |
|---|---|---|---|
| C2O under Apple's hypervisor | 4.6 ms | 5.8 ms | 3.0 ms |
| C2O under emulation (TCG) | 66 ms | 73 ms | 25 ms |
| The same code on the host (`-O2`) | 4.3 ms | 4.0 ms | 2.2 ms |

The glyph cache held 637 masks in 138 KB and the 23 layouts 73 KB;
`textdemo` had 264 more pages in memory after layout and drawing (1.0 MiB),
468 in all. Single runs under C2O; the host row is the middle of three, from
`TEXTDEMO_BENCH=1` with `textdemo_replay` built with `-O2`. Drawing includes
clearing the screen.

## Files
| File | What |
|---|---|
| `user/lib/text/text.h` | The API and its limits. |
| `user/lib/text/font.c` | The font reader and glyph outlines. |
| `user/lib/text/var.c` | Variable fonts: axes, regions, packed deltas. |
| `user/lib/text/otl.c` | What `GSUB`, `GPOS` and `GDEF` share, and the plan. |
| `user/lib/text/shape.c` | Shaping: the lookups and attachment. |
| `user/lib/text/internal.h` | What the files share. |
| `user/lib/text/layout.h` | T6's API: layout, hit testing, selection, cache, drawing, and their limits. |
| `user/lib/text/layout.c` | Paragraphs, items, line breaking, placing, alignment, the ellipsis. |
| `user/lib/text/hit.c` | Hit testing, the caret, selection rectangles. |
| `user/lib/text/draw.c` | The glyph cache and drawing. |
| `user/lib/text/ucd.h`, `utf8.c`, `grapheme.c`, `linebreak.c`, `bidi.h`, `bidi.c` | Unicode text: API and rules. |
| `user/lib/text/ucd_tables.c`, `UNICODE-LICENSE.txt` | Generated by `tools/mkucd.py`; Unicode's data and its licence. |
| `mk/ucd.mk` | `make -f mk/ucd.mk test-ucd`: its tests; Unicode's own test files with `UCD_DIR`. |
| `mk/text.mk` | `make -f mk/text.mk test-text`: host tests and the freestanding check; also part of `make test-host`. |
| `tests/host/text/font_build.h` | Builds small fonts in memory for the tests. |
| `tests/host/text/test_text_font.c` | The rules, truncations, refusals and the fuzz. |
| `tests/host/text/font_var_build.h` | Adds variation tables to those fonts. |
| `tests/host/text/test_text_var.c` | The same for variable fonts, with numbers worked out by hand. |
| `tests/host/text/font_layout_build.h` | Adds `GSUB`, `GPOS` and `GDEF` to them. |
| `tests/host/text/test_text_shape.c` | Shaping, with glyphs and positions worked out by hand. |
| `tests/host/text/layout_fonts.h` | The layout tests' fonts, built in memory. |
| `tests/host/text/test_text_layout.c` | Layout, hit testing and selection with numbers worked out by hand. |
| `tests/host/text/test_text_layout_model.c` | Random paragraphs against a slow, simple model. |
| `tests/host/text/test_text_draw.c` | The cache against a model, drawing against outlines, golden frames. |
| `tests/host/text/test_text_fuzz.c` | Random text, styles, widths and damaged fonts. |
| `tests/host/text/test_text_bounds.c` | The work and memory bounds on hostile paragraphs. |
| `tests/host/text/mutate_layout.py` | Mutation checks of `layout.c`, `hit.c` and `draw.c` on a scratch copy. |
| `tests/host/text/test_text_fonts.c` | Real fonts: `make test-text-fonts FONT_DIR=<dir> [STATIC_DIR=<dir>]`, not part of `test-host`. |
| `user/textdemo.c`, `user/textdemo_core.c` | `/bin/textdemo`; see [user/README.md](../../user/README.md). |
| `mk/textdemo.mk`, `tests/host/g7/`, `tests/boot/g7/`, `tests/boot/cases.d/g7.sh` | The demo's build (`FONT_DIR`), host replay, goldens and boot cases. |

## Limits
- TrueType outlines only; no CFF, no hinting, no colour glyphs.
- Layout: no justification, no vertical text, no hyphenation; no line spacing
  or letter spacing settings; each layout makes its own shaping plans and
  reads outlines for its ink bounds.
- No scripts that need reordering or joining of letters (Indic, Arabic; a
  later pack): Arabic is put in order (T5), but its letters stay separate.
- Line breaking has no dictionaries: Thai, Lao and Khmer break only at
  spaces and marks.
- At most 16 axes. A font with more draws its default instance only.
- Variation work on one glyph is bounded (`TXT_MAX_VAR_WORK`): points looked
  at or listed by the tuples that apply, all components together.
- `cvar` (hinting), `VVAR` (vertical text), `STAT`, named instances and
  `avar` version 2 are not read.
- The fonts themselves aren't in the repository yet: `make FONT_DIR=<dir>`
  packs local copies into `/share/fonts`.
