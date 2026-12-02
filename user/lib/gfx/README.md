# user/lib/gfx/

c2o-gfx (G6): the CPU drawing library. Paths, fills, strokes, clips,
images, gradients and blending in 16-bit linear light, into memory. It is
freestanding (only `memset` and `memcpy` from outside, memory from a
caller's allocator), so the same files build for C2O user space and for the
host tests. Rules and tests: [mk/gfx.mk](../../../mk/README.md),
[tests/host/gfx/](../../../tests/host/gfx/README.md). How it works:
[docs/modules/gfx.md](../../../docs/modules/gfx.md), decision 016. The glass
material (G10): [docs/modules/glass.md](../../../docs/modules/glass.md),
decision 021.

## Files
| File | What |
|---|---|
| [gfx.h](gfx.h) | The public API: images, colours, matrices, maths, paths, paints, strokes, the canvas. |
| [gfx_internal.h](gfx_internal.h) | Shared by the library and its tests: `gfx_mul16`, the colour tables, row loads and stores, blend kernels, the rasteriser. |
| [gfx_math.c](gfx_math.c) | sin, cos, exp2, log2, pow, atan2 (our own series, same answer everywhere), floor, ceil, sqrt, 2D matrices. |
| [gfx_color.c](gfx_color.c) | sRGB tables, 8-bit and RGBA16 rows, format conversion with dither, the six blend modes (src-over also in NEON). |
| [gfx_path.c](gfx_path.c) | Path building, rectangles, ellipses, arcs, and Twinlight's continuous-curvature rounded rectangle. |
| [gfx_raster.c](gfx_raster.c) | Flattening curves and the exact-area coverage rasteriser. |
| [gfx_stroke.c](gfx_stroke.c) | Strokes turned into contours: caps, joins, inner corners. |
| [gfx_canvas.c](gfx_canvas.c) | The canvas: state stack, clips and masks, paints, draw calls, fast paths. |
| [gfx_glass.h](gfx_glass.h) | G10: the glass material's API for the window server: variants, levels, per-region state, the blur cache, `gfx_glass_reach`, `gfx_glass_backdrop_rect`, `gfx_glass_render`, `gfx_glass_draw_fg`, `gfx_contrast`. |
| [gfx_glass.c](gfx_glass.c) | G10: the glass renderer: the aligned 1/4-res blur pyramid, lift, the per-texel contrast floor, the foreground choice with hysteresis, the edge lens, the rim, blending through the region's outline. |
