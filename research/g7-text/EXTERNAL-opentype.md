# External research: OpenType reader for the C2O text library (G7)
**Date:** 2026-12-23

**Method and limits.** Clean-room: only Microsoft OpenType spec pages, Apple TrueType Reference Manual pages, and font release and licence pages were opened. No source code, no FreeType/HarfBuzz/stb/Skia/fontTools, no GitHub code files, and no font archive was downloaded. Offsets marked "(derived)" were computed by adding the field sizes in the spec tables, because the spec lists fields in order without offsets. All numbers are big-endian.

## Key findings

### 1. Table directory, checksums, collections
- **Offset table header (12 bytes):** `uint32 sfntVersion` @0 (0x00010000 for TrueType outlines, 'OTTO' for CFF); `uint16 numTables` @4; `uint16 searchRange` @6; `uint16 entrySelector` @8; `uint16 rangeShift` @10. (otff)
- **Table record (16 bytes each, from @12):** `Tag tableTag` @0; `uint32 checksum` @4; `Offset32 offset` @8 (from file start); `uint32 length` @12 (real length, no padding). Records are sorted ascending by tag. (otff)
- Every top-level table starts on a 4-byte boundary, padded with zeros. Sub-table offsets are not aligned. (otff)
- **Checksum:** sum the table as uint32 words, zero-padded to 4 bytes. For `head`, set `checksumAdjustment` (head @8) to 0, sum the whole file, then store `0xB1B0AFBA - sum`. To verify `head`, zero that field first. (otff, head)
- **Traps:** do not trust `searchRange`, `entrySelector`, `rangeShift`; derive them from `numTables` (spec advice). Tags `true` and `typ1` are not valid OpenType. Duplicate tags are undefined behaviour. Lower-case tags are reserved by Apple. (otff)
- **TTC/OTC header:** `Tag 'ttcf'` @0; `uint16 major` @4; `uint16 minor` @6; `uint32 numFonts` @8; `Offset32 tableDirectoryOffsets[numFonts]` @12 (from file start). Version 2.0 adds `dsigTag`, `dsigLength`, `dsigOffset` (uint32 each) after the array; all zero if unsigned. Each font has its own table directory; shared tables (glyf, loca, hmtx...) can be referenced by several fonts. The `head.checksumAdjustment` is ignored inside collections. (otff)

### 2. Core tables
**head (54 bytes, derived offsets).** (head)

| Offset | Type | Name | Meaning / rule |
|---|---|---|---|
| 0 | uint16 | majorVersion | 1 |
| 2 | uint16 | minorVersion | 0 |
| 4 | Fixed | fontRevision | Not used by Windows (use name ID 5) |
| 8 | uint32 | checksumAdjustment | See section 1 |
| 12 | uint32 | magicNumber | 0x5F0F3CF5 |
| 16 | uint16 | flags | bit 0 baseline at y=0; bit 1 lsb at x=0 (TrueType); bit 3 integer ppem; bit 5 must be 0; bit 11 lossless compressed; bit 14 last-resort font |
| 18 | uint16 | unitsPerEm | 16 to 16384 |
| 20 | LONGDATETIME | created | int64, seconds since 1904 UTC |
| 28 | LONGDATETIME | modified | same |
| 36, 38, 40, 42 | int16 | xMin, yMin, xMax, yMax | Bounding box over glyphs that have contours only |
| 44 | uint16 | macStyle | bit 0 bold, bit 1 italic; must agree with OS/2 fsSelection bits 5 and 0 |
| 46 | uint16 | lowestRecPPEM | Smallest readable size |
| 48 | int16 | fontDirectionHint | Deprecated, set 2 |
| 50 | int16 | indexToLocFormat | 0 = short loca (Offset16), 1 = long loca (Offset32) |
| 52 | int16 | glyphDataFormat | 0 |

- **Traps:** in TrueType variable fonts, flags bit 1 must be set, lsb must equal xMin, bit 5 must be clear, and the bbox describes only the default instance.

**maxp.** v0.5 (CFF, 6 bytes): `Version16Dot16` 0x00005000 @0, `uint16 numGlyphs` @4. v1.0 (TrueType, 32 bytes, derived): version 0x00010000 @0; numGlyphs @4; maxPoints @6; maxContours @8; maxCompositePoints @10; maxCompositeContours @12; maxZones @14; maxTwilightPoints @16; maxStorage @18; maxFunctionDefs @20; maxInstructionDefs @22; maxStackElements @24; maxSizeOfInstructions @26; maxComponentElements @28; maxComponentDepth @30 (all uint16). (maxp)
- **Trap:** numGlyphs must match loca (entries minus 1) and the CFF CharStrings count. (maxp, otff)

**hhea (36 bytes, derived).** @0 uint16 major=1; @2 minor=0; @4 FWORD ascender; @6 descender; @8 lineGap; @10 UFWORD advanceWidthMax; @12 FWORD minLeftSideBearing; @14 minRightSideBearing; @16 xMaxExtent; @18 int16 caretSlopeRise; @20 caretSlopeRun; @22 caretOffset; @24–@30 four reserved int16 (0); @32 metricDataFormat (0); @34 uint16 numberOfHMetrics. (hhea)
- **Trap:** the ascender/descender/lineGap here are Apple metrics. Windows-style layout should use OS/2 sTypo fields (hhea page text).

**hmtx.** For i < numberOfHMetrics: `longHorMetric` = `UFWORD advanceWidth` (@0), `FWORD lsb` (@2), 4 bytes each. Then `FWORD leftSideBearing` (int16) for each glyph from numberOfHMetrics to numGlyphs-1. Glyphs past numberOfHMetrics use the last advanceWidth. Total size = 4×numberOfHMetrics + 2×(numGlyphs − numberOfHMetrics). Right side bearing = aw − (lsb + xMax − xMin). Empty glyphs get lsb 0. (hmtx)

