# External research: cheap rendering of translucent refractive glass panels

Read 2026-12-01 by a Haiku research agent.

Scope: how to render blurred, refracting, specular, content-adaptive panels cheaply, on a GPU or on a CPU (ARM NEON). Every number below was read from a page or PDF unless marked UNVERIFIED. "Search excerpt" means only a search-result snippet was read, not the page.

Source key (page dates from the pages where shown):
- [S1] Bjorge, "Bandwidth-Efficient Rendering", SIGGRAPH 2015, slides: https://community.arm.com/cfs-file/__key/communityserver-blogs-components-weblogfiles/00-00-00-20-66/siggraph2015_2D00_mmg_2D00_marius_2D00_slides.pdf (2015, no page date; text extracted with pdftotext)
- [S2] Same talk, speaker notes: https://community.arm.com/cfs-file/__key/communityserver-blogs-components-weblogfiles/00-00-00-20-66/siggraph2015_2D00_mmg_2D00_marius_2D00_notes.pdf (2015, no page date)
- [S3] Intel, "An Investigation of Fast Real-Time GPU-based Image Blur Algorithms": https://www.intel.com/content/www/us/en/developer/articles/technical/an-investigation-of-fast-real-time-gpu-based-image-blur-algorithms.html (updated 2014-07-15)
- [S4] Elboher and Werman, "Efficient and Accurate Gaussian Image Filtering Using Running Sums": https://arxiv.org/pdf/1107.4958 (arXiv v1, 2011-07-25)
- [S5] Inigo Quilez, 2D distance functions: http://iquilezles.org/articles/distfunctions2d/ (no date shown; redirect from https)
- [S6] Textbook optics: Snell's law; C. Schlick, "An Inexpensive BRDF Model for Physically-based Rendering", Computer Graphics Forum 13(3), 1994. The lens model below (height profile, refraction offset, dispersion) is C2O's own design built from these and from S5.
- [S7] Bart Wronski, "Dithering part three": https://bartwronski.com/2016/10/30/dithering-part-three-real-world-2d-quantization-dithering/ (2016-10-30)
- [S8] W3C, Understanding relative luminance (WCAG 2.2): https://www.w3.org/WAI/WCAG22/Understanding/relative-luminance.html (no date)
- [S9] W3C, Technique G18 (WCAG 2.2): https://www.w3.org/WAI/WCAG22/Techniques/general/G18.html (no date)
- [S10] Superellipse (Lamé curve) and Euler spiral (clothoid) as plain geometry: https://en.wikipedia.org/wiki/Superellipse and https://en.wikipedia.org/wiki/Euler_spiral (encyclopedia pages, read for the definitions only)
- [S12] Mario Klingemann, StackBlur: https://quasimondo.com/2004/02/25/stackblur-2004/ (2004-02-25)
- [S13] libblur README, version 0.22.0 (benchmark tables): https://docs.rs/crate/libblur/0.22.0/source/README.md (no date; hardware not stated)
- [S14] Khronos forum thread on luminance of a texture: https://community.khronos.org/t/calculating-overall-luminance-of-a-texture/74190 (search excerpt only)
- [S15] Stachowiak, "Average luminance calculation using a compute shader": https://therealmjp.github.io/posts/average-luminance-compute-shader (search excerpt only)
- [S16] KWin blur issue 115 and commit notes: https://invent.kde.org/plasma/kwin/-/issues/115 (search excerpt only)
- [S18] niri compositor wiki, Window Effects: https://github.com/niri-wm/niri/wiki/Window-Effects (search excerpt only)
- [S19] Kutskir "fastest Gaussian blur" as described by secondary C++ port: https://gist.github.com/mrsaleh/f519e70d7b15dd4a996be1479606af77 (search excerpt only; primary blog not reached)
- [S21] Better Blur DX (KWin effect) blur algorithm docs: https://www.mintlify.com/xarblu/kwin-effects-better-blur-dx/development/blur-algorithm (page returned HTTP 410; search excerpt only)
- [S22] Unity "Dual Blur" write-up: https://medium.com/@uwa4d/dual-blur-and-its-implementation-in-unity-c2cd77c90771 (search excerpt only)
- [S23] Arm, KleidiCV Gaussian blur learning path: https://learn.arm.com/learning-paths/mobile-graphics-and-gaming/explore-kleidicv-gaussian-blur-on-android/4-compare-neon-sve2-and-sme/ (search excerpt only; no numbers read)

