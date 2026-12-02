# tests/host/gfx/

Host tests and the benchmark for c2o-gfx ([user/lib/gfx/](../../../user/lib/gfx/README.md)).
Built and run by [mk/gfx.mk](../../../mk/README.md), with the same
`CHECK` macros as the other host tests, under ASan/UBSan.

- `make -f mk/gfx.mk test-gfx`: every test program, then the freestanding
  check (about 15 s on the M3).
- `make -f mk/gfx.mk bench-gfx`: the single-thread speed table (-O2, no
  sanitizers; run it on a quiet machine).
- `make -f mk/gfx.mk gfx-goldens`: writes the golden scenes as PPM into
  `build/gfx/` to look at.

## Files
| File | What |
|---|---|
| [gfx_test.h](gfx_test.h) | Shared helpers: `CHECK_NEAR` and friends on top of `check.h`, and the test allocator. |
| [test_gfx_math.c](test_gfx_math.c) | `gfx_math.c`: sqrt exact; sin, cos, exp2, log2, pow, atan2 against libm within tolerance; matrices and inverses. |
| [test_gfx_color.c](test_gfx_color.c) | `gfx_color.c`: both tables against the formulas, 8-bit round trips, `gfx_mul16` on 4M pairs, all six blend modes against a double reference, NEON = scalar, row loads and stores, dither. |
| [test_gfx_path.c](test_gfx_path.c) | `gfx_path.c`: building rules, sticky errors, refusing allocators, ellipse and arc samples, the rounded rectangle at 11 smoothings and when shrunk (tangent-continuous, curvature ramps). |
| [test_gfx_raster.c](test_gfx_raster.c) | `gfx_raster.c`: exact coverage of rectangles, 2,000 random triangles by area, a circle, symmetry, nonzero vs even-odd, clips, huge coordinates, determinism, and a 300,000-path fuzz. |
| [test_gfx_canvas.c](test_gfx_canvas.c) | `gfx_canvas.c` and `gfx_stroke.c`: fills, clips, matrices, blend modes, masks, images, gradients, strokes against exact areas, three golden scenes (exact hashes), and a 20,000-target fuzz over all formats. |
| [mutate.py](mutate.py) | Mutation checks: copies the library and tests to a scratch directory outside the checkout, applies each of its mutants in turn, rebuilds and runs `test-gfx`, and reports which were caught (`nice -n 15 python3 -I tests/host/gfx/mutate.py <scratch>`). |
| [bench_gfx.c](bench_gfx.c) | The speed table: megapixels per second per stage at 1920x1080, best of 15. Numbers are in decision 016. |
