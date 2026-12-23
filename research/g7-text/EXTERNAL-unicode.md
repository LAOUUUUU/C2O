# External research: Unicode text rules for the C2O text library (line breaks, bidi, grapheme clusters)
**Date:** 2026-12-23

Clean-room note: only unicode.org pages and UCD directory listings were opened. No code from ICU, HarfBuzz, FriBidi or GitHub was read. No data files were downloaded. Rule text below is paraphrased unless marked as quoted.

Notation used in sections 2 and 4 (our own):
- `A × B` = no break between A and B
- `A ÷ B` = break allowed between A and B
- `A !` = mandatory break after A
- `sot` / `eot` = start / end of text
- `X*` zero or more X, `X|Y` either, `[^X]` anything except X, `[X-Y]` class X minus Y

## (1) Current Unicode version and date
- Latest is **Unicode 18.0.0**. The `versions/latest` URL redirects to the 18.0.0 page.
- The 18.0.0 page heading reads "2026 September 16". It adds 13,007 characters, for 172,808 in total. New scripts: Proto-Cuneiform (numerals), Jurchen, Seal.
- The UCD files are dated 2026-09-01. The ReadMe says "final data files for version 18.0.0", "© 2026 Unicode, Inc."
- Current UAX revisions for 18.0.0: UAX #14 rev 57 (2026-09-01), UAX #9 rev 52 (2026-09-01), UAX #29 rev 49 (2026-09-01), UAX #44 rev 38 (2026-09-02). UAX #41 page dated 2026-10-01.

## (2) UAX #14 Line breaking (tr14-57, Unicode 18.0.0)
Source: https://www.unicode.org/reports/tr14/tr14-57.html (sections 5.1, 6.1, 6.2)

**Classes (Table 1, short names):** AI AK AL AP AS B2 BA BB BK CB CJ CL CM CP CR EB EM EX GL H2 H3 HH HL HY ID IN IS JL JT JV LF NL NS NU OP PO PR QU RI SA SG SP SY VF VI WJ XX ZW ZWJ.
Groups per the spec: non-tailorable BK CR LF CM NL SG WJ ZW GL SP ZWJ; break opportunities B2 BA BB HY HH CB; prohibit-some CL CP EX IN NS OP QU; numeric context IS NU PO PR SY; other AI AK AL AP AS CJ EB EM H2 H3 HL ID JL JV JT RI SA VF VI XX.

**Extra properties the rules need:**
- General_Category: Pi, Pf (LB15a/b, LB19), Mn, Mc (LB1 for SA), Lu (LB10), Cn (LB30b).
- East_Asian_Width: F, W, H (`$EastAsian` in LB30), Na (LB10).
- Extended_Pictographic (LB10, LB30b).
- Hebrew letter is its own class HL (not a derived property).
- Lookahead and lookbehind over `sot`, `eot` and `SP*` runs.
- Regional-indicator parity count (LB30a) and "unresolved" quote state at line start and end (LB15a/b, LB19).

**Class resolution (LB1, default, without tailoring):** AI, SG, XX → AL. SA with Mn or Mc → CM, other SA → AL. CJ → NS. (CB is handled by LB20.)

