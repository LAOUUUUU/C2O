# 021: Twinlight's glass material: aligned pyramid, a per-texel contrast floor, server-coloured foreground

**Date:** 2026-12-01 · **Status:** accepted (G10, host part)

## Decision
- **The window server renders glass; clients never see the result.**
  `gfx_glass_render` takes the layers below a region (recomposed by the
  server into an RGBA16 backdrop) and blends finished glass onto the
  frame. Text and symbols on glass are A8 masks the server colours with
  `gfx_glass_draw_fg`, from the foreground the floor chose: no pixel or bit
  about the backdrop goes back to the app (the desktop plan's section 2.3).
- **A blur pyramid aligned in device coordinates.** RGB goes to 1/4
  resolution, then through 2 levels (thin, lens) or 3 (standard): down with
  the cubic B-spline kernel [1 3 3 1]/8, up with the quadratic one (3/4 of
  the parent, 1/4 of the neighbour), integers with rounding. The backdrop
  must start on a multiple of 32 device pixels, so every level's texel
  grid is the same whatever the backdrop's extent: a bigger backdrop gives
  the same pixels, which is what lets the server redraw only damage and
  reuse a cached blur.
- **The contrast floor per 1/4-resolution texel, not per 64-px tile.** The
  plan said tiles; a tile's tint would depend on backdrop up to a tile and
  a half away, past any useful reach. Instead each base texel gets a
  requirement from the per-channel maximum (light foreground) or minimum
  (dark foreground) over a window around it. Per channel, because the lens
  and its dispersion mix channels from nearby texels; the window covers the
  bilinear step and the lens offset. The requirement is the least tint
  alpha that keeps every used token at its ratio (4.5:1; 7:1 for body text
  on thin glass; 2 % margin), solved in closed form from linear luminance.
  The field is then max-filtered and box-blurred with the same radius. A
  box-blurred value averages neighbours whose max windows contain this
  texel's own requirement window, so it never drops below it, and the tint
  changes smoothly. Then it is raised to the variant's minimum tint (thin
  0.62, standard 0.42, lens 0.30) and the glass-strength setting.
- **The foreground is the theme's** unless its text tokens would need a
  heavy tint on average (> 0.6) and the other's at least 0.3 less; the
  accent token is left out of that choice (as text it reaches only 5.4:1
  even on the solid dark base, so it needs a near-solid tint either way; the
  field still keeps its floor). A change waits 250 ms of that holding; the
  floor holds through the tint at every frame meanwhile.
- **Lens and rim kept simple and exact to test.** In an edge band
  (max(radius/2, 3 px)) the backdrop is sampled from a point moved along
  the outline's outward normal by up to 2 (standard) or 6 (lens) logical
  pixels, strongest at the rim (quadratic falloff), R and B half a pixel
  either side. The rim is one device pixel, white at 6 % plus up to 16 %
  where the edge faces up. The outline is the continuous-curvature
  rounded rectangle through the rasteriser's coverage; the lens and rim use
  a plain rounded-rectangle distance, which differs from it only inside the
  corners.
- **Reach** is the sum of every stage's support: the blur's halvings and
  doublings, the final bilinear step, the floor's requirement window, max
  window and box, and the lens: 85 px (thin; lens frosted), 95 px (lens,
  lensed), 133-135 px (standard) at scale 1; at scale 2 only the lens part
  grows (to 109 and 141 px).
  The tests poke one pixel past it on all four sides and require identical
  output.

## Why not
- *Per-pixel exact blur (a big Gaussian):* too slow on the CPU and no
  better under glass.
- *Choosing the foreground per tile:* text would change colour across one
  bar; per region with hysteresis reads as one surface.
- *Telling the client the foreground:* it is one bit, but it is a bit about
  other apps' pixels; the server colours masks instead.

## Speed (M3, one core, load around 8, scalar)
The host part is about correctness. Measured with `bench-gfx`: a 300x900
standard lensed sidebar takes about 15 ms, the 1920x36 top bar 5-8 ms, a
120x44 lens button about 1 ms, solid (reduce transparency) about 2 ms. The
time is in the per-pixel composite (double-precision bilinear sampling
and mixing, about 70 %), then the floor's window passes. That is ten times
the plan's 1.5 ms glass budget for a sidebar. Next, in the live part:
fixed-point composite with NEON, vertical interpolation shared per row,
the composite of large regions at level 1, and the floor recomputed only
for tiles whose backdrop changed.

## Left for later
- The drop shadow (drawn by the compositor, outside this function).
- The lens at half resolution and a rim that follows the pointer (level 3,
  GPU).
- Tuning the starting values by eye on real screens (with Lao), then
  re-freezing the goldens.
- The blur is sized in device pixels, so at scale 2 it is half as wide in
  logical pixels; one more pyramid level at scale 2 would keep the look.