**OS/2.** Use version 4 or 5 (spec: "strongly recommended"). Offsets for version 4 (96 bytes, derived): @0 version; @2 xAvgCharWidth; @4 usWeightClass; @6 usWidthClass; @8 fsType; @10–@28 ten FWORD sub/superscript and strikeout fields (ySubscriptXSize @10 … yStrikeoutPosition @28); @30 sFamilyClass (int16); @32 panose[10]; @42 ulUnicodeRange1–4 (@42, @46, @50, @54); @58 achVendID (Tag); @62 fsSelection; @64 usFirstCharIndex; @66 usLastCharIndex; @68 sTypoAscender; @70 sTypoDescender; @72 sTypoLineGap; @74 usWinAscent (UFWORD); @76 usWinDescent; @78 ulCodePageRange1; @82 ulCodePageRange2; @86 sxHeight; @88 sCapHeight; @90 usDefaultChar; @92 usBreakChar; @94 usMaxContext. Version 5 adds @96 usLowerOpticalPointSize and @98 usUpperOpticalPointSize (100 bytes). (os2)
- **fsSelection bits (v4–5):** 0 ITALIC; 1 UNDERSCORE; 2 NEGATIVE; 3 OUTLINED; 4 STRIKEOUT; 5 BOLD; 6 REGULAR; 7 USE_TYPO_METRICS; 8 WWS; 9 OBLIQUE; 10–15 reserved (0). Bit 0 must match head macStyle bit 1; bit 5 must match macStyle bit 0. (os2)
- **USE_TYPO_METRICS (bit 7):** when set, default line spacing = sTypoAscender − sTypoDescender + sTypoLineGap. When clear, legacy usWin*/hhea values apply. The spec encourages bit 7 for new fonts. usWinAscent/usWinDescent are GDI clipping bounds; they should be ≥ yMax if no clipping is wanted. (os2)
- **Traps:** version 0 tables from old fonts can be shorter than 78 bytes; check the table length before reading later fields (the spec says this). sTypo* are signed FWORD; usWin* are unsigned UFWORD. Bits 7–9 are ignored in versions 0–3.

**name.** Header (format 0, 6 bytes): `uint16 version` (0 or 1) @0; `uint16 count` @2; `Offset16 storageOffset` @4 (from table start). NameRecord (12 bytes): platformID @0; encodingID @2; languageID @4; nameID @6; length @8 (bytes); stringOffset @10 (from storage start). Version 1 adds, after the records, `uint16 langTagCount` and LangTagRecords (uint16 length, Offset16 offset; UTF-16BE BCP 47 tags); language IDs ≥ 0x8000 refer to them. Records sort by platform, encoding, language, nameID. (name)
- **Encodings:** platform 0 and platform 3 (encodings 1 and 10) are UTF-16BE. Platform 1 uses single/double byte script codes (encoding 0 = Roman). (name)
- **Name IDs to read:** 1 family; 2 subfamily; 4 full name; 5 version ("Version x.y", first match); 6 PostScript name (ASCII, ≤63 chars, no `[ ] ( ) { } < > / %`); 13 license description; 14 license URL; 16 typographic family; 17 typographic subfamily; 21/22 WWS names; 25 variations PS prefix; 256–32767 font-specific (fvar axis and instance names). (name)

**post.** Header (32 bytes, derived): @0 `Version16Dot16` version; @4 `Fixed` italicAngle (counter-clockwise from vertical; negative leans right); @8 FWORD underlinePosition; @10 FWORD underlineThickness; @12 uint32 isFixedPitch (0 = proportional, non-zero = monospace); @16 minMemType42; @20 maxMemType42; @24 minMemType1; @28 maxMemType1. Versions: 1.0 (258 Mac names), 2.0 (adds uint16 numGlyphs, uint16 glyphNameIndex[], Pascal strings), 2.5 (deprecated), 3.0 (no names). CFF v1 fonts must use 3.0. (post)
- **Traps:** v4.0 is not supported in OpenType. For a text library, v3.0 is the safe choice; glyph names are not needed to draw text.

### 3. cmap
- **Header:** `uint16 version` (0) @0; `uint16 numTables` @2; then EncodingRecords (8 bytes each from @4): `uint16 platformID` @0, `uint16 encodingID` @2, `Offset32 subtableOffset` @4 (from cmap start). Sorted by platform, encoding, language. (cmap)
- **Which record to prefer (from the cmap page):**
  - Windows: (3,10) with format 12 if the font has characters above U+FFFF; otherwise (3,1) with format 4. Fonts with BMP only must use (3,1) format 4.
  - Unicode platform: (0,4) format 12, or (0,3) format 4.
  - (0,5) format 14 is only a companion for variation selectors. (0,6) format 13 is for last-resort fonts.
  - Do not use format 4 together with format 6, or format 10 together with format 12. If a 32-bit subtable exists, it must cover a superset of the 16-bit one. Applications should use the 32-bit one. (cmap)
  - Platform 1 and platform 4 are legacy; platform 2 is deprecated.

**Format 4 (derived).** @0 format=4; @2 length; @4 language (0 except Mac); @6 segCountX2 (2×segCount); @8 searchRange; @10 entrySelector; @12 rangeShift; @14 endCode[segCount] (ascending, last = 0xFFFF); then reservedPad (uint16, 0); then startCode[segCount]; idDelta[segCount] (int16); idRangeOffset[segCount] (uint16); glyphIdArray[]. (cmap)
- **Lookup:** find the first segment with endCode ≥ c. If startCode > c → glyph 0. If idRangeOffset is 0: glyph = (c + idDelta) mod 65536. Otherwise: take the byte address = (address of this idRangeOffset word) + idRangeOffset + 2×(c − startCode), read glyphIdArray there; if that is non-zero, add idDelta mod 65536. (cmap)
- **Traps:** the final segment must be 0xFFFF/0xFFFF (it may map to glyph 0). Use modulo 65536 arithmetic. Check every computed address against the table length. Ignore the searchRange fields.

**Format 12 (derived).** @0 format=12; @2 reserved (0); @4 uint32 length; @8 uint32 language; @12 uint32 numGroups; groups from @16, each 12 bytes: uint32 startCharCode, uint32 endCharCode, uint32 startGlyphID. Glyph = startGlyphID + (c − startCharCode). Groups are sorted and non-overlapping; use binary search. (cmap)

**Format 14 (derived).** @0 format=14; @2 uint32 length; @6 uint32 numVarSelectorRecords; records from @10, each 11 bytes: uint24 varSelector, Offset32 defaultUVSOffset (0 = none), Offset32 nonDefaultUVSOffset (0 = none), both from the format 14 start. Default UVS table: uint32 count, then (uint24 startUnicodeValue, uint8 additionalCount) ranges. Non-default UVS table: uint32 count, then (uint24 unicodeValue, uint16 glyphID) pairs, sorted. Only under platform 0, encoding 5. (cmap)

