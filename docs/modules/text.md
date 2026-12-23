# c2o-text: the text library (G7)

Reads fonts and gives glyphs to `c2o-gfx`. Built in steps
([decision 029](../decisions/029-text-library.md)); nothing on screen uses it
yet.

## What works (T1)
- Open a TrueType font or one of a collection: `txt_font_open`.
- Characters to glyphs: `txt_glyph_index` (0 is the "missing" glyph).
- Advance widths and vertical metrics in font units.
- A glyph's outline as a `gfx_path`, scaled and placed: `txt_glyph_outline`;
  fill it with `GFX_NONZERO`.

## Files
| File | What |
|---|---|
| `user/lib/text/text.h` | The API and its limits. |
| `user/lib/text/font.c` | The font reader. |
| `mk/text.mk` | `make -f mk/text.mk test-text`: host tests and the freestanding check; also part of `make test-host`. |
| `tests/host/text/font_build.h` | Builds small fonts in memory for the tests. |
| `tests/host/text/test_text_font.c` | The rules, truncations, refusals and the fuzz. |

## Limits
- TrueType outlines only; no CFF, no hinting, no colour glyphs.
- No kerning, ligatures, line breaking or right-to-left text yet (T3-T5).
- A variable font draws its default instance until T2.
- The fonts themselves aren't in the repository yet.
