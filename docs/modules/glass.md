# The glass material (G10, host part)

Twinlight's translucent material for bars, sidebars, menus, popovers and
floating controls, as algorithms in c2o-gfx
(`user/lib/gfx/gfx_glass.{h,c}`), tested on the host. The window server
(G9) does not call it yet, so it is not on a screen. Design:
[research/desktop/RESEARCH.md](../../research/desktop/RESEARCH.md)
section 1.2; choices: [decision 021](../decisions/021-glass-material.md).

## How the server uses it
1. For a glass region `g` (rect, corner radius and smoothing, variant,
   level, glass strength, display scale, the tokens its content uses, the
   theme's foreground), ask `gfx_glass_backdrop_rect(g, screen_w,
   screen_h)`: the region grown by `gfx_glass_reach(g)`, aligned outwards to
   32 device pixels, clipped to the screen.
2. Recompose the layers *below* the region into an RGBA16 (linear)
   backdrop of that rect. Never read the finished frame (it may already
   hold glass).
3. `gfx_glass_render(g, backdrop, rect, screen_w, screen_h, frame,
   changed, cache, state, now_ms, allocator, &out)` blends the glass onto
   the RGBA16 frame through the region's continuous-curvature outline.
   `changed` is the part of the backdrop that differs since the last call
   with this `cache` (NULL: everything); the blur is reused when nothing
   changed within the reach. A change skipped that way is remembered in the
   cache (`dirty`), so another region sharing the cache still sees it; a
   solid or failed call drops the cache. `state` keeps the foreground and
   its hysteresis per region. Solid glass needs no backdrop (pass NULL).
   `out` is zeroed first, so it is defined on an error too.
4. Paint the region's text and symbols (A8 masks) with
   `gfx_glass_draw_fg(frame, &out, token, mask, x, y)` in the colour the
   floor chose. Only tokens in `out.tokens` (the region's `tokens`) are
   accepted: the floor never checked the others. The mask is clipped to the
   frame, not to the outline; the server keeps it inside the region.
   Clients only ever submit masks and token names.

## Variants, levels, settings
| | thin | standard | lens |
|---|---|---|---|
| used for | menus, tooltips, top bar | sidebars, launcher bar, notices, popovers | small floating controls |
| pyramid levels (after 1/4) | 2 | 3 | 2 |
| lens offset at the rim (logical px) | none | 2 | 6 |
| least tint | 0.62 | 0.42 | 0.30 |
| reach at scale 1, lensed | 87 px | 137 px | 97 px |

Levels: `GFX_GLASS_SOLID` (reduce transparency: the tint, opaque, and the
rim), `GFX_GLASS_FROSTED` (blur, lift, tint, rim), `GFX_GLASS_LENSED`
(plus the edge lens). Glass strength 0..1 raises the least tint towards
opaque; 1 is solid.

## The pipeline
| Step | What |
|---|---|
| Blur | RGB to 1/4 resolution ([1 3 3 1]/8 twice), then down 2-3 more levels and back up (quadratic B-spline), integer maths, grid aligned to device coordinates |
| Lift | saturation × 1.4 around each texel's luminance |
| Floor | per base texel: per-channel max (light fg) or min (dark fg) over a window covering the bilinear step and the lens; the least tint alpha for every used token's ratio; max window + box blur (never below the requirement); the variant's minimum and strength |
| Foreground | the theme's, unless its text would need a heavy tint (> 0.6 mean) and the other's ≥ 0.3 less; 250 ms hysteresis |
| Per pixel | bilinear blur sample (in the lens band moved along the outline's normal, R and B up to ½ logical px either side, fading with the lens), mixed with the tint colour (dark `#0B0D10`, light `#F5F7FA`), the rim (max(1, round(scale)) device px; 6 % white, up to 22 % facing up), blended through the outline's coverage |
| Grain | the dither when the frame is stored to 8 bits (`gfx_convert`) |

Token colours: light foreground `#F2F4F7` (text), `#A8B9CC` (text-2),
`#418AD1` (accent-fg); dark foreground `#0B0D10`, `#3A4757`, `#00599C`.
The solid base meets every ratio by itself, so the floor can always be
met.

## Tests
`test_gfx_glass` (part of `make -f mk/gfx.mk test-gfx` and `make
test-host`, about 15 s under ASan/UBSan):
- **the floor**: 13 backdrops (black, white, checkerboards of 1/4/16/64 px,
  horizontal and vertical gradients, one hot pixel on black and one dark
  pixel on white, noise, a hard split, colour ramps) × 3 variants × 3
  levels × both themes, every pixel of the region but its corners and the
  outer 3 px, every used token at its ratio; every strength × every token
  set over a checkerboard;
- **hysteresis**: a backdrop flipping black/white every 16 ms for 2 s:
  the floor holds every frame, at most one change per 250 ms; a steady
  change flips after exactly the wait;
- **reach and alignment**: one pixel just outside the reach on each side
  changes nothing; a whole-screen backdrop gives the same pixels; a change
  inside does change them;
- levels and strength (solid is flat, strength raises the tint), the blur
  (a 1-px checker is nearly flat), the lens (only the edge band moves), the
  rim (top brighter than bottom), nothing outside the outline changes;
- the cache (reused when nothing changed within reach, dropped otherwise,
  equal to a fresh render; keyed by the rect and the pyramid depth; a
  change skipped for one region is still seen by another sharing the
  cache, and forgotten once a rebuild has it; a solid, failed or refused
  call drops it, also when storing the new blur fails),
  the rim's width (two device pixels at scale 2),
  foreground masks (only the region's tokens), errors (misaligned or short
  backdrops on each side, odd image addresses, wrong formats, NaN and
  out-of-range scales in every entry point; every allocation refused in
  turn, with and without a cache: an error, nothing drawn, nothing leaked);
- the review's randomised check: 36 screens of random size, regions
  anywhere or flush with the right or bottom edge, scales 1 to 16; the
  whole screen as backdrop gives the same pixels, and replacing everything
  outside the reach with white, black or noise changes nothing; the floor
  holds there and on the lens variant at scales 3 to 16;
- hysteresis edge cases (a clock going backwards restarts the wait, a flip
  back resets it, the 32-bit clock wrapping still counts);
- two golden scenes (dark theme over a dark picture, light theme over a
  light one: a top bar, a sidebar, a lens button, masks), frozen after
  looking at them;
- a 300-region fuzz (random rects, radii, smoothing, strength, scale 1/2,
  tokens, six backdrop kinds): no errors, the same pixels twice, the floor,
  no leaks.

Mutation checks (`tests/host/gfx/mutate.py`, on a scratch copy): see
decision 021 for the list and the results.

## Reach
`gfx_glass_reach` is a safe bound: about 1.5 times the distance at which a
change actually shows (measured: 45 px for thin glass against a bound of
87, 89-91 against 137 for standard lensed; decision 021). The server
recomposes that much more backdrop than strictly needed.

## Speed
See decision 021: correct but about five times over the plan's glass
budget on one core (a 300x900 lensed sidebar ~7 ms, a busy machine); the
live part makes the composite fixed-point and NEON.
