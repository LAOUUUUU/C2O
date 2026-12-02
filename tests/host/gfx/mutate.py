#!/usr/bin/env python3
"""Mutation checks for c2o-gfx. Our own code.

Copies the library, its tests and mk/gfx.mk into a scratch directory (never
the live checkout), applies one mutant at a time, rebuilds and runs
`make -f mk/gfx.mk test-gfx` there, and reports which mutants the tests
caught. A mutant that does not compile is reported as INVALID: it proves
nothing.

    nice -n 15 python3 -I tests/host/gfx/mutate.py <scratch-dir> [filter[,filter...]]

A mutant runs when its name contains any of the filters.
"""
import os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
L = "user/lib/gfx/"

# (name, file, old text, new text): the old text must occur exactly once.
MUTANTS = [
    ("sin-series", L + "gfx_math.c", "p = -1.0 / 6.0 + r2 * p;", "p = -1.0 / 6.5 + r2 * p;"),
    ("sin-reduce-round", L + "gfx_math.c", "x * TWO_OVER_PI + 0.5", "x * TWO_OVER_PI + 0.4"),
    ("log2-exponent", L + "gfx_math.c", "{ m *= 0.5; e += 1; }", "{ m *= 0.5; }"),
    ("matrix-mul-translate", L + "gfx_math.c", "r.e = n.a * m.e + n.c * m.f + n.e;", "r.e = n.a * m.e + n.c * m.f;"),
    ("atan-reduce", L + "gfx_math.c", "for (int i = 0; i < 2; i++) z = z /", "for (int i = 0; i < 1; i++) z = z /"),
    ("mul16-round", L + "gfx_internal.h", "uint32_t x = a * b + 32768u;", "uint32_t x = a * b + 32767u;"),
    ("enc-table-round", L + "gfx_color.c", "double e = encode(v / 65535.0) * 255.0 * 256.0;", "double e = encode(v / 65535.0) * 255.0 * 256.0 + 128.0;"),
    ("load-unpremul-round", L + "gfx_color.c", "r = r >= a ? 255 : (r * 255u + a / 2) / a;", "r = r >= a ? 255 : (r * 255u) / a;"),
    ("store-a8-round", L + "gfx_color.c", "row[x + i] = (uint8_t)(((uint32_t)in[4 * i + 3] * 255u + 32767u) / 65535u);", "row[x + i] = (uint8_t)(((uint32_t)in[4 * i + 3] * 255u) / 65535u);"),
    ("srcover-ignores-cov", L + "gfx_color.c", "uint32_t inv = 65535u - s[3];", "uint32_t inv = 65535u - src[3];"),
    ("neon-srcover-alpha", L + "gfx_color.c", "uint16x8_t d = mul16x8(vld1q_u16(dst + 4 * i), vsubq_u16(ones, sa));", "uint16x8_t d = mul16x8(vld1q_u16(dst + 4 * i), vsubq_u16(ones, vshrq_n_u16(sa, 1)));"),
    ("dither-bias", L + "gfx_color.c", "(int32_t)((h >> 8) & 255u) - 255);", "(int32_t)((h >> 8) & 255u) - 200);"),
    ("screen-formula", L + "gfx_color.c", "uint32_t f = s + d - gfx_mul16(s, d);", "uint32_t f = s + d - gfx_mul16(s, s);"),
    ("multiply-term", L + "gfx_color.c", "+ (uint64_t)d * (65535u - sa);", "+ 0 * (uint64_t)d * (65535u - sa);"),
    ("corner-shift", L + "gfx_path.c", "double h = R * a * a / 6.0;", "double h = R * a * a / 3.0;"),
    ("corner-end-curvature", L + "gfx_path.c", "double e = 3.0 * d * d / (2.0 * R * sa);", "double e = 2.0 * d * d / (2.0 * R * sa);"),
    ("restart-after-close", L + "gfx_path.c", "if (vb == GFX_MOVE) { *start = p->pts[pi]; return -1; }", "if (vb == GFX_MOVE) { *start = (gfx_point){ 0.0f * (float)pi, 0 }; return -1; }"),
    ("arc-handle", L + "gfx_path.c", "float hk = 4.0f / 3.0f * gfx_sinf(step / 4)", "float hk = 1.0f * gfx_sinf(step / 4)"),
    ("shrink-keeps-too-big", L + "gfx_path.c", "smoothing = lo < 0.05f ? 0 : lo;", "smoothing = hi;"),
    ("emit-floor", L + "gfx_raster.c", "int64_t t = (int64_t)__builtin_floor(p->s + 0.5);", "int64_t t = (int64_t)__builtin_floor(p->s);"),
    ("area-split", L + "gfx_raster.c", "emit(p, c, share * (1 - m));", "emit(p, c, share * (1 - m * 0.9));"),
    ("evenodd-fold", L + "gfx_raster.c", "if (v > 65536u) v = 131072u - v;", "if (v > 65536u) v = 65536u;"),
    ("yclip-top", L + "gfx_raster.c", "double top = -1.0, bot", "double top = 0.5, bot"),
    ("flatten-coarse", L + "gfx_raster.c", "steps = __builtin_sqrt(0.75 * dd / GFX_FLATTEN_TOL);", "steps = __builtin_sqrt(0.0075 * dd / GFX_FLATTEN_TOL);"),
    ("span-stops-early", L + "gfx_raster.c", "int32_t x0 = lo[i], x1 = right[i] ? W - 1 :", "int32_t x0 = lo[i], x1 = 0 ? W - 1 :"),
    ("acc-not-cleared", L + "gfx_raster.c", "                run += a[x];\n                a[x] = 0;", "                run += a[x];"),
    ("left-part-dropped", L + "gfx_raster.c", "emit(p, 0, total * ((e - x0) / len));", "(void)e;"),
    ("inner-corner-range", L + "gfx_stroke.c", "-t <= l0 * 0.5 && u >= 0 && u <= l1 * 0.5", "-t <= l0 * 50 && u >= 0 && u <= l1 * 50"),
    ("miter-tip", L + "gfx_stroke.c", "mul(add(n0, n1), 1.0 / (1.0 + dot))", "mul(add(n0, n1), 0.5)"),
    ("arc-area-keep", L + "gfx_stroke.c", "double grow = as > 1e-9 ? __builtin_sqrt(as / gfx_sinf((float)as)) : 1.0;", "double grow = as > 1e-9 ? 1.0 : 1.0;"),
    ("square-cap", L + "gfx_stroke.c", "sp e = mul(d, k->hw);", "sp e = mul(d, k->hw * 0.5);"),
    ("closed-one-loop", L + "gfx_stroke.c", "        side(k, v, n, 1);\n        flush(k);\n        for", "        side(k, v, n, 1);\n        for"),
    ("restore-keeps-state", L + "gfx_canvas.c", "    c->st = c->saved[--c->depth];", "    --c->depth;"),
    ("clip-mask-not-combined", L + "gfx_canvas.c", "m[i] = (uint8_t)((m[i] * (uint32_t)c->st.mask[i] + 127u) / 255u);", "m[i] = m[i];"),
    ("fast-path-translucent", L + "gfx_canvas.c", "(blend == GFX_BLEND_SRC_OVER && col.a == 65535)", "(blend == GFX_BLEND_SRC_OVER)"),
    ("bilinear-weight", L + "gfx_canvas.c", "uint32_t top = t00[k] * (256u - wx) + t10[k] * wx;", "uint32_t top = t00[k] * (255u - wx) + t10[k] * wx;"),
    ("gradient-index", L + "gfx_canvas.c", "(int)(t * 255.0 + 0.5);", "(int)(t * 250.0);"),
    ("mask-scale", L + "gfx_canvas.c", "cov[i] = gfx_mul16(cov[i], m[i] * 257u);", "cov[i] = gfx_mul16(cov[i], m[i] * 128u);"),
    ("bulk-rows-opacity", L + "gfx_canvas.c", "    if (s->opacity != 65535)\n        for (int32_t k = 0; k < 4 * n; k++) d[k] = gfx_mul16(d[k], s->opacity);\n}", "}"),
    ("clip-isect", L + "gfx_canvas.c", "int64_t x0 = a.x > b.x ? a.x : b.x,", "int64_t x0 = a.x < b.x ? a.x : b.x,"),
    ("paint-opacity-solid", L + "gfx_canvas.c", "col.a = gfx_mul16(col.a, s->opacity);", "(void)0;"),
    # the fixes from the G6 review
    ("free-past-saved", L + "gfx_canvas.c", "for (int i = 0; i < stored; i++)", "for (int i = 0; i < c->depth + 0 * stored; i++)"),
    ("clip-fails-open", L + "gfx_canvas.c", "    note(c, e);\n    c->st.clip.w = c->st.clip.h = 0;", "    note(c, e);"),
    ("dot-orientation", L + "gfx_stroke.c", "arc(k, p, (sp){ h, 0 }, -3.141592653589793);", "arc(k, p, (sp){ h, 0 }, 3.141592653589793);"),
    ("reversal-join", L + "gfx_stroke.c", "arc(k, p, n0, -turn);", "arc(k, p, n0, crs(n0, n1) >= 0 ? turn : -turn);"),
    # ("closed-two-points": n == 2 -> n == 3 is equivalent: two loops of the same
    #  two-point outline wind the same way, so they give the same pixels.)
    ("no-work-limit", L + "gfx_internal.h", "#define GFX_MAX_WORK 6.4e7", "#define GFX_MAX_WORK 6.4e17"),
    ("raw-path-unclosed", L + "gfx_raster.c", "if (!open && vb != GFX_MOVE && vb != GFX_CLOSE) { start = cur; open = 1; }", "(void)0;"),
    ("huge-angle", L + "gfx_math.c", "        if (!(x > -1e15 && x < 1e15)) x = 0;", ""),
    # the glass material (G10)
    ("glass-floor-ratio", L + "gfx_glass.c", "(k == 0 && g->variant == GFX_GLASS_THIN ? 7.0 : 4.5) * 1.02", "(k == 0 && g->variant == GFX_GLASS_THIN ? 7.0 : 4.0) * 1.02"),
    ("glass-floor-channel", L + "gfx_glass.c", "fb->t1[i] = (float)need_tint(f, lum(p[0] / 65535.0, p[1] / 65535.0, p[2] / 65535.0));", "fb->t1[i] = (float)need_tint(f, lum(p[1] / 65535.0, p[1] / 65535.0, p[1] / 65535.0));"),
    ("glass-floor-window", L + "gfx_glass.c", "static int32_t floor_window(const gfx_glass *g) { return 2 +", "static int32_t floor_window(const gfx_glass *g) { return 0 +"),
    ("glass-no-max-window", L + "gfx_glass.c", "    max_window(fb->t1, alpha, fb->t2, s.w, s.h, FLOOR_BOX);\n    box(alpha, fb->t1, fb->t2, s.w, s.h, FLOOR_BOX);", "    (void)max_window;\n    box(fb->t1, alpha, fb->t2, s.w, s.h, FLOOR_BOX);\n    __builtin_memcpy(fb->t1, alpha, (size_t)s.w * (size_t)s.h * sizeof(float));"),
    ("glass-min-tint", L + "gfx_glass.c", "double a = fb->t1[i] < vmin ? vmin : fb->t1[i];", "double a = fb->t1[i] + 0 * vmin;"),
    ("glass-light-bound", L + "gfx_glass.c", "if (v > hi) hi = v;\n                    if (v < lo) lo = v;", "if (v > hi) hi = v;\n                    if (v < lo) lo = v;\n                    if (d == 0) hi = v;"),
    ("glass-hysteresis", L + "gfx_glass.c", "now_ms - st->pending_since_ms >= GFX_GLASS_HYSTERESIS_MS", "now_ms - st->pending_since_ms >= 0"),
    ("glass-fg-rule", L + "gfx_glass.c", "int other_better = need_pref > 0.6 && need_other + 0.3 < need_pref;", "int other_better = need_other < need_pref;"),
    ("glass-reach-floor", L + "gfx_glass.c", "int32_t floor_px = 4 * (1 + 2 * FLOOR_BOX + floor_window(g));", "int32_t floor_px = 4 * (1 + FLOOR_BOX);"),
    ("glass-reach-blur", L + "gfx_glass.c", "for (int k = levels; k >= 1; k--) r += 4 << k;   /* pyramid up */", "for (int k = levels; k >= 2; k--) r += 4 << k;   /* pyramid up */"),
    ("glass-align", L + "gfx_glass.c", "#define GFX_GLASS_ALIGN 32", "#define GFX_GLASS_ALIGN 16"),
    ("glass-down-kernel", L + "gfx_glass.c", "uint32_t s = r[3 * clampi(2 * x - 1, 0, w - 1) + k] + 3u * r[3 * clampi(2 * x, 0, w - 1) + k] +", "uint32_t s = r[3 * clampi(2 * x - 1, 0, w - 1) + k] + 3u * r[3 * clampi(2 * x - 1, 0, w - 1) + k] +"),
    ("glass-lift", L + "gfx_glass.c", "double v[3] = { L + 1.4 * (r - L), L + 1.4 * (g - L), L + 1.4 * (b - L) };", "double v[3] = { 1.4 * r + 0 * L, 1.4 * g, 1.4 * b };"),
    ("glass-lens-direction", L + "gfx_glass.c", "double su = u + nx * off[k] / 4.0, sv = v + ny * off[k] / 4.0;", "double su = u - nx * off[k] / 4.0, sv = v - ny * off[k] / 4.0;"),
    ("glass-rim-light", L + "gfx_glass.c", "double ra = 0.06 + 0.16 * (up > 0 ? up : 0);", "double ra = 0.06 + 0 * up;"),
    ("glass-cache-reach", L + "gfx_glass.c", "int hit = c.w > 0 && c.h > 0 && c.x < zx1", "int hit = 0 && c.w > 0 && c.h > 0 && c.x < zx1"),
    ("glass-solid-strength", L + "gfx_glass.c", "int solid = g->level == GFX_GLASS_SOLID || g->strength >= 1.0f;", "int solid = g->level == GFX_GLASS_SOLID;"),
    ("glass-inner-shortcut", L + "gfx_glass.c", "int32_t edge = (int32_t)__builtin_ceil(band + 2.2 * rad) + rim + 4;", "int32_t edge = rim + 1;"),
    ("glass-fg-mask", L + "gfx_glass.c", "uint32_t cv = m[i] * 257u, ic = 65535u - cv;", "uint32_t cv = m[i] * 256u, ic = 65535u - cv;"),
    # the G10 review's fixes
    ("glass-sub-margin", L + "gfx_glass.c", "int32_t m = 2 * FLOOR_BOX + 2;", "int32_t m = FLOOR_BOX;"),
    ("glass-cache-key-levels", L + "gfx_glass.c", "changed && cache->levels == levels && cache->key.x", "changed && cache->key.x"),
    ("glass-cache-key-size", L + "gfx_glass.c", "cache->key.w == br.w && cache->key.h == br.h) {", "1) {"),
    ("glass-cache-dirty", L + "gfx_glass.c", "cache->dirty = rect_union_in(cache->dirty, *changed, cache->key);", "cache->dirty = rect_union_in(*changed, *changed, cache->key);"),
    ("glass-cache-dirty-reset", L + "gfx_glass.c", "cache->dirty = (gfx_irect){ 0, 0, 0, 0 };\n            cache->valid = 1;", "cache->valid = 1;"),
    ("glass-solid-invalidates", L + "gfx_glass.c", "if (solid && cache) cache->valid = 0;", "if (0 && solid && cache) cache->valid = 0;"),
    ("glass-rebuild-invalidates", L + "gfx_glass.c", "if (cache && !cached) cache->valid = 0;", "if (0 && cache && !cached) cache->valid = 0;"),
    ("glass-error-invalidates", L + "gfx_glass.c", "if (e && cache) cache->valid = 0;", "if (0 && e && cache) cache->valid = 0;"),
    ("glass-pending-reset", L + "gfx_glass.c", "} else st->pending = 0;\n            fg = st->fg;", "}\n            fg = st->fg;"),
    ("glass-clock-back", L + "gfx_glass.c", "else if ((int32_t)(now_ms - st->pending_since_ms) < 0) st->pending_since_ms = now_ms;", "else if (0) st->pending_since_ms = now_ms;"),
    ("glass-dispersion-step", L + "gfx_glass.c", "disp = 0.5 * g->scale * (1 - t);", "disp = m > 0 ? 0.5 * g->scale : 0;"),
    ("glass-dispersion-off", L + "gfx_glass.c", "off[0] = m + disp;", "off[0] = m;"),
    ("glass-rim-width", L + "gfx_glass.c", "int32_t rim = (int32_t)(g->scale + 0.5) < 1 ? 1 : (int32_t)(g->scale + 0.5);", "int32_t rim = 1;"),
    ("glass-window-dispersion", L + "gfx_glass.c", "lens_px(g) / 4.0 + g->scale / 8.0);", "lens_px(g) / 4.0);"),
    ("glass-reach-dispersion", L + "gfx_glass.c", "double lens = lens_px(g) + 0.5 * g->scale + 2;", "double lens = lens_px(g) + 2;"),
    ("glass-reach-blur-tail", L + "gfx_glass.c", "return r + 5;", "return r + 4;"),
    ("glass-choice-tokens", L + "gfx_glass.c", "floor_init(&fp, g, text, g->prefer);", "floor_init(&fp, g, g->tokens, g->prefer);"),
    ("glass-out-tokens", L + "gfx_glass.c", "out->tokens = g->tokens ? g->tokens : GFX_TOKEN_TEXT;", "out->tokens = g->tokens;"),
    ("glass-fg-token-set", L + "gfx_glass.c", "if (k < 0 || !(o->tokens & token)) return GFX_EINVAL;", "if (k < 0) return GFX_EINVAL;"),
    ("glass-tint-fallback", L + "gfx_glass.c", "{ out->tint_min = all_min; out->tint_max = all_max; }", "{ out->tint_min = 0; out->tint_max = 0; }"),
    ("glass-align-check", L + "gfx_glass.c", "!(((uintptr_t)im->data | (uintptr_t)im->stride) & 1);", "1;"),
    ("glass-scale-limit", L + "gfx_glass.c", "return g->scale > 0 && g->scale <= 16 && g->tokens <= 7;", "return g->scale > 0 && g->tokens <= 7;"),
    ("glass-solid-no-backdrop", L + "gfx_glass.c", "(!solid && !bd)", "(!bd)"),
    ("glass-coverage-right", L + "gfx_glass.c", "(int64_t)br.x + br.w < (int64_t)need.x + need.w ||", "(int64_t)br.x + br.w < (int64_t)need.x + need.w - 1 ||"),
    ("lut-premultiply", L + "gfx_canvas.c", "s->lut[i].r = gfx_mul16((uint32_t)(ch[0] + 0.5), al);", "s->lut[i].r = (uint16_t)(ch[0] + 0.5);"),
]

