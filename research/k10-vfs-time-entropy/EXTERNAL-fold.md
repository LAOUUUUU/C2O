# External notes: name case folding, surrogates, WTF-8, Unicode case data

**Date:** 2026-12-01 (web lookups by a Haiku research agent, condensed;
confidence High = primary source read, Medium = secondary or inferred,
Low = weak or conflicting).

## NTFS / Windows
- Each NTFS volume carries an `$UpCase` table copied from the system's data
  at format time; single-character (simple) mappings, BMP only, locale
  independent (Kaplan's blog, 2005 and 2006; Medium-High: a Microsoft
  developer's blog, not a spec). What it does with surrogate code units
  isn't documented (Low; identity is consistent with the Unicode data).
- `CompareStringOrdinal(..., bIgnoreCase=TRUE)` compares through "the
  operating system uppercase table" (learn.microsoft.com, High): Windows
  folds to **upper** case.
- Names are opaque WCHAR sequences; Windows applies no normalisation
  (learn.microsoft.com "Maximum Path Length Limitation", High). Unpaired
  surrogates are accepted by NTFS (Kaplan 2006, Medium-High).
- A component is "commonly 255 characters" (`lpMaximumComponentLength`),
  in UTF-16 units (Medium-High).
- Per-directory case sensitivity exists (`FILE_CS_FLAG_CASE_SENSITIVE_DIR`).

## APFS / HFS+
- APFS is normalisation-insensitive in both variants since High Sierra;
  case-insensitive is the macOS default; names are stored as given
  (retired Apple APFS FAQ, High). HFS+ decomposes names (Form D, Medium).
- APFS's name-length limit isn't documented (reports say 255 UTF-16 units;
  Low).

## WTF-8 (wtf-8.codeberg.page, the former simonsapin.github.io spec)
- Like UTF-8 (no overlongs, at most U+10FFFF) plus lone surrogates as
  3-byte sequences (`ED A0..BF xx`). A high surrogate's 3-byte sequence
  directly followed by a low one's is **ill-formed**: a pair must be the
  4-byte form (Medium-High).

## Unicode case data
- UnicodeData.txt field 12 is the simple uppercase mapping (one code
  point); SpecialCasing.txt holds the full, multi-character ones (UAX #44,
  High). Examples: U+0131 and U+017F uppercase to I and S; U+00DF has no
  simple uppercase; U+212A (Kelvin) has none (it is uppercase; it lowercases
  to k).
- The stability policy keeps case *pairs* stable but lets properties of
  existing characters change: a frozen table is our own guarantee, not
  Unicode's.
- Unicode 17.0 was released 2025-09-09; 18.0 on 2026-09-16 (High that it
  is out). The Mac's ICU and Python 3.15 both report 17.0 (measured here),
  so C2O's table is frozen at **17.0**: 1,198 BMP mappings, none leaving
  the BMP (measured with ICU's `u_toupper` over every unit).

## Sources
- https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file
- https://learn.microsoft.com/en-us/windows/win32/fileio/maximum-file-path-limitation
- https://learn.microsoft.com/en-us/windows/win32/api/stringapiset/nf-stringapiset-comparestringordinal
- https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-ucoderef/1ad259bc-24c4-4f3c-878b-55b8f2f69727
- https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntifs/ns-ntifs-_file_case_sensitive_information
- https://archives.miloush.net/michkap/archive/2005/01/16/353873.html
- https://archives.miloush.net/michkap/archive/2006/09/24/769540.html
- https://developer-mdn.apple.com/library/archive/documentation/FileManagement/Conceptual/APFS_Guide/FAQ/FAQ.html
- https://wtf-8.codeberg.page/
- https://www.unicode.org/reports/tr44/
- https://www.unicode.org/faq/casemap_charprop.html
- https://www.unicode.org/policies/stability_policy.html
- https://www.unicode.org/versions/Unicode17.0.0/
