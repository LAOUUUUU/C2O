#!/usr/bin/env python3
"""Mutation checks for c2o-gfx. Our own code.

Copies the library, its tests and mk/gfx.mk into a scratch directory (never
the live checkout), applies one mutant at a time, rebuilds and runs
`make -f mk/gfx.mk test-gfx` there, and reports which mutants the tests
caught. A mutant that does not compile is reported as INVALID: it proves
nothing.

    nice -n 15 python3 -I tests/host/gfx/mutate.py <scratch-dir> [name-filter]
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
                               ["build/host/test_gfx_" + t for t in ("math", "color", "path", "raster", "canvas")],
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
    only = sys.argv[2] if len(sys.argv) > 2 else ""
    setup(scratch)
    base = run(scratch, os.path.join(scratch, "baseline.log"))
    if base != "survived":
        print("baseline not green:", base)
        return 1
    results = {}
    for name, rel, old, new in MUTANTS:
        if only and only not in name:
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