**Formats 0, 2, 6, 8, 10, 13.** Only named on the cmap page. Format 6 is a trimmed array (firstCode, entryCount, glyphIdArray). Format 0 is a 256-byte table. Formats 2, 8, 10 and 13 were not read in detail.

### 4. loca and glyf
**loca.** Short format: numGlyphs+1 uint16 values; real offset = 2 × value. Long format: numGlyphs+1 uint32 values. Format comes from `head.indexToLocFormat`. Glyph length = loca[i+1] − loca[i]. Equal offsets mean an empty glyph (for example space). Offsets must not decrease. Glyph 0 is the missing-glyph box. (loca)

**glyf header (10 bytes).** @0 int16 numberOfContours (≥0 simple, −1 recommended for composite); @2 xMin; @4 yMin; @6 xMax; @8 yMax. The bbox comes from control points, so it may be loose. (glyf)

**Simple glyph layout (after the header).**
1. `uint16 endPtsOfContours[numberOfContours]`: index of the last point of each contour. Point count = last value + 1.
2. `uint16 instructionLength`, then `uint8 instructions[instructionLength]`.
3. `uint8 flags[]`: one logical flag per point, with repeats.
4. `x` values: after all flags; `y` values after all x values.

**Flag bits** (glyf): 0x01 ON_CURVE; 0x02 X_SHORT (1-byte x; the 0x10 bit then gives the sign, 1 = positive); if 0x02 is clear and 0x10 is set, x repeats the previous x (no bytes); if both are clear, x is an int16 delta. 0x04 Y_SHORT and 0x20 Y_IS_SAME_OR_POSITIVE do the same for y. 0x08 REPEAT: the next byte n means this flag is repeated n more times (n+1 total). 0x40 OVERLAP_SIMPLE: set on the first flag only, optional. 0x80: reserved (0). Coordinates are deltas from the previous point; the first point is relative to (0,0). (glyf)
- **Traps:** a repeat count can run past the point count; reject that. Coordinates are running sums; keep them as int32 while summing.

**Contour direction and fill (ttch01 and Apple Chap 1).** Points are numbered across contours in order. The direction of a contour is from lower to higher point number. The black area lies to the right when following that direction. Fill uses the non-zero winding number (ttch01, scan converter section). Apple Chap 1 gives the same direction rule. (ttch01, Apple RM01 Chap1)

**Contours that start off-curve, and implied on-curve points.** Not stated on the glyf page or in the ttch01 text I read. Apple Chap 1 implies the midpoint rule through its examples: two consecutive off-curve points define an implied on-curve point, but the page never gives a formal rule. The "first point off-curve" handling was not confirmed. See Unverified.

**Composite glyph (numberOfContours < 0).** Components follow the header. Each component:
- @0 uint16 flags; @2 uint16 glyphIndex.
- Arguments: if ARG_1_AND_2_ARE_WORDS (0x0001), two int16 (4 bytes); otherwise two int8 or uint8 (2 bytes). If ARGS_ARE_XY_VALUES (0x0002) is set they are signed offsets; if clear they are unsigned point numbers (parent point, then child point).
- Transform (optional, only one of these): WE_HAVE_A_SCALE (0x0008) adds one F2DOT14; WE_HAVE_AN_X_AND_Y_SCALE (0x0040) adds two (xscale, yscale); WE_HAVE_A_TWO_BY_TWO (0x0080) adds four (xscale, scale01, scale10, yscale).
- Other flags: MORE_COMPONENTS 0x0020 (another component follows); ROUND_XY_TO_GRID 0x0004; WE_HAVE_INSTRUCTIONS 0x0100 (after the last component, a uint16 length and instruction bytes); USE_MY_METRICS 0x0200; OVERLAP_COMPOUND 0x0400; SCALED_COMPONENT_OFFSET 0x0800; UNSCALED_COMPONENT_OFFSET 0x1000 (both set is invalid; MS and Apple default to unscaled). Reserved bits 4, 13, 14, 15 are 0. (glyf)
- Transform: x' = xscale·x + scale10·y; y' = scale01·x + yscale·y. F2DOT14 = int16 / 16384. The child is transformed first, then the offset (arg1, arg2) is added when ARGS_ARE_XY_VALUES is set. (glyf)
- **Recursion:** the component graph must be acyclic and every path must end at a simple glyph. `maxp.maxComponentDepth` gives the deepest nesting. The spec sets no minimum depth and advises avoiding nesting, because some PostScript devices render nested composites badly. (glyf)
- **Recommended reader rules (my suggestion, not spec):** detect cycles with a visiting set and cap depth (the cap value is my choice; the spec gives none).

**Overlap.** OVERLAP_SIMPLE / OVERLAP_COMPOUND are optional hints, but some rasterizers need them for overlapping contours to fill correctly. Set them when contours overlap. (glyf)

### 5. Variations: fvar, avar, gvar, HVAR, STAT
**fvar header (16 bytes).** @0 uint16 major=1; @2 minor=0; @4 Offset16 axesArrayOffset (usually 16); @6 uint16 reserved (2); @8 uint16 axisCount; @10 uint16 axisSize (20); @12 uint16 instanceCount; @14 uint16 instanceSize (axisCount×4 + 4, or + 6 if postScriptNameID is present). (fvar)
- **VariationAxisRecord (20 bytes):** @0 Tag axisTag; @4 Fixed minValue; @8 Fixed defaultValue; @12 Fixed maxValue; @16 uint16 flags (0x0001 HIDDEN_AXIS); @18 uint16 axisNameID (256–32767). Values are user-scale. (fvar)
- **InstanceRecord (instanceSize bytes):** @0 uint16 subfamilyNameID; @2 uint16 flags (0); @4 Fixed coordinates[axisCount]; then an optional uint16 postScriptNameID (0xFFFF = none). Step by instanceSize, not by a computed size. (fvar)
- **Selecting a value:** clamp to [minValue, maxValue]; an axis not set uses defaultValue. The default instance is the one with all defaults, even when there is no instance record. (fvar)

**Drawing the default instance.** Use glyf, loca, hmtx and cmap as they are. gvar, HVAR and avar are skipped because the default instance has zero deltas. (fvar, gvar)

**Normalization (overview and avar pages).** Per axis, with user value u:
- If u < default: n = −(default − u) / (default − min).
- If u > default: n = (u − default) / (max − default).
- If u = default: n = 0.
- Clamp n to [−1, 1]. Do the math in 16.16 fixed point. To get F2DOT14, add 0x00000002 and shift right by 2. (avar, otvaroverview)

