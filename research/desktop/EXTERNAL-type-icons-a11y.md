# C2O desktop: type, icons, text stack and accessibility (external research)

Read 2026-12-01 by a Haiku research agent. Second pass applied (font licences, axes, scripts from Google Fonts metadata and OFL files).

Legend: UNVERIFIED = not read from a primary page in these passes. Do not ship on an UNVERIFIED value without checking the primary source.

Source notes: Google Fonts specimen pages (fonts.google.com/specimen/...) returned only the page title, so they could not be used. The Google Fonts CSS API served legacy static instances without axes, so it was not used for axes. Axis, subset, licence and copyright data below come from the per-family METADATA.pb files in github.com/google/fonts (ofl/<family>/METADATA.pb). Those files do not carry version numbers or tabular-figure data, so those stay UNVERIFIED.

---

## 1. UI sans families

| Name | Licence | RFN | Version / date | Axes (METADATA) | Scripts (METADATA subsets) | tnum | Size | URL |
|---|---|---|---|---|---|---|---|---|
| Inter | SIL OFL 1.1 (METADATA "OFL"). Copyright (METADATA): "Copyright 2016 The Inter Project Authors (https://github.com/rsms/inter)" | CONFLICT. METADATA lists none. Repo README (read) says "Inter" is a Reserved Font Name held by RSMS. OFL.txt not opened: LICENSE.txt returned 404 at two paths. Treat as YES until OFL.txt is read | 4.1 tagged "16 Nov" (latest, read); 4.0 "20 Nov" (read). Year not shown on page; UNVERIFIED | YES, opsz 14 to 32 plus wght 100 to 900 (METADATA). Italic file also has opsz,wght. Settled: opsz present | cyrillic, cyrillic-ext, greek, greek-ext, latin, latin-ext, menu, vietnamese | UNVERIFIED | Inter[opsz,wght].ttf size UNVERIFIED | https://github.com/rsms/inter |
| Geist (Vercel) | SIL OFL 1.1 (copyright line read from repo OFL.txt: "Copyright 2026 The Geist Project Authors (https://github.com/vercel/geist-font)"). METADATA copyright 2024 | NO. OFL.txt (read) declares no Reserved Font Name; METADATA lists none | Latest GitHub release: v1.9.2, dated "06 Nov" (read). Year UNVERIFIED (search snippet says 2026-11-08) | wght 100 to 900 only (METADATA). No opsz | cyrillic, cyrillic-ext, latin, latin-ext, menu, vietnamese. No Greek | UNVERIFIED | Geist[wght].ttf size UNVERIFIED | https://github.com/vercel/geist-font |
| IBM Plex Sans | SIL OFL 1.1 (repo LICENSE read: "OFL") | YES. LICENSE (read): "Copyright © 2017 IBM Corp. with Reserved Font Name "Plex"". METADATA copyright 2019 IBM Corp. | UNVERIFIED | wdth 75 to 100 and wght 100 to 700 (METADATA). No opsz | cyrillic, cyrillic-ext, greek, latin, latin-ext, menu, vietnamese | UNVERIFIED | IBMPlexSans[wdth,wght].ttf size UNVERIFIED | https://github.com/IBM/plex |
| Manrope | SIL OFL 1.1 (METADATA "OFL") | NO (METADATA lists none) | UNVERIFIED | wght 200 to 800 (METADATA). No opsz | cyrillic, cyrillic-ext, greek, latin, latin-ext, menu, vietnamese | UNVERIFIED | UNVERIFIED | https://github.com/googlefonts/manrope |
| Figtree | SIL OFL 1.1 (METADATA "OFL") | NO (METADATA lists none) | UNVERIFIED | wght 300 to 900 (METADATA). No opsz | latin, latin-ext, menu. No Cyrillic, Greek or Vietnamese subset | UNVERIFIED | UNVERIFIED | https://github.com/erikdkennedy/figtree |
| Instrument Sans | SIL OFL 1.1 (METADATA "OFL") | NO (METADATA lists none) | UNVERIFIED | wdth 75 to 100 and wght 400 to 700 (METADATA). No opsz | latin, latin-ext, menu. No Cyrillic, Greek or Vietnamese subset | UNVERIFIED | UNVERIFIED | https://github.com/Instrument/instrument-sans |
| Hanken Grotesk | SIL OFL 1.1 (METADATA "OFL") | NO (METADATA lists none) | UNVERIFIED | wght 100 to 900 (METADATA). No opsz | cyrillic-ext, latin, latin-ext, menu, vietnamese. No Greek or basic Cyrillic subset | UNVERIFIED | UNVERIFIED | https://github.com/marcologous/hanken-grotesk |
| Onest | SIL OFL 1.1 (METADATA "OFL") | NO (METADATA lists none) | UNVERIFIED | wght 100 to 900 (METADATA). No opsz | cyrillic, cyrillic-ext, latin, latin-ext, math, menu, symbols, vietnamese. No Greek subset | UNVERIFIED | UNVERIFIED | https://github.com/simpals/onest |
| Public Sans | UNVERIFIED (expected OFL) | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED |
| Schibsted Grotesk | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED |
| Host Grotesk | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED |
| Mona Sans / Hubot Sans | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED |

