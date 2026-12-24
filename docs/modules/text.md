# c2o-text: the text library (G7)

Reads fonts, places glyphs and gives their outlines to `c2o-gfx`. Built in steps
([decision 029](../decisions/029-text-library.md)); nothing on screen uses it
yet.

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
  own; past that, glyphs keep their default advance. One `txt_advance_at`,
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

## Files
| File | What |
|---|---|
| `user/lib/text/text.h` | The API and its limits. |
| `user/lib/text/font.c` | The font reader and glyph outlines. |
| `user/lib/text/var.c` | Variable fonts: axes, regions, packed deltas. |
| `user/lib/text/otl.c` | What `GSUB`, `GPOS` and `GDEF` share, and the plan. |
| `user/lib/text/shape.c` | Shaping: the lookups and attachment. |
| `user/lib/text/internal.h` | What the files share. |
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
| `tests/host/text/test_text_fonts.c` | Real fonts: `make test-text-fonts FONT_DIR=<dir> [STATIC_DIR=<dir>]`, not part of `test-host`. |

## Limits
- TrueType outlines only; no CFF, no hinting, no colour glyphs.
- No scripts that need reordering or joining of letters (Indic, Arabic; a
  later pack): Arabic is put in order (T5), but its letters stay separate.
- Line breaking has no dictionaries: Thai, Lao and Khmer break only at
  spaces and marks.
- At most 16 axes. A font with more draws its default instance only.
- Variation work on one glyph is bounded (`TXT_MAX_VAR_WORK`): points looked
  at or listed by the tuples that apply, all components together.
- `cvar` (hinting), `VVAR` (vertical text), `STAT`, named instances and
  `avar` version 2 are not read.
- The fonts themselves aren't in the repository yet.