**avar v1.0 (derived).** @0 uint16 major=1; @2 minor=0; @4 reserved (0); @6 uint16 axisCount; then one segment map per axis: `uint16 positionMapCount`, then that many AxisValueMap pairs (F2DOT14 fromCoordinate, F2DOT14 toCoordinate, 4 bytes each). If an axis has any map, it must contain (−1→−1), (0→0), (1→1); otherwise leave that axis unmodified. fromCoordinate must increase. toCoordinate must not decrease. Interpolate linearly between pairs. (avar, otvaroverview)

**gvar header (derived).** @0 uint16 major=1; @2 minor=0; @4 uint16 axisCount; @6 uint16 sharedTupleCount; @8 Offset32 sharedTuplesOffset; @12 uint16 glyphCount; @14 uint16 flags (bit 0: 1 = Offset32 offsets, 0 = Offset16 offsets stored as value×2); @16 Offset32 glyphVariationDataArrayOffset; @20 offsets[glyphCount+1]. Shared tuples: sharedTupleCount × axisCount F2DOT14. (gvar)

**GlyphVariationData (per glyph, at arrayOffset + offsets[g]).** @0 uint16 tupleVariationCount: high 4 bits are flags (0x8000 SHARED_POINT_NUMBERS), low 12 bits are the count (0x0FFF); @2 Offset16 dataOffset (from start of this table); @4 TupleVariationHeader[count]. A zero-length entry means no variation for that glyph. (otvarcommonformats, gvar)

**TupleVariationHeader.** @0 uint16 variationDataSize (serialized bytes for this tuple, header excluded); @2 uint16 tupleIndex:
- 0x8000 EMBEDDED_PEAK_TUPLE: a peak F2DOT14[axisCount] follows the tupleIndex. If clear, the low 12 bits index the shared tuples.
- 0x4000 INTERMEDIATE_REGION: start and end F2DOT14[axisCount] follow the peak.
- 0x2000 PRIVATE_POINT_NUMBERS: this tuple has its own point list.
- 0x0FFF: shared tuple index.
Header size = 4 + 2·axisCount·(1 if peak embedded) + 2·axisCount·2 (if intermediate). The spec gives a NextHeader formula. (otvarcommonformats)

**Serialized data (at dataOffset).** Optional shared point numbers (if the 0x8000 count flag is set), then for each tuple in header order: private point numbers (if 0x2000), packed X deltas, then packed Y deltas. Total = variationDataSize. (otvarcommonformats)

**Packed point numbers.**
- Count byte: 0 = all points (including the 4 phantom points); 1–127 = count; high bit set = two bytes, big-endian, high bit masked off.
- Runs: control byte with 0x80 = points are uint16 (else uint8); low 7 bits = run length − 1. In the first run, the first point is absolute and later ones are deltas from the previous point. In later runs, all values (including the first) are deltas from the last point of the previous run. (otvarcommonformats)

**Packed deltas.** Read until the logical count is reached (X count = point count, then Y count = point count). Control byte: 0x80 DELTAS_ARE_ZERO (run of zeros, no data); 0x40 DELTAS_ARE_WORDS (int16, else int8); low 6 bits = run length − 1. Example from the spec: `03 0A 97 00 C6 87 41 10 22 FB 34` = 10, −105, 0, −58, 0×8, 4130, −1228. (otvarcommonformats)

**Scalars and applying deltas.** For each tuple, compute one scalar per axis:
- Peak 0 on an axis: that axis is ignored (scalar 1).
- Coordinate = peak: 1.
- Outside the region: 0.
- Between: a linear ramp (triangle shape for intermediate regions). The overview describes this qualitatively. A non-intermediate region runs from 0 (at the origin) to the peak.
- Overall scalar = product of the axis scalars; skip tuples with scalar 0. Net delta = Σ scalar × delta. (otvaroverview, gvar)

**Inferred deltas (simple glyphs only).** Points not listed in a tuple get deltas inferred per contour, from the nearest listed points before and after (wrapping within the contour). Use default-instance coordinates. If the two reference coordinates are equal: use their common delta if the deltas match, else 0. If the target lies outside their span: use the delta of the nearer reference. If it lies between: linear interpolation by coordinate ratio. Do X and Y separately, with the same point set. If only one point is listed, all points in the contour take its delta. (gvar)

**Composite glyphs in gvar.** Point numbers mean component indices, then 4 phantom points. Deltas only move a component when ARGS_ARE_XY_VALUES is set. Deltas for point-aligned components are ignored. (gvar)

**HVAR (derived).** @0 uint16 major=1; @2 minor=0; @4 Offset32 itemVariationStoreOffset; @8 Offset32 advanceWidthMappingOffset (0 = none: outer index 0, inner index = glyph ID); @12 Offset32 lsbMappingOffset; @16 Offset32 rsbMappingOffset. (hvar)
- **ItemVariationStore:** @0 uint16 format=1; @2 Offset32 variationRegionListOffset; @6 uint16 itemVariationDataCount; @8 Offset32 itemVariationDataOffsets[count] (0 = none). (otvarcommonformats)
- **VariationRegionList:** @0 uint16 axisCount; @2 uint16 regionCount (<32768); then per region, per axis: F2DOT14 startCoord, peakCoord, endCoord (6 bytes per axis). Ordering rules: start ≤ peak ≤ end, all the same sign except a zero peak. (otvarcommonformats)
- **ItemVariationData:** @0 uint16 itemCount; @2 uint16 wordDeltaCount (high bit LONG_WORDS, COLR only; low 15 bits = count of wide deltas); @4 uint16 regionIndexCount; @6 uint16 regionIndexes[regionIndexCount]; then itemCount rows. Each row: wordDeltaCount int16 deltas, then (regionIndexCount − wordDeltaCount) int8 deltas. Delta-set index 0xFFFF/0xFFFF = no variation. (otvarcommonformats)
- **DeltaSetIndexMap:** `uint8 format` (0 = uint16 mapCount, 1 = uint32 mapCount); `uint8 entryFormat` (low 4 bits = inner bit count − 1; bits 4–5 = entry size − 1 bytes); `mapCount`; mapData. entry → outer = entry >> (innerBits+1); inner = entry & ((1 << (innerBits+1)) − 1). Index ≥ mapCount → use the last entry. (otvarcommonformats)
- **Metric = default + Σ scalar × delta** across the item's regions. (hvar)