Optical sizing summary: only Inter has an opsz axis among the families read. Geist has none, so Geist needs a separate display cut or a single-size UI setting.

Tabular figures: no family above has a tnum result yet. A tnum check needs the GSUB feature list from each font file, which these passes did not open.

Sources read: https://github.com/rsms/inter (licence line, RFN statement, releases); https://github.com/rsms/inter/releases (tags 4.1 "16 Nov", 4.0 "20 Nov", and release notes for 4.0 and 4.0-beta9h stating six "Display" designs assigned to an opsz axis); https://github.com/vercel/geist-font/releases/latest (v1.9.2); https://raw.githubusercontent.com/google/fonts/main/ofl/{inter,geist,geistmono,ibmplexsans,figtree,manrope,instrumentsans,hankengrotesk,onest}/METADATA.pb; https://raw.githubusercontent.com/vercel/geist-font/main/OFL.txt; https://raw.githubusercontent.com/IBM/plex/master/LICENSE.txt.

Inter opsz settled: YES. Release notes for 4.0 (read) say six "Display" designs are "assigned to an opsz variable-font axis". The repo README statement that a Display subfamily is "planned" is stale. Google metadata (read) confirms opsz 14 to 32 in the variable font.

---

## 2. Monospace

| Name | Licence | RFN | Version / date | Axes (METADATA) | Scripts (METADATA subsets) | Box-drawing / powerline | Notes |
|---|---|---|---|---|---|---|---|
| JetBrains Mono | SIL OFL 1.1 (METADATA "OFL"; OFL.txt read, copyright "Copyright 2020 The JetBrains Mono Project Authors (https://github.com/JetBrains/JetBrainsMono)") | NO (OFL.txt read: no RFN after the copyright line) | UNVERIFIED | wght 100 to 800 (METADATA). No italic axis in the variable file set (separate JetBrainsMono-Italic[wght].ttf) | cyrillic, cyrillic-ext, greek, latin, latin-ext, menu, vietnamese | UNVERIFIED (not checked in font file) | Static instances also published (read) |
| Geist Mono | SIL OFL 1.1 (METADATA "OFL"; repo copyright "Copyright 2024 The Geist Project Authors (https://github.com/vercel/geist-font.git)") | NO (METADATA lists none; repo OFL.txt read: none declared) | v1.9.2 with Geist (see section 1) | wght 100 to 900 (METADATA) | cyrillic, cyrillic-ext, latin, latin-ext, menu, symbols2, vietnamese. No Greek | UNVERIFIED |
| IBM Plex Mono | SIL OFL 1.1 (same repo as Plex Sans; LICENSE read) | YES, same "Plex" RFN as Plex Sans (repo LICENSE read) | UNVERIFIED | UNVERIFIED (Plex Mono metadata not read) | UNVERIFIED | UNVERIFIED | Plex Mono file name and axes not read |
| Commit Mono | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |
| Iosevka | UNVERIFIED (expected SIL OFL 1.1) | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |
| Cascadia Code | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |

Box-drawing (U+2500 to U+257F) and powerline (U+E0A0 to U+E0D4 range) coverage is UNVERIFIED for every row. A terminal should fall back to a second monospace for these glyphs if the primary lacks them.

---

## 3. Fallback coverage and emoji

