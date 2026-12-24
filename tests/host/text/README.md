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

## Files
| File | What |
|---|---|
| [font_build.h](font_build.h) | Builds small TrueType fonts in memory: simple glyphs, short or long `loca`, an optional `OS/2`. |
| [font_var_build.h](font_var_build.h) | Adds `fvar`, `avar`, `gvar` (with packed points and deltas), `HVAR` and `MVAR` to them. |
| [font_layout_build.h](font_layout_build.h) | Adds `GSUB`, `GPOS` and `GDEF` to them, from tables written as trees of nodes. |
| [test_text_font.c](test_text_font.c) | `font.c`: the file and table rules, collections, metrics, both `cmap` formats and the choice between them, simple and composite glyphs as exact path points, the limits, refused allocations, cut tables and glyphs, a filled glyph's coverage, every truncation of a font and 320,000 mutated fonts. |
| [test_text_var.c](test_text_var.c) | `var.c` and the varied outlines: normalising and `avar`, regions, packed numbers, inferred deltas, composites, `HVAR`, `MVAR`, the default instance, broken headers and glyph data, the work limit, refused allocations, every table cut short and 320,000 mutated variable fonts. |
| [test_text_shape.c](test_text_shape.c) | `otl.c` and `shape.c`: every lookup type, format and flag with exact glyphs and positions, features, scripts and languages, clusters, right to left, capacity and limits, cut tables and 320,000 mutated fonts with random text. |
| [test_text_fonts.c](test_text_fonts.c) | Real fonts: every glyph at several places, `HVAR` against the phantom points, instances against static fonts; shaping (kerning, figures, code ligatures, accents) with a printed table. |