---

## 1. Real-time backdrop blur: algorithms and cost

- Kawase blur: a multi-pass filter. Each pass takes 4 hardware-filtered samples placed between pixel centers, so each pass averages 16 source pixels. Passes use growing offsets; the 5-pass set with offsets 0, 1, 2, 2, 3 approximates a 35x35 Gaussian. A 4-pass set (2, 3, 3, 3) is named as a streak look, not a Gaussian match. (S3, 2014-07-15)
- Kawase was presented as "Frame Buffer Postprocessing Effects in DOUBLE-S.T.E.A.L (Wreckless)", GDC 2003. The original slides were not found; the talk title is confirmed by S1's reference list and a search excerpt. (S1 refs; GDC 2003 original UNVERIFIED)
- Dual filtering (Bjorge, 2015): derived from Kawase, but it ping-pongs between a downsample chain and an upsample chain instead of two equal-size buffers. The sampling distance stays constant. Default setup is 8 passes: 4 downsample and 4 upsample. (S2)
- Dual filter downsample kernel, per output pixel: center sample with weight 4, plus four offset samples at ±half-pixel in x and y (diagonal pairs) with weight 1 each. Total weight 8, 5 texture fetches (the diagonal samples use bilinear filtering). (S2, code listing in notes; the notes' listing has typos, weights read from the text)
- Dual filter upsample kernel, per output pixel: 8 samples on a tent-like pattern (axis samples at 2 half-pixels, diagonal samples at one half-pixel), weights 1, 2, 1, 2, 1, 2, 1, 2, total weight 12, 8 fetches. (S2)
- Bjorge's comparison uses a 97x97 target blur. Kawase is set up as: downsample to 1/16 resolution, then 9 passes with distances 0, 1, 2, 3, 4, 4, 5, 6, 7 (4 repeated because it looked better). (S1, S2)
- Quality in that comparison: the notes say Kawase is "slightly better" than dual on PSNR against a Gaussian reference, by very small margins. Slide numbers: 49.78 dB and 50.02 dB; column assignment inferred from the notes (UNVERIFIED mapping). (S1, S2)
- Speed in that comparison: the notes say the dual filter is the fastest, "closely followed by" Kawase. Frame-time bar values on the slides (41.9, 23.5, 21.4, 19.2, 9.9, 7.0, 4.5, 2.8, 2.8, 1.7 ms, 1080p and 720p, Mali-T760 MP8) cannot be mapped to methods from the extracted text (UNVERIFIED mapping). (S1, S2)
- Bandwidth in that comparison: notes say dual needs 7% of the total bandwidth of the linear-sampling filter and under half of Kawase's. Cache-hit slide values (2%, 70%, 63%, 71%) are UNVERIFIED mapping. (S2)
- A separable 5x5 Gaussian in the same comparison is run as 4 down and 4 up passes, which means 16 render-target switches; the notes blame render-target switches for cost. (S2)
- Plain box blur: a 5x5 box costs 25 samples naively, or 5+5 = 10 when split into horizontal and vertical passes, at the cost of an extra write-out. (S1)
- Linear-sampling Gaussian: the hardware filter fetches between texels, so a 9x9 Gaussian costs about the same as a 5x5. (S1)
- Intel's GPU measurements (R9-290X class, text values, not charts): 127x127 Gaussian at full resolution 3 ms at 2560x1600; 63x63 Gaussian at half resolution 0.5 ms; quarter-resolution buffer 0.17 ms. The article says half-resolution downsampling is worthwhile only for kernels around 7x7 and larger, since smaller kernels look blocky. (S3, 2014-07-15)
- Intel: Kawase used 1.5x to 3.0x less computation than an optimized Gaussian across the tested devices; exact values appear only in charts (not read). (S3)
- Intel: a 2-pass moving-average box filter has O(1) cost per pixel regardless of radius, and becomes worthwhile over Gaussian and Kawase only at very large kernels (around 127x127 and up). (S3, 2014-07-15)
- Dual filter fetch count per source pixel (computed by this agent from S2's kernels, not stated by the source): downsample 5 fetches times 0.332 (sum of 1/4 + 1/16 + 1/64 + 1/256 pixel counts) is about 1.66; upsample 8 fetches times 1.328 (1/64 + 1/16 + 1/4 + 1) is about 10.6; total about 12.3 fetches per full-resolution pixel for 4 down plus 4 up. Compare Kawase at 4 fetches per pass, 9 passes at varying resolution (not computed). (Derived from S2)
- Running-sum and IIR Gaussian (CPU): operation counts in section 2 (S4, 2011-07-25).
- Blur-then-sample pattern: several write-ups describe a 2-pass or 4-down/4-up pyramid for backdrop blur in engines; one Unity write-up reports 4 down and 4 up passes with eight texture reads per output pixel (search excerpt, S22; UNVERIFIED beyond that).

## 2. CPU blur (no GPU): NEON, integer math, cost per megapixel

- Elboher and Werman (2011) approximate a Gaussian with a sum of constant-weight (box-like) terms computed from running sums along rows and columns, in a constant number of operations per pixel independent of kernel size. (S4, 2011-07-25)
- Operation counts per image pixel per 1-D pass (their Table I, k = number of terms): proposed method 4k additions and 2k multiplications; Young and van Vliet 4k adds and 4k+4 mults; Deriche 8k-2 adds and 8k mults; integral-image box approach (SII) 4k+1 adds and k mults. (S4)
- Their timing result: the proposed method with k = 3 is the fastest in their tests; k = 5 is similar to Young and van Vliet; Deriche and the SII method are slower. (S4 figure caption, 2011)
- Their accuracy result: the proposed method with k = 3 beats the other methods on output error; k = 4 or 5 is slightly better than Deriche. (S4)
- Recursive (IIR) Gaussian: Deriche's version is more accurate in impulse response; Young and van Vliet needs fewer operations, but its two passes cannot be parallelized in the same way. (S4)
- Kutskir's approach (repeated box blurs approximate a Gaussian; three passes are usually enough; box sizes are derived from sigma): search excerpt only, via a secondary C++ port. (S19)
- Sliding-accumulator box blur: each window update adds one entering pixel and drops one leaving pixel, so cost does not grow with radius. (S19, search excerpt)
- StackBlur (Klingemann, 2004): a moving stack of colors approximates a weighted kernel with one add and one remove per pixel, so it is fast and looks between box and Gaussian; the author calls box blur "blocky". No formal cost given. (S12, 2004-02-25)
- libblur README 0.22.0 (multithreaded, hardware not stated; all times in ms for the sizes given). Per-megapixel figures are this agent's arithmetic (12 MP for 3000x4000; 11.96 MP for 2828x4242):
  - Box blur, RGB 8-bit 3000x4000, radius 77: NEON 3.71 ms (about 0.31 ms/MP), SSE 6.08 ms.
  - Box blur, RGBA 8-bit 2828x4242, radius 77: NEON 3.56 ms (about 0.30 ms/MP), SSE 6.16 ms.
  - Stack blur, RGB 8-bit 3000x4000, radius 77: NEON 4.95 ms (about 0.41 ms/MP).
  - Exact Gaussian, RGB 3000x4000, kernel 151: NEON 49.40 ms (about 4.1 ms/MP).
  - Fixed-point Gaussian, RGB 3000x4000, kernel 151: NEON 26.68 ms (about 2.2 ms/MP).
  - Fixed-point Gaussian, single plane 3000x4000, kernel 151: NEON 8.50 ms (about 0.71 ms/MP).
  - OpenCV on the same RGB case: NEON 180.56 ms (not competitive in that table).
  - Library's own quality notes: box blur is "compromise speed with bad looking results"; stack blur is "fastest with acceptable results" and "quite close to gaussian". (S13, version 0.22.0)
- Conclusion on large radii: an O(1)-per-pixel running-sum or 3-pass box approach (or a recursive IIR) is the cheapest at large radii. Downsampling first (quarter or eighth resolution) multiplies the win, because the kernel radius shrinks by the same factor. Cost per megapixel scales with channel count and the number of passes, not with radius, for running sums. (Derived from S3, S4, S13)
- Integer math: the libblur fixed-point Gaussian is about 1.9x faster than its exact path on the RGB NEON case in the table above, and the library says the approximation adds 1-3% error (search excerpt from the same project's docs; UNVERIFIED beyond the table). (S13)
- No published NEON benchmark found for a plain integer box blur at 1/4 or 1/8 resolution with per-megapixel cost. Arm's KleidiCV learning path describes its benchmark method but the numbers were not read. (S23, UNVERIFIED)

## 3. Refraction and lensing for 2D panels

- Rounded-box signed distance (Quilez): the box SDF is `length(max(d,0)) + min(max(d.x,d.y),0)` with `d = abs(p)-b`, labeled exact. The rounded box uses a vec4 of per-corner radii, selected by the sign of p.x and p.y. The article does not mention the SDF gradient. (S5, no date)
- Rounded-rectangle SDF, per quadrant (S5): `cornerCoord = abs(coord) - (halfSize - radius)`; `outside = length(max(cornerCoord, 0)) - radius`; `inside = min(max(cornerCoord.x, cornerCoord.y), 0)`. (S5)
- Normals (our design): rather than the raw SDF gradient, build a height profile from the distance (a circular arc over an edge band of width tw, with t = clamp(-dist / tw, 0, 1)) and take the normal from the height's slope (central differences), scaled by a strength parameter.
- Snell refraction: refract the view ray into the panel (index 1/ior) and out again (ior), then offset the backdrop lookup by the exit direction times a thickness. (S6: Snell's law)
- Indices of refraction: air about 1.0, soda-lime glass about 1.52, water about 1.33 (standard physical values).
- Chromatic dispersion: three backdrop lookups with offsets scaled differently per channel (red and blue pushed in opposite directions along the offset, green unshifted), faded in only near the edge (our design).
- SDF-driven lens blur: a rounded-rectangle SDF gives the distance used for stroke and fill over a blurred backdrop (search excerpt; https://tympanus.net/codrops/?p=77970, no date).
- Open frosted-glass shader for rounded rectangles that reads the screen texture (search excerpt; https://godotshaders.com/shader/frosted-glass-shader-rounded-rect-outline-shadow/, no date; technique not read, UNVERIFIED).
- No source found that derives the refraction offset from the SDF gradient directly; we derive it from a height field instead.

## 4. Specular, rim, shadow, dithering

- Schlick Fresnel (Schlick 1994, S6): `r0 = ((1 - ior) / (1 + ior))^2`, `F = r0 + (1 - r0) * (1 - cosV)^5`. For ior 1.52, r0 is about 0.043 (computed).
- Interleaved gradient noise (IGN), attributed to Jorge Jimenez: `fract(52.9829189 * fract(0.06711056*x + 0.00583715*y))`. Costs ALU only, no lookup. (S7, 2016-10-30)
- Wronski's ranking of dithering in that post: Bayer costs one lookup or a few ALU ops but shows patterns; IGN is "extremely cheap" with no memory; blue noise needs a 64x64 stored tile (memory plus bandwidth); white noise via pixel hash is a reference. Triangular (TPDF) dithering, from Gjol, is called "much better" than plain white noise and fixes bands without over-noising. (S7)
- Post's test case: 3-bit quantization of a linear gradient, 8 visible bands. No error metrics. (S7)
- Search excerpt (UNVERIFIED): a 2017 post ranks white noise worst, IGN middle, blue noise best for animated dithering, and says IGN generation cost is close to white noise. (search excerpt, blog.demofox.org)
- The IGN SIGGRAPH 2014 venue is UNVERIFIED. The source found is a Call of Duty: Advanced Warfare post-processing talk (secondary citation only).
- Inner shadow: no source read. (UNVERIFIED gap)

## 5. Adapting to content (backdrop luminance to text color)

- Average luminance from a mip chain: sample the 1x1 level to get the whole-texture average; reading it back to the CPU adds latency, so keep the decision on the GPU or read it once every few frames. (S14, search excerpt)
- Log-average variant: write log(luminance) into a texture, generate mips, and take exp() of the 1x1 value for the geometric mean; non-power-of-two sizes need care in a pixel-shader downscale. (S15, search excerpt)
- Choose light or dark text from the measured luminance against a threshold. No source found that gives a standard threshold for glass panels. (UNVERIFIED gap)
- Contrast ratio: `(L1 + 0.05) / (L2 + 0.05)`, L1 the lighter luminance. Minimum 4.5:1 for standard text; larger text is under 18 point, or under 14 point bold, and gets a lower threshold (WCAG 2.x technique G18). (S9, no date)
- Relative luminance: `L = 0.2126 R + 0.7152 G + 0.0722 B` on linearized channels; linearization threshold 0.04045, with exponent 2.4 and offset 0.055 above it. The threshold was 0.03928 before May 2021. (S8, no date)
- A W3C working-group wiki note (search excerpt only) says the WCAG relative luminance definition is not the same as the IEC sRGB standard. Check the normative text before relying on it in a standards-sensitive context. (search excerpt; UNVERIFIED as a claim)
- Practical rule to test: compare the blurred backdrop's average (not the sharpest pixel) against the 4.5:1 contrast with the chosen text color, and apply the tint before measuring. (Method suggestion by this agent; not from a source; UNVERIFIED)

## 6. Caching, invalidation, dependency region

- A blurred result at a point depends on a window of input of about the blur radius around it, so one damaged pixel dirties a region that grows by the radius per blur layer. (search excerpt, KWin issue 115 and cache commit: "the damaged area can only propagate with the speed of the blurring radius per window layer") (S16, search excerpt)
- Compositors with a blur effect pad the damage region by a value derived from the blur's offset and iteration settings, then re-sample the padded region (search excerpts only; padding formula not read).
- KWin's cache of blurred background was later removed in a commit, and a February 2026 bug report on the resulting regression is open. (S16, search excerpt; status UNVERIFIED beyond the excerpt)
- Caching the unblurred background is needed so that blurring is not applied twice to already-blurred pixels. (S16, search excerpt)
- Static wallpaper: a compositor can blur the wallpaper once and reuse it, since it changes rarely. (S18, search excerpt)
- Practical scheme implied by these sources: cache the blurred wallpaper once; for dynamic content, cache the unblurred backdrop, dirty-rect it, expand the dirty rect by the blur radius (times pyramid levels), and re-blur only that region. (Derived; the padding math itself is UNVERIFIED)

## 7. Continuous-curvature rounded corners

- A continuous-curvature corner can be built two ways: a superellipse |x/a|^n + |y/b|^n = 1 with n a little above 2 for the corner region, or a circular arc joined to the straight edges by two Euler-spiral (clothoid) segments, whose curvature grows linearly with arc length, so curvature is continuous where a plain arc's jumps. (S10)
- The integral of curvature along a corner equals its heading change (pi/2 for a square corner), so the clothoid blend trades straight edge length for a gentler curvature ramp; C2O picks its own blend fraction by eye.
- Rasterising: approximate the corner with cubic Béziers (or evaluate the superellipse implicitly) and use analytic coverage for anti-aliasing. No source read gives a specific method.
- Rasterizing with anti-aliasing: no source read gives the method. Options a GPU implementation would normally use are a signed distance to the Bezier path evaluated per pixel, or a filled path with MSAA; this agent did not verify either. (UNVERIFIED gap)

---

## Numbers

| Technique | Passes | Taps per pixel (per pass or total) | Notes | Source |
|---|---|---|---|---|
| Kawase, 5 passes (0,1,2,2,3) | 5 | 4 bilinear fetches per pass, 16 px averaged | Approximates 35x35 Gaussian | S3 (2014-07-15) |
| Kawase, Bjorge setup for 97x97 | 9 (4 repeated) after 1/16 downsample | 4 fetches per pass | Slightly better PSNR than dual, by a small margin | S1, S2 (2015) |
| Dual, downsample pass | 1 of 4 | 5 fetches, weight 8 | Bilinear on diagonals | S2 (2015) |
| Dual, upsample pass | 1 of 4 | 8 fetches, weight 12 | Tent-like kernel | S2 (2015) |
| Dual, 8-pass total (97x97) | 4 down + 4 up | about 12.3 fetches per source pixel (derived) | Fastest in S2 comparison; 7% of linear-sampling bandwidth | S2 (2015); fetch total derived |
| Separable Gaussian, linear sampling | 2 (horizontal, vertical) | 5x5 taps per pass; a 9x9 kernel costs about the same as 5x5 | Hardware texel filtering | S1 (2015) |
| Plain 5x5 box, separated | 2 | 5 + 5 = 10 samples | 25 samples unseparated | S1 (2015) |
| Separable Gaussian 7x7, linear sampling | 2 | 4 fetches per pass | Speedup nearly 2x | S3 (2014-07-15) |
| Moving-average box (GPU) | 2 or 3 | O(1) per pixel, radius-independent | Worthwhile at about 127x127 and up | S3 (2014-07-15) |
| Running-sum Gaussian, proposed k=3 | per 1-D pass | 4k adds, 2k mults = 12 adds, 6 mults per pixel per pass | Fastest in S4 tests | S4 (2011-07-25) |
| Young and van Vliet IIR | per 1-D pass | 4k adds, 4k+4 mults (k=3: 12, 16) | Two passes not parallel | S4 (2011-07-25) |
| Deriche IIR | per 1-D pass | 8k-2 adds, 8k mults (k=2: 14, 16) | Slower than proposed | S4 (2011-07-25) |
| libblur box blur NEON, RGB 3000x4000 r=77 | multithreaded | 3.71 ms (about 0.31 ms/MP) | Hardware not stated | S13 (v0.22.0) |
| libblur stack blur NEON, RGB 3000x4000 r=77 | multithreaded | 4.95 ms (about 0.41 ms/MP) | "Quite close to gaussian" | S13 (v0.22.0) |
| libblur fixed-point Gaussian NEON, RGB 3000x4000 k=151 | multithreaded | 26.68 ms (about 2.2 ms/MP) | 1-3% error per project | S13 (v0.22.0) |
| libblur exact Gaussian NEON, RGB 3000x4000 k=151 | multithreaded | 49.40 ms (about 4.1 ms/MP) | Reference | S13 (v0.22.0) |
| Intel desktop GPU, 127x127 Gaussian full res | GPU | 3 ms at 2560x1600 | Text value | S3 (2014-07-15) |
| Intel desktop GPU, 63x63 Gaussian half res | GPU | 0.5 ms at 2560x1600 | Nearly same quality | S3 (2014-07-15) |
| Intel desktop GPU, quarter-res buffer | GPU | 0.17 ms | Text value | S3 (2014-07-15) |
| Schlick Fresnel, ior 1.52 | per pixel | 1 pow chain | r0 about 0.043 | S6 (1994) |
| IGN dither | per pixel | 0 lookups, ALU only | Formula in S7 | S7 (2016-10-30) |

---

## UNVERIFIED

- Original Kawase GDC 2003 slides: not found; only the talk title was seen (via S1 references and a search excerpt).
- Bjorge slides: mapping of PSNR values (49.78, 50.02 dB) to methods; mapping of frame-time values (41.9, 23.5, 21.4, 19.2, 9.9, 7.0, 4.5, 2.8, 2.8, 1.7 ms) to methods and to 720p versus 1080p; mapping of bandwidth and cache-hit percentages to methods. Hardware was a Mali-T760 MP8 (named in slides).
- Dual-filter fetch total of about 12.3 per source pixel: this agent's arithmetic from the kernels, not a source figure.
- libblur benchmark hardware, thread count and version-to-version consistency (an older search snippet listed different numbers for an earlier version; not used).
- Tap offsets and divisors used by existing compositor blur effects: the one docs page returned 410; nothing else read. Upsample divisor 12 for the dual filter is confirmed by S2.
- Dual-filter Unity write-up (S22): search excerpt only.
- Kutskir box-blur primary blog post: not reached; the three-pass claim comes from a secondary port.
- Demofox dithering ranking (white worst, IGN middle, blue best): search excerpt only.
- IGN venue (SIGGRAPH 2014) and original author talk slides: not verified.
- Refraction offset derived from SDF gradient (no source found; we use a height field).
- Shape-lens and frosted-rounded-rect shader write-ups: not read.
- Inner shadow technique: no source read.
- Luminance threshold for choosing light or dark text on glass: no source found.
- W3C working-group note that the WCAG relative luminance formula differs from the IEC sRGB standard: search excerpt only, not read in full.
- Compositor damage padding math: search excerpts only; the exact formula is not known.
- KWin blur cache removal and the February 2026 regression: search excerpt only.
- Niri wallpaper blur reuse: search excerpt only.
- Rasterization of superellipse or Bezier corners with anti-aliasing: no source read.
- Mali frame-time and bandwidth figures: see the first UNVERIFIED item.
