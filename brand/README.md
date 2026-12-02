# brand/

The C2O mark: logo files, colours, construction and how to use them.
Nothing in the kernel build reads this folder; the kernel's boot-screen
drawing copies the coordinates below.

## The mark

Two hexagons stand side by side on their corners: **steel** on the left,
**blue** on the right, and the part where they cross is **navy**. The
name is spelled across the three fields:

- **C** on the steel hexagon. It is navy on steel and turns white where
  its tips cross into the navy overlap, split exactly on the overlap's
  edge.
- **2** in the middle of the overlap, white.
- **O** on the blue hexagon, white.

The letters are drawn for C2O and are not set from a font. Every letter
uses one stroke weight and the hexagon's own angles: edges at 30°, 90°
and 150°, the 2's diagonal at 60°, and terminals cut along the same lines.
The C and the O are hexagons themselves.

There are two marks:

| Mark | Use it for | Files |
|---|---|---|
| **Full mark** (C · 2 · O) | 96 px wide and up: boot screen, website header and hero, app icons, social images, print | `c2o-mark.svg`, `png/c2o-mark-*.png`, `web/apple-touch-icon.png`, `web/icon-*.png` |
| **Small mark** (one C) | under 96 px: favicons, tray and menu icons, tabs, small buttons | `c2o-mark-small.svg`, `png/c2o-mark-small-*.png`, `web/favicon.*` |

At 32-64 px the white tips of the full mark's C separate from the navy C and read
as a colon, and at 16 px the three letters merge. The small mark keeps
one large C and stays readable at 16 px.

## Files

| File | What |
|---|---|
| [c2o-mark.svg](c2o-mark.svg) | Full mark, vector. Each region is its own path: `hexA`, `hexB`, `overlap` (drawn as a path, not a blend), `C-steel`, `C-overlap`, `2`, `O`. |
| [c2o-mark-small.svg](c2o-mark-small.svg) | Small mark, vector: `hexA`, `hexB`, `overlap`, `C`. |
| [c2o-mark-mono.svg](c2o-mark-mono.svg), [c2o-mark-small-mono.svg](c2o-mark-small-mono.svg) | One colour: the outline of both hexagons with the letters cut out. Black in the file; change the one `fill` for any other colour. |
| [c2o-mark-geometry.json](c2o-mark-geometry.json) | Every region of both marks as polygons, in paint order, with colours. |
| `png/c2o-mark-{16,32,64,128,256,512,1024}.png` | Full mark, square, transparent, mark as wide as the square. Use 128 and up (see above). |
| `png/c2o-mark-small-{16,32,48,64,128,256,512,1024}.png` | Small mark, square, transparent. |
| `png/c2o-mark-mono-{black,white}-512.png`, `png/c2o-mark-small-mono-{16,32,512}.png` | One-colour versions, transparent. |
| `web/favicon.ico` | Small mark at 16, 32 and 48 px. |
| `web/favicon.svg` | Small mark, vector, for browsers that take SVG icons. |
| `web/apple-touch-icon.png` | 180 × 180, full mark on black (home-screen icon). |
| `web/icon-192.png`, `web/icon-512.png` | Full mark on black, for a web app manifest. |
| [c2o-mark-choices.png](c2o-mark-choices.png) | The options Lao chose from (2026-12-01): A and B round letters, C hex letters (picked, with white tips), D a navy C that stays on steel, S the small mark. |
| [logo-directions.png](logo-directions.png) | The first directions (2026-11-30); Lao picked "Twin hex", which this mark grew from. |
| [tools/](tools/) | The scripts that build every file here (see "Rebuilding"). |

## Colours

| Name | Hex | Where |
|---|---|---|
| Steel | `#A8B9CC` | left hexagon |
| Blue | `#00599C` | right hexagon |
| Navy | `#003F7A` | the overlap, and the C on steel |
| White | `#FFFFFF` | letters on navy and blue, and the C's tips |
| Black | `#000000` | background of the boot screen and icons |

Contrast (WCAG ratio):