**STAT (version 1.2, derived).** @0 uint16 major=1; @2 minor=2; @4 uint16 designAxisSize; @6 uint16 designAxisCount; @8 Offset32 designAxesOffset; @12 uint16 axisValueCount; @14 Offset32 offsetToAxisValueOffsets; @18 uint16 elidedFallbackNameID. (stat)
- **AxisRecord (designAxisSize bytes):** @0 Tag axisTag; @4 uint16 axisNameID; @6 uint16 axisOrdering.
- **Axis value offsets:** Offset16 array, measured from the start of that array (not from STAT).
- **Axis value formats:** format 1 (12 bytes): axisIndex @2, flags @4, valueNameID @6, Fixed value @8. Format 2 (20 bytes): adds nominalValue @8, rangeMinValue @12, rangeMaxValue @16. Format 3 (16 bytes): value @8, linkedValue @12. Format 4 (8 + 6n bytes): axisCount @2, then n × (uint16 axisIndex, Fixed value).
- **Flags:** 0x0001 OLDER_SIBLING_FONT_ATTRIBUTE; 0x0002 ELIDABLE_AXIS_VALUE_NAME. (stat)
- **Required:** STAT is required in every variable font, and each fvar axis needs a matching STAT axis record with the same name ID. (fvar, otvaroverview)

**Selecting a weight or optical size (pipeline).**
1. Choose user values per axis (for example wght and opsz), clamp to the fvar range.
2. Normalize per axis, then apply avar.
3. For each gvar tuple, compute scalars and sum the deltas on glyph points (interpolate untouched points).
4. For advances and side bearings, use HVAR, or the phantom points from gvar.
5. Use fvar named instances and STAT to label the result.
The registry of axis tags (for wght, opsz) was not opened; axis names are assumed from common use.

### 6. GPOS: pair kerning, marks, script and feature selection
**GPOS header.** v1.0 (10 bytes): uint16 major=1 @0; minor=0 @2; Offset16 scriptListOffset @4; Offset16 featureListOffset @6; Offset16 lookupListOffset @8. v1.1 adds Offset32 featureVariationsOffset @10 (may be NULL). (gpos)

**Script, LangSys, feature, lookup lists (chapter 2).**
- ScriptList: uint16 scriptCount; ScriptRecord (6 bytes): Tag scriptTag, Offset16 scriptOffset (from ScriptList). Sorted by tag.
- Script table: Offset16 defaultLangSysOffset (may be NULL, but DFLT must have one); uint16 langSysCount; LangSysRecord (6 bytes): Tag, Offset16 (from Script table).
- LangSys: Offset16 lookupOrderOffset (NULL); uint16 requiredFeatureIndex (0xFFFF = none); uint16 featureIndexCount; uint16 featureIndices[].
- FeatureList: uint16 featureCount; FeatureRecord (6 bytes): Tag featureTag, Offset16 featureOffset (from FeatureList). Feature table: Offset16 featureParamsOffset (NULL except for size, cvXX, ssXX); uint16 lookupIndexCount; uint16 lookupListIndices[].
- LookupList: uint16 lookupCount; Offset16 lookupOffsets[]. Lookup table: uint16 lookupType; uint16 lookupFlag; uint16 subTableCount; Offset16 subtableOffsets[]; uint16 markFilteringSet (only if flag 0x0010).
- lookupFlag: 0x0001 RIGHT_TO_LEFT (cursive only); 0x0002 IGNORE_BASE_GLYPHS; 0x0004 IGNORE_LIGATURES; 0x0008 IGNORE_MARKS (overrides the next two); 0x0010 USE_MARK_FILTERING_SET; 0xFF00 mark attachment class filter (non-zero skips marks outside that class). (chapter2)
- Coverage format 1: uint16 format=1; uint16 glyphCount; uint16 glyphArray[] (sorted). Format 2: uint16 format=2; uint16 rangeCount; RangeRecord (6 bytes): startGlyphID, endGlyphID, startCoverageIndex. Coverage index = position. (chapter2)
- ClassDef format 1: uint16 format=1; startGlyphID; glyphCount; classValues[]. Format 2: uint16 format=2; classRangeCount; ClassRangeRecord (6 bytes): startGlyphID, endGlyphID, class. Glyphs not covered are class 0. (chapter2)

**Lookup type 2: pair adjustment.**
- Format 1 (glyph pairs): `uint16 format=1` @0; `Offset16 coverageOffset` @2 (first glyphs); `uint16 valueFormat1` @4; `uint16 valueFormat2` @6; `uint16 pairSetCount` @8; `Offset16 pairSetOffsets[]` @10 (in coverage-index order). PairSet: `uint16 pairValueCount`; PairValueRecord[]: `uint16 secondGlyph`, ValueRecord1 (size from valueFormat1), ValueRecord2 (size from valueFormat2). Sorted by secondGlyph; binary search. (gpos)
- Format 2 (class pairs): `format=2` @0; `coverageOffset` @2; `valueFormat1` @4; `valueFormat2` @6; `Offset16 classDef1Offset` @8; `Offset16 classDef2Offset` @10; `uint16 class1Count` @12; `uint16 class2Count` @14; then Class1Record[class1Count], each holding Class2Record[class2Count] (ValueRecord1 + ValueRecord2). Record size depends on the value formats. Class 0 is a valid class. (gpos)
- **Value record:** fields in fixed order (xPlacement, yPlacement, xAdvance, yAdvance, then the four Device/VariationIndex offsets). Each present field is 2 bytes; absent fields take no space. Bits: 0x0001 X_PLACEMENT, 0x0002 Y_PLACEMENT, 0x0004 X_ADVANCE, 0x0008 Y_ADVANCE, 0x0010/0x0020/0x0040/0x0080 device offsets for X_PLACEMENT, Y_PLACEMENT, X_ADVANCE, Y_ADVANCE. Device offsets are relative to the parent table. (gpos, chapter2)
- **Kerning practice (kern feature page):** put the kern value on the first glyph's xAdvance and set valueFormat2 to 0, so every glyph can start a new pair. (features_ko)

**Extension (lookup type 9).** `uint16 format=1` @0; `uint16 extensionLookupType` @2 (not 9); `Offset32 extensionOffset` @4, measured from the start of this extension table. All extension subtables in one lookup share the same real type. Use it when a subtable would not fit within 16-bit offsets. (gpos)