**Rules, in order:**
- LB1 Assign a class to each code point (resolve as above).
- LB2 `sot ×`
- LB3 `! eot`
- LB4 `BK !`
- LB5 `CR × LF`; `CR !`; `LF !`; `NL !`
- LB6 `× (BK | CR | LF | NL)`
- LB7 `× SP`; `× ZW`
- LB8 `ZW SP* ÷`
- LB8a `ZWJ ×`
- LB9 Treat `X (CM | ZWJ)*` as X, for X not in {BK, CR, LF, NL, SP, ZW}. Later rules ignore the CM and ZWJ it absorbed.
- LB10 Any CM or ZWJ left over acts as AL (Lu, EAW Na, not Extended_Pictographic).
- LB11 `× WJ`; `WJ ×`
- LB12 `GL ×`
- --- section 6.2, tailorable rules ---
- LB12a `[^SP HY HH] × GL` (as fetched; check exact wording before coding)
- LB13 `× CL`; `× CP`; `× EX`; `× SY`
- LB14 `OP SP* ×`
- LB15a `(sot | BK | CR | LF | NL | OP | QU | GL | SP | ZW) [\p{Pi}&QU] SP* ×`
- LB15b `× [\p{Pf}&QU] (SP | GL | WJ | CL | QU | CP | EX | IS | SY | BK | CR | LF | NL | ZW | eot)`
- LB15c `SP ÷ IS NU`
- LB15d `× IS`
- LB16 `(CL | CP) SP* × NS`
- LB17 `B2 SP* × B2`
- LB18 `SP ÷`
- LB19 `× [QU - \p{Pi}]`; `[QU - \p{Pf}] ×`
- LB19a (exists; named in the tailorable list, body NOT read; see Unverified)
- LB20 `÷ CB`; `CB ÷`
- LB20a `(sot | BK | CR | LF | NL | SP | ZW | CB | GL) (HY | HH) × (AL | HL)`
- LB21 `× BA`; `× HH`; `× HY`; `× NS`; `BB ×`
- LB21a `HL (HY | HH) × [^HL]`
- LB21b `SY × HL`
- LB22 `× IN`
- LB23 `(AL | HL) × NU`; `NU × (AL | HL)`
- LB23a `PR × (ID | EB | EM)`; `(ID | EB | EM) × PO`
- LB24 `(PR | PO) × (AL | HL)`; `(AL | HL) × (PR | PO)`
- LB25 Numbers (all `×`):
  `NU (SY|IS)* CL × PO`; `NU (SY|IS)* CP × PO`; `NU (SY|IS)* CL × PR`; `NU (SY|IS)* CP × PR`; `NU (SY|IS)* × PO`; `NU (SY|IS)* × PR`; `PO × OP NU`; `PO × OP IS NU`; `PO × NU`; `PR × OP NU`; `PR × OP IS NU`; `PR × NU`; `HY × NU`; `IS × NU`; `NU (SY|IS)* × NU`
- LB26 Korean: `JL × (JL | JV | H2 | H3)`; `(JV | H2) × (JV | JT)`; `(JT | H3) × JT`
- LB27 Korean syllable like ID: `(JL | JV | JT | H2 | H3) × PO`; `PR × (JL | JV | JT | H2 | H3)`
- LB28 `(AL | HL) × (AL | HL)`
- LB28a Brahmic (U+25CC as placeholder): `AP × (AK | ◌ | AS)`; `(AK | ◌ | AS) × (VF | VI)`; `(AK | ◌ | AS) VI × (AK | ◌)`; `(AK | ◌ | AS) × (AK | ◌ | AS) VF`
- LB29 `IS × (AL | HL)`
- LB30 `(AL | HL | NU) × [OP - $EastAsian]`; `[CP - $EastAsian] × (AL | HL | NU)`
- LB30a RI: `sot (RI RI)* RI × RI`; `[^RI] (RI RI)* RI × RI` (break only between RI pairs; even count before the break)
- LB30b `EB × EM`; `[\p{Extended_Pictographic} & \p{Cn}] × EM`
- LB31 `ALL ÷`; `÷ ALL` (break everywhere else)

Tailorable per section 5.1: LB15a, LB15b, LB19, LB19a, LB21a, LB30, LB30b (plus the classes that use them).

## (3) UAX #9 Bidi (tr9-52, Unicode 18.0.0)
Source: https://www.unicode.org/reports/tr9/tr9-52.html (sections 3 and 4; only the first 100000 characters read)

