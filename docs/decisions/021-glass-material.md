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
  pixels, strongest at the rim (quadratic falloff), R and B up to half a
  logical pixel either side, fading linearly with the lens so nothing
  steps at the band's inner edge. The rim is max(1, round(scale)) device
  pixels, white at 6 % plus up to 16 % where the edge faces up. The outline is the continuous-curvature
  rounded rectangle through the rasteriser's coverage; the lens and rim use
  a plain rounded-rectangle distance, which differs from it only inside the
  corners.
- **Reach** is the sum of every stage's support: the blur's halvings and
  doublings, the final bilinear step and the half texel it starts from,
  the floor's requirement window (bilinear step, lens and dispersion), max
  window and box, and the lens with its dispersion: 87 px (thin; lens
  frosted), 97 px (lens, lensed), 135-137 px (standard) at scale 1; at
  scale 2 mostly the lens part grows (to 111 and 143 px), at 16 to 290
  (lens) and 210 (standard). The tests poke one pixel past it on all four
  sides, and replace everything outside it on random screens at scales 1
  to 16, and require identical output.
- **The cache is never stale.** Its key is the backdrop rect and the
  pyramid depth; a change skipped because it was out of one region's reach
  is kept in the cache's dirty rect, so a region sharing the cache with a
  longer reach still rebuilds. A solid call, a rebuild that fails, or any
  call that returns an error drops the cache (the caller's next `changed`
  would not cover what that call skipped).
- **Every entry point validates the same settings** (variant, level,
  foreground, finite radius, smoothing and strength, scale in (0, 16],
  tokens): `gfx_glass_reach` returns 0 and `gfx_glass_backdrop_rect` an
  empty rect for anything else, so no undefined maths is reachable.
  `gfx_glass_draw_fg` paints only tokens the floor checked.

## Why not
- *Per-pixel exact blur (a big Gaussian):* too slow on the CPU and no
  better under glass.
- *Choosing the foreground per tile:* text would change colour across one
  bar; per region with hysteresis reads as one surface.
- *Telling the client the foreground:* it is one bit, but it is a bit about
  other apps' pixels; the server colours masks instead.

## Review
A Sonnet review (effort high) of the whole host part could not break the
floor or the reach across thousands of randomised cases. It found, and the
tests now cover (each test failed on the code before its fix):
- undefined maths in `gfx_glass_reach` and `gfx_glass_backdrop_rect` for a
  NaN, infinite or huge scale, a bad enum, or NULL;
- three ways to get a stale cached blur: after a solid call, after a
  failed rebuild, and when a region with a shorter reach skipped a change
  another region sharing the cache needed;
- `gfx_glass_draw_fg` painting tokens the floor never checked;
- the dispersion stepping by half a pixel at the lens band's inner edge
  (goldens moved by one 8-bit step in 93 and 78 channel values; looked at
  and re-frozen);
- the reach's derivation leaving out the dispersion and the half texel
  the bilinear step starts from. No output was wrong (the bound has room,
  see below), but each term now counts what it should;
- the tint report empty on regions too small for an inside;
- a clock going backwards stretching the foreground wait;
- odd image addresses read as uint16; `out` undefined on an error; solid
  glass demanding a backdrop.

## The reach is a bound, not the support
Measured by moving a white (or black) band towards the region from every
side at 11 texel phases: the output first changes at 45 px (thin, frosted;
bound 87), 59 px (lens, lensed; bound 97), 89-91 px (standard, lensed;
bound 137), and at scale 2 at 66 and 91 px (bounds 111 and 143). The
bound adds each stage's worst case on both sides, which never line up, so
it is about 1.5 times the support. That is safe (a larger backdrop to
recompose), and it means the tests cannot catch an error in a reach term
smaller than that room: the mutation checks that shave a term survive
(below). A tighter bound would cut the recomposed area by about 40 %; left
for the live part, where it pays.

## Speed (M3, one core, scalar, `make -f mk/gfx.mk bench-gfx`)
Measured 2026-12-01 at a load average of 5.9 (other sessions' boot cases
running; the Mac never got quieter that evening), so these are upper
bounds:

| Region | backdrop | ms |
|---|---|---|
| sidebar 300x900, standard, lensed | 477x1080 | 7.19 |
| the same, blur from the cache | 477x1080 | 6.09 |
| sidebar 300x900, standard, frosted | 475x1080 | 6.73 |
| top bar 1920x36, thin, frosted | 1920x123 | 2.26 |
| button 120x44, lens, lensed | 317x261 | 0.45 |
| sidebar 300x900, solid (reduce transparency) | 308x904 | 1.69 |

The time is in the per-pixel composite (double-precision bilinear
sampling and mixing), then the floor's window passes; the blur itself is
about 1 ms of a sidebar (the cached row). A sidebar is about five times the
plan's 1.5 ms glass budget. Next, in the live part: fixed-point composite
with NEON, vertical interpolation shared per row, the composite of large
regions at level 1, the floor recomputed only for tiles whose backdrop
changed, and a tighter reach (40 % less backdrop to recompose).

## Mutation checks
`tests/host/gfx/mutate.py` on a scratch copy: 43 glass mutants (the floor,
foreground rule, hysteresis, blur, lift, lens, dispersion, rim, reach,
alignment, cache key, dirty rect and invalidation, validation, token
checks, coverage), **41 caught**. The two that survive shave a reach term
(the last pixel of the blur's reach; the dispersion's half logical pixel)
by less than the room measured above, so no output can change: they are
equivalent for the tests by construction. The first run caught 30 of 43;
six survivors led to new tests (the cache key's depth, the dirty rect after
a rebuild, a failed store of the new blur, a refused call, strength 1 as
solid, the rim's width at scale 2), and four mutants were rewritten
because they no longer compiled.

## Left for later
- The drop shadow (drawn by the compositor, outside this function).
- The lens at half resolution and a rim that follows the pointer (level 3,
  GPU).
- Tuning the starting values by eye on real screens (with Lao), then
  re-freezing the goldens.
- The blur is sized in device pixels, so at scale 2 it is half as wide in
  logical pixels; one more pyramid level at scale 2 would keep the look.