| Name | Licence | RFN | Version / date | Size | Notes |
|---|---|---|---|---|---|
| Noto Sans / Noto Serif (Latin, Greek, Cyrillic, Vietnamese) | UNVERIFIED (expected OFL 1.1) | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |
| Noto Sans CJK | SIL OFL 1.1 (read from notofonts/noto-cjk Sans/LICENSE: "This Font Software is licensed under the SIL Open Font License, Version 1.1."). The licence file has no copyright line in the fetched text | NO (no RFN declared in the fetched text) | Latest release tag and date: UNVERIFIED (repo Releases section empty on fetch) | UNVERIFIED. One region OTF size was not read (google/fonts notosanscjkjp path returned 404) | Repo covers Sans and Serif (read). Source Han Sans is the upstream design; not confirmed on this page |
| Noto Serif CJK | Expected OFL 1.1 (Serif/LICENSE not read) | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |
| Noto Color Emoji | SIL OFL 1.1 (read from googlefonts/noto-emoji LICENSE: "This Font Software is licensed under the SIL Open Font License, Version 1.1."; copyright "Copyright 2013 Google LLC") | NO (no RFN named after copyright, read) | UNVERIFIED | UNVERIFIED | Colour glyph format UNVERIFIED |
| Twemoji (graphics) | CC-BY 4.0 (read) | UNVERIFIED (not applicable) | README says v14.0; CDN example 14.0.3 (read). No release tag shown on the repo | UNVERIFIED | Code is MIT (read). Attribution required for the graphics |

Recommendation (reasoning, not sourced): ship Latin, Greek, Cyrillic and Vietnamese fallback by default. Ship CJK and colour emoji as an optional pack for minimal-RAM builds, since the CJK font is the largest item. Ship Twemoji only if the CC-BY attribution is shown in the About screen. Noto Color Emoji under OFL needs no attribution beyond the licence text.

Sources read: https://github.com/googlefonts/noto-emoji/blob/main/LICENSE (OFL 1.1, Copyright 2013 Google LLC); https://github.com/notofonts/noto-cjk (typefaces listed); https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/LICENSE (OFL 1.1); https://github.com/twitter/twemoji (CC-BY 4.0 graphics, MIT code).

---

## 4. Text stack libraries and Unicode specs

| Component | Licence | Version / date | Notes |
|---|---|---|---|
| FreeType | Dual: FreeType License (FTL, BSD-style with credit clause) OR GNU GPLv2 (read from freetype.org/license.html). FTL is compatible with GPLv3, not GPLv2 (read) | UNVERIFIED | Choose FTL to avoid GPL obligations |
| HarfBuzz | UNVERIFIED (expected MIT) | UNVERIFIED | not fetched |
| stb_truetype | Public domain / MIT alternative (general knowledge: UNVERIFIED) | UNVERIFIED | Single header |
| SheenBidi | Apache-2.0 (general knowledge: UNVERIFIED) | UNVERIFIED | Bidi |
| ICU4X | Unicode License (general knowledge: UNVERIFIED) | UNVERIFIED | Data licence differs from code licence |
| libunibreak | Zlib/MIT-style (general knowledge: UNVERIFIED) | UNVERIFIED | Line breaking |

Unicode:
- Latest version: Unicode 18.0.0, released 2026 September 16, adds 13,007 characters for a total of 172,808 (read from unicode.org/versions/Unicode18.0.0). Unicode 17.0 was 2025 September 9 (search snippet; UNVERIFIED on the blog page).
- UAX #9 (bidi), UAX #14 (line breaking), UAX #29 (segmentation), UTS #51 (emoji): version numbers at Unicode 18.0 UNVERIFIED. Pin the text stack to Unicode 18.0 once checked.

OpenType and font formats: Microsoft's OpenType specification is the reference for glyf, CFF2, gvar and COLRv1. Section numbers and versions: UNVERIFIED.

Own TrueType rasterizer size: UNVERIFIED. A coverage-based analytic-area rasterizer is typically a few hundred lines; measure before committing and do not quote a line count from this file.

Build-or-buy: C2O can write its own rasteriser and layout at no licence cost and use FreeType or HarfBuzz as reference oracles. Shipping FreeType under FTL is the cheapest correct hinting route. That is a dependency decision for Lao.

---

## 5. Icon sets (reference or fallback only)

| Set | Licence | Count | Grid | Stroke | Notes |
|---|---|---|---|---|---|
| Lucide | ISC (read: "Copyright (c) 2026 Lucide Icons and Contributors") | UNVERIFIED | UNVERIFIED | UNVERIFIED | Feather-derived icons are under MIT, "(c) 2013-present Cole Bemis" (read). Exclude them or attribute |
| Phosphor | MIT (read) | Not stated on page | Not stated | Weights exist; list not read | UNVERIFIED |
| Tabler | MIT (read) | 6898 total; 5525 outline, 1373 filled (read) | 24 x 24 (read) | 2 px default (read) | Good stroke-icon reference |
| Material Symbols | Apache-2.0 (read from google/material-design-icons) | UNVERIFIED | 20 px and 24 px pixel-grid aligned (read) | Weight 100 to 700, default 400; grade -50 to 200; fill 0 to 100 (read) | Optical size 20 to 48, default 24 (read). Good model for an axis set |
| Remix Icon | UNVERIFIED (expected Apache-2.0) | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |
| Iconoir | UNVERIFIED (expected MIT) | UNVERIFIED | UNVERIFIED | UNVERIFIED | not fetched |