- **P1** Split text into paragraphs at paragraph separators. Run the rest per paragraph.
- **P2** Find the first strong type (L, R, AL), skipping text between an isolate initiator and its matching PDI.
- **P3** If that is R or AL the paragraph level is 1, else 0.
- **X1** Set the stack to the paragraph level, reset counters.
- **X2 RLE / X3 LRE** push next odd / even level.
- **X4 RLO / X5 LRO** push next odd / even level with override.
- **X5a RLI / X5b LRI** record current level on the isolate, push next odd / even level as isolate.
- **X5c FSI** run P2/P3 on the text up to the matching PDI; act as RLI if level 1, else LRI.
- **X6** Other characters take level and override of stack top.
- **X6a PDI** close the matching isolate, restore level.
- **X7 PDF** close the matching embedding or override.
- **X8** All embeddings, overrides and isolates end at paragraph end; separators get paragraph level.
- **X9** Remove embedding/override controls, PDF and BN from consideration. Isolate initiators and PDIs stay and act as neutrals.
- **X10** Build isolating run sequences; find sos and eos; then apply W1-W7, N0-N2, I1-I2 per sequence.
- **W1** NSM takes the type before it (after an isolate initiator or PDI: ON; at sequence start: sos).
- **W2** EN becomes AN if the last strong type is AL.
- **W3** AL becomes R.
- **W4** Single ES between two EN → EN; single CS between two numbers of the same type → that type.
- **W5** ET next to EN → EN.
- **W6** Remaining separators and terminators (ES, ET, CS) → ON.
- **W7** EN becomes L if the last strong type (or sos) is L.
- **N0** Paired brackets (BD14-BD16). Process pairs by opening-bracket order. EN and AN count as R here. A strong type matching the embedding direction inside the pair → both brackets take it; only the opposite direction inside → use preceding context (opposite → take it, else embedding direction); nothing strong inside → leave. An NSM right after a changed bracket follows it. Bracket stack: 63 entries; overflow yields no pairs (summary read, see Unverified). U+2329/232A and U+3008/3009 are equivalent.
- **N1** Neutral run between two strong types of the same direction takes that direction (EN and AN count as R).
- **N2** Any other neutral takes the embedding direction.
- **I1** Even level: R goes up 1; AN and EN go up 2.
- **I2** Odd level: L, EN, AN go up 1.
- **L1** On each line, reset segment separators, paragraph separators, and trailing whitespace/isolate controls (and whitespace before them) to paragraph level (uses original types).
- **L2** From highest level down to lowest odd level, reverse each run at that level or higher.
- **L3** Optional: combining marks after RTL base characters (rendering choice).
- **L4** Mirror a glyph when its resolved level is odd and Bidi_Mirrored=Yes (overridable by higher protocols).

**Limits:** max_depth = 125 (explicit embedding depth; the spec says it will not change). Implicit levels can reach 126. Bracket stack = 63 entries.

**Isolates:** RLI, LRI, FSI and PDI nest without overrides. They are neutrals for the W and N rules. Overflow isolates are counted separately from valid isolates.

**Fast path for LTR-only text (my derivation from the rules above, not stated in the spec):** if the paragraph level is 0, the paragraph has no R, AL or AN characters, and no explicit embedding, override or isolate controls, then every resolved level is 0. The W, N and I rules and L2 reversal then change nothing, and L4 mirroring is not needed (it applies to odd levels only). Still check that P2 yields L or no strong type. Verify with BidiTest.txt before relying on it.

## (4) UAX #29 Grapheme clusters (tr29-49, Unicode 18.0.0)
Source: https://www.unicode.org/reports/tr29/tr29-49.html

- GB1 `sot ÷ Any`
- GB2 `Any ÷ eot`
- GB3 `CR × LF`
- GB4 `(Control | CR | LF) ÷`
- GB5 `÷ (Control | CR | LF)`
- GB6 `L × (L | V | LV | LVT)`
- GB7 `(LV | V) × (V | T)`
- GB8 `(LVT | T) × T`
- GB9 `× (Extend | ZWJ)`
- GB9a `× SpacingMark`
- GB9b `Prepend ×`
- GB9c `\p{InCB=Linker} \p{InCB=Extend}* × \p{InCB=Consonant}` (applies only to extended grapheme clusters; Legacy excludes GB9a, GB9b, GB9c)
- GB11 `\p{Extended_Pictographic} Extend* ZWJ × \p{Extended_Pictographic}`
- GB12 `sot (RI RI)* RI × RI`
- GB13 `[^RI] (RI RI)* RI × RI`
- GB999 `Any ÷ Any`
(No GB10 in this version.)

## (5) Data files, formats, conformance tests
Directory: https://www.unicode.org/Public/UCD/latest/ucd/ (same as Public/18.0.0/ucd/). Sizes are as shown in the directory listing (not downloaded):