| Pair | Ratio |
|---|---|
| Navy C on steel | 5.26 : 1 |
| White on navy | 10.54 : 1 |
| White on blue | 7.22 : 1 |
| Steel on black | 10.48 : 1 |
| Blue on white | 7.22 : 1 |
| White on steel (why the C isn't white there) | 2.00 : 1 |

## Construction

Units: the mark is 260 units tall. y runs down.

- **Hexagons:** regular, standing on a corner, circumradius R = 130
  (centre to corner), apothem a = R·√3/2 = 112.583 (centre to a side).
- **Full mark:** centres at (112.583, 130) and (214.150, 130), so
  101.567 apart (0.781 R). The mark is 326.733 × 260.
- **Overlap:** the hexagon with corners (101.567, 65), (163.367, 29.320),
  (225.167, 65), (225.167, 195), (163.367, 230.680), (101.567, 195).
- **Letters:** height 84 for the C and O (corner to corner, centred on
  y = 130) and 80 for the 2 (y 90 to 170). Stroke 19 for all three.
- **C:** a hexagon ring (outer circumradius 42, the inner side 19 in)
  with its right side cut away along the rays at ±30°. Its tips reach
  15 past the overlap's left edge (x = 101.567); the part right of that
  line is white.
- **2:** width 57.6. The top follows the upper half of a hexagon, the
  right side drops, the diagonal runs at 60° to the bottom left, and a
  19-thick base closes it. Centred in the overlap (x = 163.367).
- **O:** a hexagon ring like the C, uncut.
- **Spacing:** 18 from the C's tips to the 2, 14 from the 2 to the O.
- **Small mark:** centres 59.8 apart (0.46 R), so the mark is 284.967 ×
  260. One white C: circumradius 54, stroke 24.43, centred in the overlap
  and nudged 4 right (its open side looks lighter).

### Coordinates

Paint in this order; each later region covers the earlier ones. Fill
with the even-odd rule (only the O has a hole). Every edge is straight,
so a polygon fill with any coverage method draws the mark exactly; the
same data is in [c2o-mark-geometry.json](c2o-mark-geometry.json).

Full mark (326.733 × 260):

```
hexA      #A8B9CC  112.583,0 225.167,65 225.167,195 112.583,260 0,195 0,65
hexB      #00599C  214.15,0 326.733,65 326.733,195 214.15,260 101.567,195 101.567,65
overlap   #003F7A  101.567,65 163.367,29.32 225.167,65 225.167,195 163.367,230.68 101.567,195
C-steel   #003F7A  101.567,100.34 80.194,88 43.82,109 43.82,151 80.194,172 101.567,159.66
                   101.567,142.34 97.567,140.03 80.194,150.061 62.82,140.03 62.82,119.97
                   80.194,109.939 97.567,119.97 101.567,117.66
C-overlap #FFFFFF  101.567,117.66 116.567,109 101.567,100.34
                   (second ring) 101.567,159.66 116.567,151 101.567,142.34
2         #FFFFFF  134.567,170 192.167,170 192.167,151 175.075,151 192.167,139.442
                   192.167,106.628 163.367,90 139.317,103.885 148.817,120.34
                   163.367,111.939 173.167,117.597 173.167,129.354 134.567,155.456
O         #FFFFFF  242.54,88 278.913,109 278.913,151 242.54,172 206.167,151 206.167,109
                   (hole) 242.54,109.939 225.167,119.97 225.167,140.03 242.54,150.061
                   259.913,140.03 259.913,119.97
```

Small mark (284.967 × 260):

```
hexA      #A8B9CC  112.583,0 225.167,65 225.167,195 112.583,260 0,195 0,65
hexB      #00599C  172.383,0 284.967,65 284.967,195 172.383,260 59.8,195 59.8,65
overlap   #003F7A  59.8,65 142.483,17.263 225.167,65 225.167,195 142.483,242.737 59.8,195
C         #FFFFFF  193.249,103 146.483,76 99.718,103 99.718,157 146.483,184 193.249,157
                   168.82,142.896 146.483,155.792 124.147,142.896 124.147,117.104
                   146.483,104.208 168.82,117.104
```

To draw at height h pixels, multiply every coordinate by h / 260.

## Using the mark

- **Background:** black first (the boot screen, icons, dark pages). White
  works too. On a photo or a colour, use the one-colour version.
- **Clear space:** keep a margin of at least a quarter of the mark's
  height (65 units) free on every side.
- **Size:** the full mark at 96 px wide and up, the small mark below.
- **Keep it flat:** no gradients, glows, bevels, shadows, outlines or
  transparency effects. Don't recolour single parts, stretch it, rotate
  it, or set the letters in a font instead.
- **One colour:** use `c2o-mark-mono.svg` (or the small one) in a single
  colour where the five colours can't be printed or shown.

## Rebuilding

The geometry lives in `tools/mark.py` (letters and layout) and
`tools/geom.py` (lines, arcs, clipping). `FINAL` in `mark.py` is the
chosen mark; `VARIANTS` and `REFINED` are the options it was picked from.

```
cd brand/tools
python3 mark.py                       # print spacing figures for each option
python3 export.py .. <atelier-designs-folder>   # write the SVGs, the JSON and six Atelier documents
```

Then render the PNGs from those Atelier documents ("C2O export full",
"small", "icon", "mono black", "mono white", "small mono", each
1024 × 1024) at scale size / 1024 into `png/` and `web/`, and finish with:

```
python3 export.py --pack ..           # check every PNG's size and transparency, write web/favicon.ico
```

`tools/sheet.py` draws the comparison sheets; `tools/png.py` reads and
writes PNG and ICO with the Python standard library alone.
