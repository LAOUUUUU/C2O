# user/lib/text/

c2o-text (G7): the text library. Step T1: open a font with TrueType
outlines (also from a collection), map characters to glyphs, read metrics,
and give a glyph's outline as a [c2o-gfx](../gfx/README.md) path. No
kerning, shaping, line breaking or glyph cache yet. It is freestanding
(only `memset`, `memcpy` and c2o-gfx from outside, memory from the path's
allocator), so the same files build for C2O user space and for the host
tests. Rules and tests: [mk/text.mk](../../../mk/README.md),
[tests/host/text/](../../../tests/host/text/README.md). Written from the
OpenType specification.

## Files
| File | What |
|---|---|
| [text.h](text.h) | The public API: open a font, glyph for a character, advance width, outline; errors and limits. |
| [font.c](font.c) | The table directory and collections, `head`, `maxp`, `hhea`, `hmtx`, `OS/2`, `cmap` formats 4 and 12, `loca`, `glyf` simple and composite glyphs, checked as untrusted input. |

## What is not read
Fonts with CFF outlines (`OTTO`) and composites that place a part by
matching points give `TXT_EUNSUPPORTED`. A `cmap` with no format 4 or 12
Unicode subtable opens, and every character is glyph 0. Checksums and
hinting instructions are ignored.