| File | URL | Size |
|---|---|---|
| LineBreak.txt | https://www.unicode.org/Public/UCD/latest/ucd/LineBreak.txt | 260K |
| BidiMirroring.txt | https://www.unicode.org/Public/UCD/latest/ucd/BidiMirroring.txt | 27K |
| BidiBrackets.txt | https://www.unicode.org/Public/UCD/latest/ucd/BidiBrackets.txt | 8.8K |
| Scripts.txt | https://www.unicode.org/Public/UCD/latest/ucd/Scripts.txt | 191K |
| UnicodeData.txt | https://www.unicode.org/Public/UCD/latest/ucd/UnicodeData.txt | 2.1M |
| DerivedCoreProperties.txt | https://www.unicode.org/Public/UCD/latest/ucd/DerivedCoreProperties.txt | 1.1M |
| PropList.txt | https://www.unicode.org/Public/UCD/latest/ucd/PropList.txt | 146K |
| EastAsianWidth.txt | https://www.unicode.org/Public/UCD/latest/ucd/EastAsianWidth.txt | 200K |
| PropertyValueAliases.txt | https://www.unicode.org/Public/UCD/latest/ucd/PropertyValueAliases.txt | 82K |
| BidiTest.txt (test) | https://www.unicode.org/Public/UCD/latest/ucd/BidiTest.txt | 7.6M |
| BidiCharacterTest.txt (test) | https://www.unicode.org/Public/UCD/latest/ucd/BidiCharacterTest.txt | 6.6M |
| GraphemeBreakProperty.txt | https://www.unicode.org/Public/UCD/latest/ucd/auxiliary/GraphemeBreakProperty.txt | 98K |
| GraphemeBreakTest.txt (test) | https://www.unicode.org/Public/UCD/latest/ucd/auxiliary/GraphemeBreakTest.txt | 134K |
| LineBreakTest.txt (test) | https://www.unicode.org/Public/UCD/latest/ucd/auxiliary/LineBreakTest.txt | 3.0M |
| emoji-data.txt | https://www.unicode.org/Public/UCD/latest/ucd/emoji/emoji-data.txt | size not shown (needed for Extended_Pictographic) |
| DerivedBidiClass.txt | under .../ucd/extracted/ (directory seen, file not listed) | not shown |

Test-file locations confirmed by https://www.unicode.org/reports/tr41/ (Tests14, Tests9, Tests29). The tests are not exhaustive; they cover pairs of property values with a representative character.