COPY = ["user/lib/gfx", "tests/host/gfx", "tests/host/check.h", "mk/gfx.mk"]


def setup(scratch):
    if os.path.exists(scratch):
        shutil.rmtree(scratch)
    for rel in COPY:
        src, dst = os.path.join(ROOT, rel), os.path.join(scratch, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.isdir(src):
            shutil.copytree(src, dst, ignore=shutil.ignore_patterns("mutate.py"))
        else:
            shutil.copy2(src, dst)


def run(scratch, log):
    with open(log, "w") as f:
        build = subprocess.run(["make", "-f", "mk/gfx.mk", "-j3", "B=build"] +
                               ["build/host/test_gfx_" + t for t in ("math", "color", "path", "raster", "canvas", "glass")],
                               cwd=scratch, stdout=f, stderr=subprocess.STDOUT)
        if build.returncode:
            return "INVALID"
        test = subprocess.run(["make", "-f", "mk/gfx.mk", "test-gfx", "B=build"], cwd=scratch,
                              stdout=f, stderr=subprocess.STDOUT)
        return "survived" if test.returncode == 0 else "caught"


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    scratch = os.path.abspath(sys.argv[1])
    if scratch.startswith(ROOT):
        print("refusing: the scratch directory must be outside the checkout")
        return 2
    only = [f for f in sys.argv[2].split(",") if f] if len(sys.argv) > 2 else []
    setup(scratch)
    base = run(scratch, os.path.join(scratch, "baseline.log"))
    if base != "survived":
        print("baseline not green:", base)
        return 1
    results = {}
    for name, rel, old, new in MUTANTS:
        if only and not any(f in name for f in only):
            continue
        path = os.path.join(scratch, rel)
        text = open(path).read()
        if text.count(old) != 1:
            results[name] = "NOT-FOUND"
            print(f"{name:24} NOT-FOUND", flush=True)
            continue
        open(path, "w").write(text.replace(old, new))
        r = run(scratch, os.path.join(scratch, name + ".log"))
        open(path, "w").write(text)
        results[name] = r
        print(f"{name:24} {r}", flush=True)
    caught = sum(1 for r in results.values() if r == "caught")
    print(f"{caught}/{len(results)} caught; survived: "
          + ", ".join(n for n, r in results.items() if r == "survived") +
          "; invalid/not found: " + ", ".join(n for n, r in results.items() if r in ("INVALID", "NOT-FOUND")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
