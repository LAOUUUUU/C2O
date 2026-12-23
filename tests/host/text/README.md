# tests/host/text/

Host tests for c2o-text ([user/lib/text/](../../../user/lib/text/README.md)).
Built and run by [mk/text.mk](../../../mk/README.md), with the same
`CHECK` macros as the other host tests, under ASan/UBSan.

- `make -f mk/text.mk test-text`: the test program, then the freestanding
  check.

## Files
| File | What |
|---|---|
| [font_build.h](font_build.h) | Builds small TrueType fonts in memory: simple glyphs, short or long `loca`, an optional `OS/2`. |
| [test_text_font.c](test_text_font.c) | `font.c`: the file and table rules, collections, metrics, both `cmap` formats and the choice between them, simple and composite glyphs as exact path points, the limits, refused allocations, cut tables and glyphs, a filled glyph's coverage, every truncation of a font and 320,000 mutated fonts. |