Formats (UAX #44 section 4.2, https://www.unicode.org/reports/tr44/): fields separated by `;`; `#` starts a comment to end of line; code points in hex without `U+`; ranges `X..Y`; `@missing` lines give defaults; leading and trailing spaces are not significant.

Test-file formats (BidiTest, BidiCharacterTest, LineBreakTest, GraphemeBreakTest): NOT verified. I did not open the test files or their header comments, and the conformance sections of UAX #9, #14 and #29 were cut off in my reads. Read the file headers before writing a parser.

## (6) Licence: can data or generated tables ship in a PolyForm Noncommercial repo?
- https://www.unicode.org/license.txt (Unicode License v3): permission "free of charge" to use, copy, modify, merge, publish, distribute data files and software. Condition, quoted: "provided that either (a) this copyright and permission notice appear with all copies of the Data Files or Software, or (b) this copyright and permission notice appear in associated Documentation." No-warranty clause. Name clause: the copyright holder's name may not be used to promote sales without written authorization.
- https://www.unicode.org/copyright.html: data files and software are under Unicode License v3. Copyright line: "Copyright © 1991-Present Unicode, Inc." The Terms of Use say that incorporating Unicode Products into another product needs written permission "except where otherwise more broadly permitted or licensed". The License v3 grant is that broader permission, so the two pages read together.
- My reading (not legal advice): shipping the raw data files, or tables generated from them, inside a PolyForm Noncommercial repo is allowed if the Unicode copyright line and the License v3 text (or a pointer to it) ship with them, for example in a THIRD-PARTY-NOTICES file or a header in generated files. The PolyForm licence covers C2O's own code; the Unicode files keep their own licence. Confirm with a lawyer if the repo is public.

## (7) Table sizes and a lookup structure (my suggestion)
- Code space: 0x0 to 0x10FFFF = 1,114,112 code points. Assigned in 18.0.0: 172,808 (from the 18.0.0 page).
- Properties per code point: one byte for LB class (about 40 values), one byte for Bidi class (about 23 values), one byte for GCB, plus flag bits (Bidi_Mirrored, bracket type, Extended_Pictographic, InCB Linker/Consonant/Extend, East Asian Width F/W/H, Pi/Pf/Mn/Mc/Lu/Cn). Pack the flags into a second byte.
- **Suggested two-stage table (my design, not from the spec):**
  - Stage 1: index array of 0x110000 >> 8 = 4352 entries, uint16 each = about 8.5 KB. Entry = block number.
  - Stage 2: unique blocks of 256 entries (one byte each, or 2 bytes if flags are packed). A 256-byte block costs 256 B (512 B for 2-byte entries).
  - Total = 8.5 KB + (unique blocks × 256 B). The unique-block count is unknown until generated; the generator should print it. Expect it to be small, because most of the space is unassigned and shares blocks.
  - Lookup: `class = stage2[stage1[cp >> 8] * 256 + (cp & 0xFF)]`.
  - If the block count goes over 65535, use uint32 indices.
- Rule tables are small once compiled. The LB pair table for the non-contextual pairs is 40 × 40 bytes, about 1.6 KB.

## Unverified
- Exact text of LB1 beyond the excerpt, LB12a (fetched as `[^SP HY HH] × GL`; the spec may also list BA, so check), and the body of LB19a (not read at all).
- Exact text of Table 1 and the full LB9/LB10 wording (the excerpt is partly paraphrased).
- Whether the bidi bracket-stack overflow rule yields "no pairs" for the whole sequence or only the rest (I read a summary, not the BD16 text).
- Bidi rules X1-X10, W, N and I are paraphrased; the tr9-52 fetch was cut at 100000 characters, so BD rules and section 5 were not read.
- The fast-path claim in section 3 is my inference; verify with BidiTest.txt before use.
- Format of BidiTest.txt, BidiCharacterTest.txt, LineBreakTest.txt and GraphemeBreakTest.txt (not opened).
- Exact contents and format of GraphemeBreakProperty.txt, emoji-data.txt and PropertyValueAliases.txt (only names and sizes seen). UAX #44 was read only to character 100000 of 216724.
- Whether Extended_Pictographic is in emoji-data.txt and Cn is in UnicodeData.txt (from prior knowledge, not checked on these pages).
- DerivedBidiClass.txt location (I believe under `extracted/`; the directory listing did not expand it).
- Legal reading in section 6 is my interpretation of the two Unicode pages, not a legal opinion.
- Two-stage table sizes beyond the stage-1 count are estimates.
- Directory listing sizes are as shown on the page, not checked against the files.

## Sources
- https://www.unicode.org/versions/latest/ (opened; redirects to 18.0.0 page): latest version.
- http://www.unicode.org/versions/Unicode18.0.0/ (opened 2026-12-23): 18.0.0, "2026 September 16", 13,007 new characters, 172,808 total; UCD directory link.
- https://www.unicode.org/reports/tr14/ and https://www.unicode.org/reports/tr14/tr14-57.html (opened; UAX #14 rev 57, 2026-09-01, Unicode 18.0.0; rules, classes, section 5.1 tailorable list, section 10 testing mention; the conformance section itself was not reached).
- https://www.unicode.org/reports/tr9/ and https://www.unicode.org/reports/tr9/tr9-52.html (opened; UAX #9 rev 52, 2026-09-01; rules P1-L4, max_depth 125, bracket stack 63; first 100000 characters only).
- https://www.unicode.org/reports/tr29/ and https://www.unicode.org/reports/tr29/tr29-49.html (opened; UAX #29 rev 49, 2026-09-01; GB1-GB999, GB9c applies to extended clusters, conformance pointer to UAX #41).
- https://www.unicode.org/reports/tr41/ (opened; title "Unicode Standard Annex #41", dated 2026-10-01; lists test files and URLs for Tests14, Tests9, Tests29).
- https://www.unicode.org/reports/tr44/ (opened; UAX #44 rev 38, 2026-09-02; file format conventions section 4.2; first 100000 characters only).
- https://www.unicode.org/license.txt (opened; Unicode License v3 permission and notice text).
- https://www.unicode.org/copyright.html (opened; Terms of Use and copyright line).
- https://www.unicode.org/Public/UCD/latest/ucd/ (directory listing, opened; file names and sizes; dated 2026-09-01).
- https://www.unicode.org/Public/UCD/latest/ucd/auxiliary/ (directory listing, opened; GraphemeBreakProperty.txt 98K, GraphemeBreakTest.txt 134K, LineBreakTest.txt 3.0M).
- https://www.unicode.org/Public/UCD/latest/ucd/ReadMe.txt (opened; "version 18.0.0", © 2026 Unicode, Inc.; no format conventions in the excerpt).
