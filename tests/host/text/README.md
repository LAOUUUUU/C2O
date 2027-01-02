# tests/host/text/

Host tests for c2o-text ([user/lib/text/](../../../user/lib/text/README.md)).
Built and run by [mk/text.mk](../../../mk/README.md), with the same
`CHECK` macros as the other host tests, under ASan/UBSan.

- `make -f mk/text.mk test-text`: the test programs, then the freestanding
  check.
- `make -f mk/text.mk test-text-fonts FONT_DIR=<dir>`: real variable fonts,
  which are not in the repository (`inter/InterVariable.ttf` and
  `jetbrains/JetBrainsMono[wght].ttf`). With `STATIC_DIR=<dir>`, the static
  JetBrains Mono files too, to compare instances with them.
- `make -f mk/ucd.mk test-ucd`: the Unicode tests and the freestanding check;
  with `UCD_DIR=<folder of Unicode 18.0.0 files>`, Unicode's conformance
  tests too.

## Files
| File | What |
|---|---|
| [font_build.h](font_build.h) | Builds small TrueType fonts in memory: simple glyphs, short or long `loca`, an optional `OS/2`. |
| [font_var_build.h](font_var_build.h) | Adds `fvar`, `avar`, `gvar` (with packed points and deltas), `HVAR` and `MVAR` to them. |
| [font_layout_build.h](font_layout_build.h) | Adds `GSUB`, `GPOS` and `GDEF` to them, from tables written as trees of nodes. |
| [layout_fonts.h](layout_fonts.h) | The layout tests' fonts: block glyphs with advances that give whole numbers, ligatures and a kern when asked. |
| [test_text_font.c](test_text_font.c) | `font.c`: the file and table rules, collections, metrics, both `cmap` formats and the choice between them, simple and composite glyphs as exact path points, the limits, refused allocations, cut tables and glyphs, a filled glyph's coverage, every truncation of a font and 320,000 mutated fonts. |
| [test_text_var.c](test_text_var.c) | `var.c` and the varied outlines: normalising and `avar`, regions, packed numbers, inferred deltas, composites, `HVAR`, `MVAR`, the default instance, broken headers and glyph data, the work limit, refused allocations, every table cut short and 320,000 mutated variable fonts. |
| [test_text_shape.c](test_text_shape.c) | `otl.c` and `shape.c`: every lookup type, format and flag with exact glyphs and positions, features, scripts and languages, clusters, right to left, capacity and limits, cut tables and 320,000 mutated fonts with random text. |
| [test_text_layout.c](test_text_layout.c) | `layout.c` and `hit.c` with lines and places worked out by hand: wrapping, hanging spaces, hard breaks, long words, alignment, tabs, fallback, styles, ligatures and kerning at line ends, both directions, ellipsis, hit testing, caret, selection, arguments, refused allocations. |
| [test_text_layout_model.c](test_text_layout_model.c) | Random paragraphs against a slow, simple model: line breaking from scratch, its own reordering, placing, hit testing, caret and selection. |
| [test_text_draw.c](test_text_draw.c) | The cache against a model, drawing against filling the outlines, golden frames at five sizes (`TXT_WRITE_PPM=<dir>` writes them), clips, big glyphs, the draw limits, refused allocations. |
| [test_text_fuzz.c](test_text_fuzz.c) | Random bytes and characters, styles, spans, widths and limits, damaged and variable fonts, clipped draws, a refusing allocator. |
| [test_text_bounds.c](test_text_bounds.c) | The work and memory bounds on hostile paragraphs (`test_text_bounds 1048576` for the largest). |
| [mutate_layout.py](mutate_layout.py) | T6 mutation checks: 125 mutants of `layout.c`, `hit.c`, `draw.c` and `font.c`'s count of what reading a glyph takes, one at a time on a scratch copy (`nice -n 15 python3 -I tests/host/text/mutate_layout.py <dir>`); about half an hour. 123 caught, 2 equivalent (a `>` for `>=` behind the 1 px slack, selection by overlap or containment on whole clusters). |
| [test_text_fonts.c](test_text_fonts.c) | Real fonts: every glyph at several places, `HVAR` against the phantom points, instances against static fonts; shaping (kerning, figures, code ligatures, accents) with a printed table; layout: measured widths fit, caret round trips, cached drawing against outlines. |
| [ucd_test.h](ucd_test.h) | Helpers shared by the Unicode tests. |
| [test_ucd_utf8.c](test_ucd_utf8.c) | `utf8.c`: strict UTF-8 decoding. |
| [test_ucd_grapheme.c](test_ucd_grapheme.c) | Grapheme clusters and the property tables, by hand. |
| [test_ucd_linebreak.c](test_ucd_linebreak.c) | Line breaking, by hand. |
| [test_ucd_bidi.c](test_ucd_bidi.c) | The bidirectional algorithm on cases worked out by hand. |
| [fuzz_ucd.c](fuzz_ucd.c) | Random bytes and code points through the decoder, the cluster walker, the line breaker and the bidirectional algorithm. |
| [conform_ucd.c](conform_ucd.c) | Unicode's conformance tests for line breaking, grapheme clusters and the bidirectional algorithm. |