**Lookup type 4: mark-to-base (MarkBasePosFormat1, derived).** @0 format=1; @2 Offset16 markCoverageOffset; @4 Offset16 baseCoverageOffset; @6 uint16 markClassCount; @8 Offset16 markArrayOffset; @10 Offset16 baseArrayOffset. (gpos)
- MarkArray: `uint16 markCount`; MarkRecord (4 bytes): `uint16 markClass`, `Offset16 markAnchorOffset` (from MarkArray). (chapter2 example 18)
- BaseArray: `uint16 baseCount`; BaseRecord: `Offset16 baseAnchorOffsets[markClassCount]` (from BaseArray; NULL allowed). (gpos)
- Anchor format 1 (6 bytes): `format=1`, int16 xCoordinate, int16 yCoordinate. Format 2 (8 bytes) adds `uint16 anchorPoint` (contour point index, hinted). Format 3 (10 bytes) adds Offset16 xDeviceTable and yDeviceTable (may be NULL). (chapter2 examples 15–17)
- Positioning: the mark's anchor for its class is placed on the base's anchor for that same class (standard behaviour; the spec's sentence for this was not read directly; see Unverified).
- Mark-to-mark is lookup type 6 (mkmk feature). Mark-to-ligature is type 5 (not read in detail).

**Device table and VariationIndex.** Device table: `uint16 startSize`, `endSize`, `deltaFormat` (1 = 2-bit, 2 = 4-bit, 3 = 8-bit deltas), packed `deltaValue[]`. Variation fonts use a VariationIndex instead (deltaFormat 0x8000; uint16 outer index, uint16 inner index, 6 bytes). (chapter2)

**Script, language and feature selection.**
1. Pick the script tag for the run; fall back to `DFLT`.
2. Pick the LangSys by language tag; if none matches, use defaultLangSys.
3. Take features from LangSys (plus requiredFeatureIndex, when not 0xFFFF). A feature tag may appear more than once.
4. Union of their lookup indices, then apply lookups in LookupList order (not in feature order). (chapter2)
5. FeatureVariations (v1.1): when a condition set matches the normalized axis values, substitute the listed feature table. Conditions are AND-ed. Condition format 1 (8 bytes): `format=1`, `uint16 axisIndex`, F2DOT14 filterRangeMinValue, filterRangeMaxValue. (chapter2)

### 7. GSUB: single, ligature, contextual
**GSUB header.** Same as GPOS: v1.0 with scriptList/featureList/lookupList offsets; v1.1 adds featureVariationsOffset (Offset32). Lookup types: 1 single, 2 multiple, 3 alternate, 4 ligature, 5 contextual, 6 chained contextual, 7 extension, 8 reverse chaining. (gsub)

**Single substitution (type 1).**
- Format 1: `uint16 format=1`; `Offset16 coverageOffset` @2; `int16 deltaGlyphID` @4. Output = input + delta, mod 65536. The coverage index is not used.
- Format 2: `format=2`; `coverageOffset` @2; `uint16 glyphCount` @4; `uint16 substituteGlyphIDs[glyphCount]` @6, indexed by coverage index. (gsub)

**Ligature (type 4, format 1).** `uint16 format=1` @0; `Offset16 coverageOffset` @2; `uint16 ligatureSetCount` @4; `Offset16 ligatureSetOffsets[]` @6 (coverage order). LigatureSet: `uint16 ligatureCount`; `Offset16 ligatureOffsets[]` (from LigatureSet, in preference order). Ligature: `uint16 ligatureGlyph`; `uint16 componentCount` (total, including first); `uint16 componentGlyphIDs[componentCount − 1]`. (gsub)
- Match: first glyph comes from the coverage table; the rest in order, skipping glyphs excluded by lookupFlag; first match in set order wins. Put longer ligatures first. The liga feature page says so. (features_fj)

**Contextual (type 5).**
- Format 1: `uint16 format=1` @0; `Offset16 coverageOffset` @2; `uint16 seqRuleSetCount` @4; `Offset16 seqRuleSetOffsets[]` @6 (from this table; NULL allowed). SequenceRuleSet: `uint16 seqRuleCount`; `Offset16 seqRuleOffsets[]`. SequenceRule: `uint16 glyphCount` (includes first glyph); `uint16 seqLookupCount`; `uint16 inputSequence[glyphCount − 1]` (starts at glyph 2); SequenceLookupRecord[] (4 bytes each).
- Format 2 (classes): `format=2`; `coverageOffset` @2; `classDefOffset` @4; `classSeqRuleSetCount` @6; `Offset16 classSeqRuleSetOffsets[]` @8. Rule layout matches format 1, but with class values.
- Format 3 (coverage per position): `format=3`; `glyphCount` @2; `seqLookupCount` @4; `Offset16 coverageOffsets[glyphCount]` @6; SequenceLookupRecord[] after them.
- SequenceLookupRecord (4 bytes): `uint16 sequenceIndex`; `uint16 lookupListIndex`. (chapter2)
- Matching: the input pattern is matched against the sequence before any change. Nested lookups then run in record order; each sequenceIndex refers to the sequence as already changed by earlier records. In GSUB, nested lookups must be substitutions. (gsub)

**Features on by default (from the Microsoft feature registry pages).**
- ccmp: always applied, and first (features_ae).
- locl: always applied, using the language system (features_ko).
- liga: active by default (features_fj).
- calt: active by default; implemented as GSUB type 6 (features_ae).
- mark and mkmk: always applied (features_ko).
- kern (GPOS): active by default for most horizontal text. Exception: CJK fonts with palt; glyphs that palt makes proportional use apkn (features_ko).
- Off by default: frac, onum, lnum, hist, hlig, and the other discretionary features on those pages (features_fj, features_ko).
- tnum: discretionary. It is mutually exclusive with kern: turn kern off when tnum is on (features_ko, features_fj). Its own default setting was not read.

### 8. CFF (only if we ship OTF)
- CFF uses sfntVersion 'OTTO'. Structures follow Adobe TN 5176 (INDEX, DICT, FontSet) and TN 5177 (Type 2 charstrings); neither Adobe note was opened. (cff)
- OpenType rules (cff page): Top DICT CharstringType = 2; Name INDEX holds exactly one entry; name ID 6 is separate; numGlyphs in maxp v0.5 equals the CharStrings count; glyph index = CFF glyph index. (cff, maxp)
- Variations: variations for CFF 1.0 outlines are not supported; a variable CFF font must use CFF2 (otvaroverview, cff2 page not read). (otvaroverview)
- **Are CFF files needed for Inter or JetBrains Mono (2026)?** Not for the files the release pages name. Inter names `Inter.ttc`, `InterVariable.ttf` and `InterVariable-Italic.ttf`. JetBrains Mono's README names a `fonts/ttf` folder. Both projects also describe OTF builds, which may or may not be in the release zip; unverified. For a TrueType-only reader, CFF can be skipped. (see Fonts)

## Fonts (checked on 2026-12-23)

**Inter**
- **Newest release on GitHub:** `v4.1` (marked Latest on the releases page). Asset `Inter-4.1.zip`, **32.1 MB**, uploaded **2024-11-16T00:27:02Z**. Source archives `v4.1.zip` and `v4.1.tar.gz` are also listed (not used; not opened). Previous: `4.0` (release page shows "20 Nov", no year), betas `4.0-beta9h/g/f`. (github releases, expanded assets)
- **Download URL (asset page):** `https://github.com/rsms/inter/releases/latest` (redirects to the v4.1 release). Official download page: `https://rsms.me/inter/download/` (links to Inter-4.1.zip).
- **Files named on the official download page:** `Inter.ttc` (static fonts as a TrueType collection), `InterVariable.ttf`, `InterVariable-Italic.ttf` (variable). The page does not state outline format. By extension these are TrueType-flavoured; whether the collection contains CFF was not verified.
- **Variable:** yes (InterVariable and InterVariable-Italic). Axis list (wght, opsz) not verified.
- **Licence:** SIL Open Font License 1.1 (LICENSE.txt at the v4.1 tag). Copyright: "Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter)". **No Reserved Font Name declared.**

**JetBrains Mono**
- **Newest release on GitHub:** `v2.304` (marked Latest). Asset `JetBrainsMono-2.304.zip`, **5.36 MB**, uploaded **2023-01-14T15:20:03Z**. Source archives also listed (not used). Earlier: v2.242 (30 Jul), v2.241 (27 Jul), v2.225 (27 Jan), v2.221 (28 Dec); years not shown on the list page.
- **Download URL:** `https://github.com/JetBrains/JetBrainsMono/releases/latest`.
- **Stale website:** `https://www.jetbrains.com/lp/mono/` shows v1.0.3 and "Updated 2,104 days ago". Do not use it for the version.
- **Formats:** README says the project ships a `fonts/ttf` folder (TrueType). Its build produces OTF, WOFF2, and a variable TTF; the exact file names (e.g. `JetBrainsMono[wght].ttf`) and whether the 2.304 zip contains them are not confirmed.
- **Licence:** SIL OFL 1.1 (OFL.txt header: "SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007"). Copyright: "Copyright 2020 The JetBrains Mono Project Authors (https://github.com/JetBrains/JetBrainsMono)". **No Reserved Font Name declared.** The README says the source code is Apache 2.0.

**OFL terms that apply to both (OFL FAQ):** Reserved Font Names are optional and are declared after the copyright line; no RFN in either font, so no name restriction applies from that. Fonts cannot be sold alone; derivative fonts must be inside a larger package (Q3.3). Bundling with software is allowed (Q1.4). Keep the copyright and licence text with any copy we ship.

## Current best practices
- **Bounds-check everything.** Every offset, count and computed glyph address must stay inside its table. Reject bad fonts; do not crash.
- **Read the directory, not the hints.** Derive searchRange-type fields from numTables. Verify `head` checksums on load if you want integrity checks.
- **cmap:** prefer (3,10)/format 12 when present, else (3,1)/format 4. Use the format 4 index trick exactly as written.
- **Metrics:** use hhea/hmtx for advances; use OS/2 sTypo values when USE_TYPO_METRICS is set.
- **Variable TrueType:** implement fvar, then avar, then gvar for outlines and HVAR for metrics. Use the default instance as the test baseline.
- **Shaping order:** GSUB ccmp, locl, then liga/calt; then GPOS kern, mark, mkmk; then optional features (tnum disables kern).
- **Clean-room tests:** write tests from these spec byte layouts, and use Inter and JetBrains Mono (OFL) as test inputs.

## Breaking changes / gotchas
- Table version differences: OS/2 v0 can be shorter than 78 bytes; maxp v0.5 vs v1.0 depends on outline type; post v2.5 is deprecated and v4 is not OpenType.
- Offsets are relative to different parents in GPOS and GSUB (Device tables, extension subtables, feature substitution). Check which table the offset is from.
- Repeat flags in glyf can overrun the flag count; validate before decoding coordinates.
- Composite glyphs: the scale fields are F2DOT14 (divide by 16384); both SCALED and UNSCALED offset flags set is invalid.
- avar: a mapping with no −1/0/1 triple is ignored for that axis.
- gvar point counts include the 4 phantom points; the "count 0 = all points" rule includes them.
- Apple `hhea` ascender/descender are not the Windows layout metrics.
- Inter 4.1 and JetBrains Mono 2.304 are the latest GitHub releases seen; there may be newer releases not visible from the cache. The JetBrains website is stale.

## Unverified
- **Contour starting off-curve** and the **implied on-curve midpoint rule** as a formal rule. The glyf, ttch01, and Apple Chap 1 pages I read do not state it (Apple Chap 1 only implies it). The Apple "TrueType Font files" chapter 6 was not opened.
- **Exact tuple scalar formula** for intermediate regions (I have the qualitative ramp; the formal pseudo-code in the interpolation section was not read).
- **ItemVariationData and DeltaSet byte details** beyond the layout above (read, but not cross-checked against a second source).
- **avar version 2**, **GSUB chained contexts (type 6)**, **reverse chaining (type 8)**, **GPOS cursive (type 3)** and **mark-to-ligature (type 5 in GPOS)** were not read in detail.
- **cmap formats 2, 8, 10, 13** only named, not laid out.
- **Mark positioning formula** (anchor on anchor) was taken as standard practice, not read verbatim.
- **tnum default state** and **usWeightClass / fsType value ranges** were not read.
- **Inter outline format**: whether `Inter.ttc` and `InterVariable*.ttf` contain TrueType or CFF outlines (extension says TrueType); whether the v4.1 zip includes `.otf` files; the axes in `InterVariable.ttf`.
- **JetBrains Mono 2.304 contents**: whether its zip includes a variable TTF or `.otf` files (only the `fonts/ttf` folder is named, from the README).
- **Release recency**: GitHub release lists were read from the cache on 2026-12-23. Newer releases may exist.
- **Dates**: Inter 4.0 has no year on the list page. The OFL FAQ page states its own version as "1.1-update8" and a date of "November 2026", which I did not check.
- **Font registry axis tags** (wght, opsz) were not opened; the dvaraxisreg page was not read.
- **Recursion depth cap** for composite glyphs has no spec value; my suggestion is a choice, not a rule.

## Sources
- https://learn.microsoft.com/en-us/typography/opentype/spec/otff (OpenType 1.9.1 page, header date 2025-03-19): table directory, checksums, TTC header.
- https://learn.microsoft.com/en-us/typography/opentype/spec/head (2024-05-31): head layout, checksum rule, flags.
- https://learn.microsoft.com/en-us/typography/opentype/spec/maxp (2024-05-31): maxp v0.5 and v1.0.
- https://learn.microsoft.com/en-us/typography/opentype/spec/hhea (2024-05-31): hhea layout and Apple-metric note.
- https://learn.microsoft.com/en-us/typography/opentype/spec/hmtx (2024-05-31): hmtx layout, rsb formula.
- https://learn.microsoft.com/en-us/typography/opentype/spec/os2 (2025-03-20): OS/2 versions, fields, fsSelection bits, sTypo and usWin rules.
- https://learn.microsoft.com/en-us/typography/opentype/spec/post (2024-05-31): post versions and header.
- https://learn.microsoft.com/en-us/typography/opentype/spec/name (2024-05-31): name header, records, name IDs, encodings.
- https://learn.microsoft.com/en-us/typography/opentype/spec/cmap (2024-05-31): encodings, formats 4, 12, 14, preferred records.
- https://learn.microsoft.com/en-us/typography/opentype/spec/loca (2024-05-31): loca formats.
- https://learn.microsoft.com/en-us/typography/opentype/spec/glyf (2024-05-31): glyph header, simple flags, composite flags and transforms.
- https://learn.microsoft.com/en-us/typography/opentype/spec/ttch01 (updated 2026-08-17): contour direction, non-zero winding, control point types.
- https://developer.apple.com/fonts/TrueType-Reference-Manual/RM06/Chap6glyf.html (Apple, date not shown): composite flags, scale order of operations.
- https://developer.apple.com/fonts/TrueType-Reference-Manual/RM01/Chap1.html (Apple, date not shown): contour direction; implied midpoint examples only.
- https://learn.microsoft.com/en-us/typography/opentype/spec/fvar (2024-05-31): fvar header, axis and instance records, default instance.
- https://learn.microsoft.com/en-us/typography/opentype/spec/avar (2024-05-31): avar v1 layout, default normalization, segment rules.
- https://learn.microsoft.com/en-us/typography/opentype/spec/gvar (2024-05-31): gvar header, shared tuples, phantom points, inferred deltas.
- https://learn.microsoft.com/en-us/typography/opentype/spec/otvarcommonformats (2024-05-31): tuple headers, packed points and deltas, ItemVariationStore, DeltaSetIndexMap.
- https://learn.microsoft.com/en-us/typography/opentype/spec/otvaroverview (2024-05-31): normalization steps, scalars, required tables, CFF 1.0 note.
- https://learn.microsoft.com/en-us/typography/opentype/spec/hvar (2024-05-31): HVAR header, mapping rules.
- https://learn.microsoft.com/en-us/typography/opentype/spec/stat (2024-05-31): STAT v1.2 header, axis records, axis value formats.
- https://learn.microsoft.com/en-us/typography/opentype/spec/chapter2 (date not captured): script/LangSys/feature/lookup lists, coverage, classdef, sequence contexts, FeatureVariations, device and anchor examples.
- https://learn.microsoft.com/en-us/typography/opentype/spec/gpos (date not captured): GPOS header, pair adjustment, mark-to-base, extension, value records.
- https://learn.microsoft.com/en-us/typography/opentype/spec/gsub (2024-05-31): GSUB header, single, ligature, contextual.
- https://learn.microsoft.com/en-us/typography/opentype/spec/features_ae (2025-03-17): calt, ccmp, apkn, and related features.
- https://learn.microsoft.com/en-us/typography/opentype/spec/features_fj (2024-05-31): liga, locl-adjacent, frac, hlig and other defaults.
- https://learn.microsoft.com/en-us/typography/opentype/spec/features_ko (2024-05-31): kern, mark, mkmk, locl, onum, lnum defaults.
- https://learn.microsoft.com/en-us/typography/opentype/spec/features_pt (2024-05-31): palt and tnum-related notes (partial).
- https://learn.microsoft.com/en-us/typography/opentype/spec/cff (2024-05-31): CFF OpenType requirements.
- https://github.com/rsms/inter/releases/latest (GitHub, cached): Latest tag 4.1.
- https://github.com/rsms/inter/releases (GitHub, cached): recent tags 4.1, 4.0, 4.0-beta9h/g/f.
- https://github.com/rsms/inter/releases/expanded_assets/v4.1 (GitHub, upload dates 2024-11-16): Inter-4.1.zip 32.1 MB.
- https://rsms.me/inter/ (official site, undated): licence link to v4.1, sample CSS.
- https://rsms.me/inter/download/ (official download page, undated): Inter.ttc, InterVariable.ttf, InterVariable-Italic.ttf.
- https://github.com/rsms/inter/blob/v4.1/LICENSE.txt (v4.1 tag): SIL OFL 1.1, copyright line, no RFN.
- https://github.com/JetBrains/JetBrainsMono/releases/latest (GitHub, cached): Latest v2.304.
- https://github.com/JetBrains/JetBrainsMono/releases (GitHub, cached): recent tags.
- https://github.com/JetBrains/JetBrainsMono/releases/expanded_assets/v2.304 (GitHub, upload 2023-01-14): JetBrainsMono-2.304.zip 5.36 MB.
- https://github.com/JetBrains/JetBrainsMono/blob/master/README.md (project README, undated): fonts/ttf folder, build outputs, OFL-1.1 licence.
- https://github.com/JetBrains/JetBrainsMono/blob/master/OFL.txt (project licence file, undated): OFL 1.1, copyright 2020, no RFN.
- https://www.jetbrains.com/lp/mono/ (JetBrains site, stale cache): shows v1.0.3; not used for version.
- https://openfontlicense.org/ofl-faq/ (SIL OFL FAQ, page states version 1.1-update8): RFN rules, bundling and selling rules.
