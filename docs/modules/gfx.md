# c2o-gfx: the CPU drawing library (G6)

The first piece of the desktop
([research/desktop/RESEARCH.md](../../research/desktop/RESEARCH.md),
milestone G6). See [decision 016](../decisions/016-gfx-cpu-drawing-library.md)
for the why. It draws into memory; putting that on a screen is the caller's job
(`/bin/paint` and `/bin/textdemo` use `/dev/display0`).

## What G6 adds
- **`user/lib/gfx/`**: a freestanding C library (only `memset`/`memcpy`
  from outside, memory from a caller's allocator) for paths, fills, strokes,
  clips, images, gradients and blending in 16-bit linear light.
- **`mk/gfx.mk`**: its host tests, a benchmark and a freestanding check.
  `make -f mk/gfx.mk test-gfx` runs on its own; the root Makefile includes
  it after `HOST_TESTS`, so the tests also run in `make test-host`.
- **`tests/host/gfx/`**: five test programs (1,047 checks, a 300,000-path
  rasteriser fuzz and a 20,000-target canvas fuzz under ASan/UBSan with
  float-cast checks, any sanitizer report fatal), three golden scenes, the
  speed table, mutation checks. The glass material added a sixth program,
  `test_gfx_glass` ([glass.md](glass.md)).

## Files
| File | What |
|---|---|
| `gfx.h` | The public API: images, colours, matrices, maths, paths, paints, strokes, the canvas. |
| `gfx_internal.h` | Shared by the library and its tests: `gfx_mul16`, the colour tables, row loads/stores, blend kernels, the rasteriser. |
| `gfx_math.c` | sin, cos, exp2, log2, pow, atan2 (our own series, deterministic), floor/ceil/sqrt (single IEEE instructions), 2D matrices. |
| `gfx_color.c` | sRGB tables, premultiplied 8-bit ↔ RGBA16 rows, conversion with dither, the six blend modes (src-over also in NEON). |
| `gfx_path.c` | Path building, rectangles, ellipses, arcs, and Twinlight's continuous-curvature rounded rectangle. |
| `gfx_raster.c` | Flattening and the exact-area coverage rasteriser. |
| `gfx_stroke.c` | Strokes as contours: caps, joins, exact inner corners. |
| `gfx_canvas.c` | The canvas: state stack, clips and masks, paints and draw calls, fast paths. |

## Pixels and colour
| Format | Layout | Meaning |
|---|---|---|
| `GFX_ARGB8888` | `uint32` A<<24 \| R<<16 \| G<<8 \| B | premultiplied, sRGB-encoded (client buffers) |
| `GFX_XRGB8888` | same | alpha ignored on load, written as 0xFF |
| `GFX_A8` | `uint8` | coverage (masks, glyphs) |
| `GFX_RGBA16` | 4 × `uint16` R, G, B, A | premultiplied, **linear** light (the server and the material) |

- Every draw blends in RGBA16 linear light: a run of covered pixels is
  loaded (8-bit pixels: unpremultiplied in 8 bits, decoded through
  `gfx_dec8`, premultiplied in 16 bits), blended, stored (encoded through
  `gfx_enc16`, 8.8 fixed point, rounded or dithered). Pixels with zero
  coverage are never touched.
- `gfx_convert(dst, src, dither)` copies between formats; dither is a
  triangular ±1 code from a fixed 64x64 tile per channel (mean kept, same
  pattern everywhere).
- `gfx_color_from_argb(0xAARRGGBB)` takes a non-premultiplied sRGB colour
  (what designers write); `gfx_color_to_argb` goes back.
- Blend modes on premultiplied linear values: src-over, src, clear,
  multiply, screen, plus; coverage scales the source (src-over, plus) or
  mixes the result with the destination (the others). Multiply rounds its
  exact three-term sum once.

## Paths and shapes
- `move_to`, `line_to`, `quad_to`, `cubic_to`, `close`. A segment with no
  open subpath starts at the last subpath's start (after a close) or at
  (0, 0); two moves in a row keep the second. A non-finite number, a
  refused allocation or more than 4M points poisons the path (`error`,
  sticky until `gfx_path_reset`); drawing a poisoned path draws nothing and
  reports its error.
- `gfx_path_rect`, `gfx_path_ellipse` (four cubics), `gfx_path_arc`
  (cubics of at most 90°, handles 4/3·tan(sweep/4)·r).
- `gfx_path_round_rect(x, y, w, h, radius, smoothing)`: corners with
  continuous curvature. Smoothing 0 is a plain quarter circle; above 0 each
  corner is an arc of radius R between two cubic ramps that start with
  curvature 0 on the edge and reach 1/R at the arc (the construction and how
  its two free parameters were chosen are in decision 016 and the comment at
  the top of `gfx_path.c`). A corner reaches R·g(s) along each edge
  (g(0) = 1, g(1) ≈ 2.1); when the rectangle is too small, smoothing is
  lowered first, then the radius.

## The rasteriser
- Lines are kept relative to the clip, y snapped to 1/256 pixel, clipped in
  y to one pixel around the clip; curves are flattened to 0.05 device
  pixel (at most 1,024 steps each), or replaced by their chord when their
  hull lies wholly outside the clip.
- Each line piece in a pixel row writes "the part of my column right of me"
  and "the rest" into an accumulation row; a running sum gives coverage
  (one full pixel = 65,536). Pieces are rounded with a running total, so a
  closed outline's row sums are exactly zero.
- Rows are processed in bands of 32; each row reports one span from its
  first to its last touched column (to the clip's edge when something lay
  right of it). The accumulation buffer is cleared while it is read.
- Nonzero: `min(|sum|, 1)`; even-odd: a triangle fold. Exact for outlines
  that don't overlap themselves inside one pixel.
- **Bounded work:** a sweep first estimates its cost (the rows and columns
  each line crosses, one pass over the lines per band, the spans) and
  refuses with `GFX_ELIMIT` above `GFX_MAX_WORK` (6.4e7 pixel steps, about
  0.3 s on one M3 core), drawing nothing; at most 1M lines per draw. A
  hostile client can't stall the compositor with one path.
- A path written straight into `gfx_path` (no leading move, no close) is
  still closed subpath by subpath; null arrays or counts that don't match
  are `GFX_EINVAL`.

## Strokes
`gfx_stroke { width, cap, join, miter_limit }`, stroked in user space then
transformed (a non-uniform scale stretches the pen). Caps: butt, square,
round; joins: miter (falls back to bevel above the limit), bevel, round. A
zero-length subpath with round or square caps is a dot. Width ≤ 0 draws
nothing; a non-finite width or limit is an error. No dashes yet.

## The canvas
- `gfx_canvas_init(c, target, allocator)` allocates its scratch (an
  accumulation band, one row each of coverage, destination and source, and
  the rasteriser); `gfx_canvas_free` releases everything, masks included.
- State: matrix, device clip rect, optional A8 mask; `gfx_save` /
  `gfx_restore` (16 deep; deeper saves are counted, set `GFX_ELIMIT`, and
  restore nothing; freeing is safe at any depth). `gfx_clip_path` multiplies
  a new mask into the current one (each level owns the mask it made); if it
  fails (bad path, no memory, too much work) the clip becomes empty, so a
  draw meant to stay inside a shape never escapes it.
- Draws: `gfx_fill_path`, `gfx_stroke_path`, `gfx_fill_rect`,
  `gfx_fill_mask` (an A8 mask at a device position: glyphs and icons),
  `gfx_draw_image` (through a matrix, nearest or bilinear, opacity),
  `gfx_clear` (whole clip, ignores the mask).
- Paints: solid (premultiplied linear, refused if not premultiplied),
  image (any format, clamped at its edges), linear and radial gradients (up
  to 16 stops interpolated in linear light into a 256-entry table; a
  degenerate gradient is its last stop). Every paint has an opacity.
- `error` holds the first failure; a failed draw draws nothing; later draws
  still work.

## Tests
`make -f mk/gfx.mk test-gfx` (ASan/UBSan, about 15 s on the M3):
| Program | Checks |
|---|---|
| `test_gfx_math` | sqrt exact; sin/cos within 4e-7 to \|x\| ≤ 1000; exp2/log2/pow/atan2 within 1e-14..1e-13 of libm; matrices and inverses |
| `test_gfx_color` | both tables against the IEC formulas; every 8-bit value round-trips; `gfx_mul16` exact on 4M pairs; all six blend modes against a double reference (±2), NEON = scalar bit for bit; row loads/stores per format; dither keeps the mean (±0.03 code), never moves more than one code, is deterministic |
| `test_gfx_path` | building rules, sticky errors, refusing allocators; ellipse and arc samples on the curve; the rounded rectangle at 11 smoothings and when shrunk: inside its box, tangent-continuous, ramps with curvature 0 → 1/R and never decreasing |
| `test_gfx_raster` | exact coverage of aligned and half-pixel rects; 2,000 random triangles' coverage = their (y-snapped) area within 0.005 px²; a circle within 0.2 %; mirror symmetry; nonzero vs even-odd; clips; 1e9 coordinates; integer shifts move pixels exactly; determinism; refused allocations; a 300,000-path fuzz (curves, NaN, huge values, random matrices and clips) |
| `test_gfx_canvas` | exact fills, untouched outside; linear-light translucency; opacity; rect and path clips, nested, save/restore depth; matrices; blend modes; masks; images (1:1 exact, bilinear in linear light, bad images refused); gradients; strokes against exact areas (butt/square/round caps, miter − bevel = 2 px², closed rect 22² − 18², circle 2πrw within 0.5 %, dots); RGBA16 target = 8-bit target within one code; three golden scenes (exact hashes, frozen after looking at them: `make -f mk/gfx.mk gfx-goldens` writes them as PPM); a 20,000-target fuzz over all formats checking nothing outside the clip changes |

The freestanding check (`build/user/gfx/freestanding.ok`) compiles the
library with the user-program flags for `aarch64-none-elf` and fails on any
outside symbol but `memset` and `memcpy`.

**Mutation checks** (`tests/host/gfx/mutate.py`, on a scratch copy outside
the checkout, `nice -n 15`): 49 mutants across every file (series
coefficients, rounding, table construction, blend formulas, NEON, dither,
corner geometry, rasteriser conservation and clipping, stroker joins and
caps, canvas state and masks, the review's fixes), all caught. The first
run caught 35 of 50: nine survivors showed real gaps (exact rounding of
8-bit unpremultiply and A8 stores, a corner too big for its rectangle,
image and solid opacity, translucent gradient stops, hand-written paths,
the inner-corner bound, and that UBSan only printed), each closed with a
test; five mutants didn't compile and were rewritten. One is equivalent
and left out: stroking a closed two-point path as two loops instead of one
draws the same pixels.

## Speed
`make -f mk/gfx.mk bench-gfx` prints the single-thread table (1920x1080,
best of 15). Numbers from the M3 are in [the speed section of decision
016](../decisions/016-gfx-cpu-drawing-library.md#speed-m3-one-core).

## Review (Sonnet, high)
Fixed with a test each: `gfx_canvas_free` after more than 16 saves read
past the save stack and freed the rasteriser twice; a failed path clip
left the old clip in place (now fails closed); three double-to-integer
conversions of hostile numbers (bilinear weights at 1e30, a 1e16-wide
round pen, sin/cos of 1e30) were undefined (the tests now build with
`-fsanitize=float-cast-overflow`); dots had the opposite winding to other
stroke contours (a dot on a line punched a hole); a round join at a
180-degree reversal turned inwards; a closed two-point path got caps
instead of joins; a sweep had no work bound; hand-written paths without a
move weren't closed; an overflowing matrix product was accepted;
`gfx_clear` took a non-premultiplied colour; a close after a lone move
dropped the move. Determinism no longer rests on the build flag alone
(`#pragma STDC FP_CONTRACT OFF` in every file). The canvas fuzz now feeds
NaN, infinities and 1e30-sized matrices, widths and radii, leaves saves
unbalanced, and counts allocations (none may be left after
`gfx_canvas_free`).

## Limits
No dashes, no hairlines, no mipmapped downscaling; bilinear sampling and
the non-src-over blend modes are scalar; one thread; `gfx_init` must run
before a second thread draws. A path clip's mask is the size of the target
(O(width × height) per `gfx_clip_path`); curves get at most 1,024 steps, so
an enormous curve (radius around 10^6 pixels, partly on screen) is coarser
than 0.05 px. Text (G7) arrives as A8 masks through `gfx_fill_mask`.
