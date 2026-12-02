# 016: c2o-gfx, a deterministic CPU drawing library in 16-bit linear light

**Date:** 2026-12-01 · **Status:** accepted (G6)

## Decision
- **One freestanding C library, `user/lib/gfx/`, for all 2D drawing.**
  Native apps, the shell, the window server, our CoreGraphics-like layer
  (Mac track M9) and GDI (Windows track W8) all draw through it, as the
  desktop plan ([research/desktop](../../research/desktop/RESEARCH.md)
  section 4) says. It needs only `memset` and `memcpy` and takes a
  caller-supplied allocator, so the same objects build for C2O user space
  and for the host tests. A make check links the library into one object
  and refuses any other outside symbol.
- **Blending happens in 16-bit premultiplied linear light.** 8-bit client
  pixels (premultiplied in their sRGB encoding, `GFX_ARGB8888`) are decoded
  through a 256-entry table and encoded through a 65,536-entry table that
  keeps 8 fraction bits. The encode table is stored floored, not rounded,
  so `(enc + 128) >> 8` is exactly round-to-nearest (no double rounding);
  the fraction bits let a dithered store add a triangular ±1-code dither
  from a fixed 64x64 tile. `GFX_RGBA16` (linear) is the format the window
  server and the material will work in. Why: 8-bit sRGB blending darkens
  mixes and halos, and 8-bit linear crushes near-black, where Twinlight's
  dark theme lives.
- **Deterministic everywhere.** Pixel maths is integer (an exact
  `round(a * b / 65535)`); geometry is float/double with a fixed operation
  order and `-ffp-contract=off` (no fused multiply-add); sine, cosine,
  exp2, log2, pow and atan2 are our own series. The same inputs give the
  same pixels on every run, which makes exact-hash golden images possible
  (the test plan's "goldens are exact hashes").
- **An exact-area coverage rasteriser** instead of sampling. Lines are
  snapped to 1/256 pixel in y only, each row's pieces are rounded with a
  running total so a closed outline's row sums are exactly zero (no leaked
  coverage, ever), nonzero is `min(|sum|, 1)` and even-odd a fold. x is
  not clipped: what lies left of the clip adds its full height to the
  first column; what lies right can't reach a reported pixel. Curves are
  flattened to 0.05 device pixel; a curve whose hull is wholly outside the
  clip becomes its chord. The accumulation buffer is cleared as it is read,
  so it is zeroed once per canvas, not once per band.
- **Strokes are contours, not unions of pieces.** Each side of a subpath is
  offset into one contour (open: left side, end cap, right side back,
  start cap; closed: two loops in opposite directions); inner corners meet
  at the offset lines' crossing when it lies within half of each segment,
  otherwise the contour pivots through the joint. An earlier version that
  filled one quadrilateral per segment plus join pieces over-covered by
  0.8 % on a stroked circle (overlapping antialiased edges add up); the
  contour version is exact to the test's tolerance. Arc polygons place
  their inner points at `r * sqrt(step / sin step)` so they keep the
  circle's area.
- **Twinlight's continuous-curvature corner, our own construction.** A
  circular arc of radius R eased into each edge by a cubic ramp whose
  control points 0-2 lie on the edge (curvature 0 there) and whose end
  meets the arc with curvature exactly 1/R; the arc's centre moves in by
  `R * alpha^2 / 6` (the shift of an Euler spiral turning alpha) and both
  first control legs are equal. With those two choices, found by a
  numerical search over the free parameters, curvature rises almost
  linearly with arc length and never falls. Smoothing 0 is a plain arc;
  when a rectangle is too small, smoothing is lowered first, then the
  radius, and a smoothing under 0.05 becomes a plain arc (smaller ramps are
  float noise).
- **Canvas API shape:** a caller-owned `gfx_canvas` over one target image,
  a save/restore stack of 16 states (matrix, device clip rect, optional A8
  mask), paints by value (solid, image with nearest/bilinear, linear and
  radial gradients with up to 16 stops, an opacity), six blend modes.
  Pixels with zero coverage are never loaded or stored, so a draw changes
  nothing outside its shape. `error` keeps the first failure for the caller
  but never stops later draws.
- **Fast paths that give the same bits:** fully covered pixels of an opaque
  solid (src-over) or any solid (src) are written pre-encoded; images at a
  whole-pixel offset load whole source rows; src-over blending uses NEON
  (checked bit-identical to the scalar code).

## Why not a library
FreeType, an existing 2D renderer or a GPU-style rasteriser would have
meant outside code in the base system (the plan's decision 4: our own text
and drawing stack) and none of them promises bit-identical output across
runs. The whole library is about 2,300 lines.

## Left for later
- Dashes, hairline (0-width) strokes, conic/elliptical arcs in user space,
  image sampling better than bilinear (mipmaps for downscaling), NEON for
  the other blend modes, loads and stores, and the general bilinear path.
- Multi-threaded tiles (needs K9 threads), the GPU backend (G16).
- Text (G7) arrives as A8 glyph masks through `gfx_fill_mask`.