Icon design guidance for an own set (general knowledge, UNVERIFIED): keyline grid on 24 px with a 2 px live-area margin; separate optical sizes 16, 20, 24 with stroke scaled per size; stroke for default state, fill for selected/active; test each icon at 16 px.

Cursor theme basics (UNVERIFIED): hotspot defined per cursor (arrow tip, I-beam centre); sizes 24, 32, 48 px; HiDPI variants at 2x. Confirm against the platform cursor spec before implementing.

---

## 6. Accessibility

WCAG 2.2 (W3C Recommendation, read from https://www.w3.org/TR/WCAG22/):
- 1.4.3 Contrast (Minimum), AA: normal text at least 4.5:1; large text at least 3:1 (read).
- 1.4.11 Non-text Contrast, AA: at least 3:1 against adjacent colours (read).
- 2.5.8 Target Size (Minimum), AA: 24 by 24 CSS px with exceptions; 24 px spacing to adjacent targets is an alternative (search snippet; wording not read).
- 2.3.3 Animation from Interactions: UNVERIFIED wording.

WCAG 3 and APCA:
- WCAG 3 is a W3C Working Draft (search snippets). Current draft status: UNVERIFIED.
- APCA's place in WCAG 3 is unresolved per draft editor's note (search snippet). Treat APCA as not normative; use WCAG 2.2 ratios as the C2O gate.

Translucent and blurred backgrounds (general guidance, UNVERIFIED): compute contrast against the worst-case background under the blur; provide a solid fallback when blur is off or prefers-reduced-transparency is set.

Media features (CSS Media Queries Level 5 status, UNVERIFIED): prefers-reduced-motion, prefers-reduced-transparency and prefers-contrast as setting names. Confirm spec status on the W3C page first.

Motion (general guidance, UNVERIFIED wording): offer a reduced-motion option; avoid parallax and flashing above 3 flashes per second (WCAG 2.3.1).

Accessibility tree: AccessKit's docs were not read in this pass (EXTERNAL-compositor.md section 8 read its "how it works" page). AT-SPI2 (Linux) and UI Automation (Windows): NOT read: UNVERIFIED.

---

## 7. Colour

Not researched beyond general knowledge. Everything here is UNVERIFIED:
- OKLab / OKLCH (Björn Ottosson's post): use for tints and palettes; keep lightness uniform across hue.
- Display P3 vs sRGB: the compositor should carry colour profiles and convert at scanout; wide-gamut content needs an sRGB fallback.
- Linear-light blending: blending alpha and blur in sRGB encoding darkens midtones and produces dim halos. Convert to linear, blend, convert back.

---

## 8. UNVERIFIED (consolidated, after second pass)

- Inter: RFN conflict (README says yes, OFL.txt not opened; METADATA says none). Year of 4.0 and 4.1 releases. Font file size. tnum.
- Geist and Geist Mono: version year (06 Nov, year UNVERIFIED; snippet 2026-11-08). File sizes. tnum. Geist Mono v1.9.2 tag is shared with Geist.
- IBM Plex Mono: axes, scripts, version, size.
- IBM Plex Sans: version, size, tnum.
- Manrope, Figtree, Instrument Sans, Hanken Grotesk, Onest, JetBrains Mono: versions, sizes, tnum, box-drawing coverage (JetBrains Mono coverage not checked in the font file).
- Public Sans, Schibsted Grotesk, Host Grotesk, Mona Sans / Hubot Sans, Commit Mono, Iosevka, Cascadia Code: all rows.
- Noto CJK: latest release tag and date; OTF file size; Serif licence file.
- Noto Serif, Noto Sans (non-CJK): all rows.
- HarfBuzz, stb_truetype, SheenBidi, ICU4X, libunibreak licences and versions.
- UAX and UTS versions at Unicode 18.0; OpenType spec section numbers.
- Own rasterizer size.
- Remix Icon, Iconoir: all rows. Lucide and Phosphor counts and grids.
- Icon sizing, stroke, cursor hotspot guidance.
- WCAG 2.3.3 and 2.3.1 wording; WCAG 3 draft status; APCA decision.
- Media Queries Level 5 status.
- AccessKit design; AT-SPI2 and UI Automation.
- Colour-space and blending guidance (section 7).
