/* c2o-gfx: colour tables, pixel loads/stores, conversion, dither and the
 * blend kernels, checked against double-precision references. Our own code. */
#include "gfx_test.h"
#include "gfx_internal.h"

static double ref_decode(double c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
static double ref_encode(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * pow(l, 1 / 2.4) - 0.055; }

static void test_tables(void) {
    gfx_init();
    gfx_init(); /* idempotent */
    CHECK_EQ(gfx_srgb8_to_linear16(0), 0);
    CHECK_EQ(gfx_srgb8_to_linear16(255), 65535);
    int bad = 0;
    for (int i = 0; i < 256; i++) {
        double want = ref_decode(i / 255.0) * 65535.0;
        if (fabs(gfx_srgb8_to_linear16((uint8_t)i) - want) > 0.5 + 1e-9) bad++;
        if (i && gfx_srgb8_to_linear16((uint8_t)i) <= gfx_srgb8_to_linear16((uint8_t)(i - 1))) bad++;
        if (gfx_linear16_to_srgb8(gfx_srgb8_to_linear16((uint8_t)i)) != i) bad++; /* round trip */
    }
    CHECK_EQ(bad, 0);
    bad = 0;
    for (int v = 0; v < 65536; v++) {
        double want = ref_encode(v / 65535.0) * 255.0;
        if (fabs(gfx_linear16_to_srgb8((uint16_t)v) - want) > 0.5 + 1e-6) bad++;
    }
    CHECK_EQ(bad, 0);
}

static void test_colors(void) {
    gfx_color16 c = gfx_color_from_argb(0xFFFFFFFF);
    CHECK(c.r == 65535 && c.g == 65535 && c.b == 65535 && c.a == 65535);
    c = gfx_color_from_argb(0x00FF00FF);
    CHECK(c.r == 0 && c.g == 0 && c.b == 0 && c.a == 0);
    c = gfx_color_from_argb(0x80FF0000);
    CHECK_EQ(c.a, 128 * 257);
    CHECK_EQ(c.r, c.a);
    CHECK_EQ(c.g, 0);
    for (int i = 0; i < 256; i++) {
        uint32_t argb = 0xFF000000u | (uint32_t)i << 16 | (uint32_t)(255 - i) << 8 | (uint32_t)(i / 2);
        if (gfx_color_to_argb(gfx_color_from_argb(argb)) != argb) { CHECK(0); break; }
    }
    /* translucent colours come back within one code */
    gfx_color16 h = gfx_color_from_argb(0x80336699);
    uint32_t back = gfx_color_to_argb(h);
    CHECK_EQ(back >> 24, 0x80);
    CHECK(abs((int)((back >> 16) & 255) - 0x33) <= 1);
    CHECK(abs((int)((back >> 8) & 255) - 0x66) <= 1);
    CHECK(abs((int)(back & 255) - 0x99) <= 1);
}

static void test_mul16(void) {
    int bad = 0;
    uint32_t edges[] = { 0, 1, 2, 32767, 32768, 65534, 65535 };
    for (unsigned i = 0; i < 7; i++)
        for (unsigned j = 0; j < 7; j++) {
            uint64_t p = (uint64_t)edges[i] * edges[j];
            if (gfx_mul16(edges[i], edges[j]) != (uint16_t)((p * 2 + 65535) / 131070)) bad++;
        }
    for (int k = 0; k < 4000000; k++) {
        uint32_t a = (uint32_t)(t_rand64() & 0xffff), b = (uint32_t)(t_rand64() & 0xffff);
        uint64_t p = (uint64_t)a * b;
        /* round(p / 65535), ties up */
        if (gfx_mul16(a, b) != (uint16_t)((p * 2 + 65535) / 131070)) bad++;
    }
    CHECK_EQ(bad, 0);
}

/* A valid premultiplied random pixel. */
static void rand_px(uint16_t *p) {
    uint16_t a = (uint16_t)(t_rand64() & 0xffff);
    if ((t_rand64() & 7) == 0) a = 65535;
    if ((t_rand64() & 7) == 0) a = 0;
    for (int k = 0; k < 3; k++) p[k] = a ? (uint16_t)(t_rand64() % ((uint64_t)a + 1)) : 0;
    p[3] = a;
}

static double ref_blend(int mode, double s, double sa, double d, double da, double cov, int alpha) {
    double f;
    switch (mode) {
    case GFX_BLEND_SRC_OVER: return s * cov + d * (1 - sa * cov);
    case GFX_BLEND_SRC: f = s; break;
    case GFX_BLEND_CLEAR: f = 0; break;
    case GFX_BLEND_MULTIPLY: f = alpha ? sa + da - sa * da : s * d + s * (1 - da) + d * (1 - sa); break;
    case GFX_BLEND_SCREEN: f = s + d - s * d; break;
    default: return fmin(1, d + s * cov);
    }
    return f * cov + d * (1 - cov);
}

static void test_blend(void) {
    enum { N = 67 };
    uint16_t src[N * 4], dst[N * 4], ref[N * 4], cov[N];
    int bad = 0, diff = 0;
    for (int round = 0; round < 3000; round++) {
        for (int i = 0; i < N; i++) {
            rand_px(src + 4 * i);
            rand_px(dst + 4 * i);
            cov[i] = (uint16_t)(t_rand64() & 0xffff);
            if ((t_rand64() & 3) == 0) cov[i] = 65535;
            if ((t_rand64() & 7) == 0) cov[i] = 0;
        }
        for (int mode = GFX_BLEND_SRC_OVER; mode <= GFX_BLEND_PLUS; mode++) {
            memcpy(ref, dst, sizeof dst);
            gfx_blend_row_scalar(ref, src, cov, N, (enum gfx_blend)mode);
            uint16_t fast[N * 4];
            memcpy(fast, dst, sizeof dst);
            gfx_blend_row(fast, src, cov, N, (enum gfx_blend)mode);
            if (memcmp(fast, ref, sizeof ref)) diff++; /* NEON and scalar: the same bits */
            for (int i = 0; i < N; i++) {
                double c = cov[i] / 65535.0, sa = src[4 * i + 3] / 65535.0, da = dst[4 * i + 3] / 65535.0;
                for (int k = 0; k < 4; k++) {
                    double w = ref_blend(mode, src[4 * i + k] / 65535.0, sa, dst[4 * i + k] / 65535.0, da, c, k == 3);
                    if (fabs(ref[4 * i + k] - w * 65535.0) > 2.01) { bad++; if (getenv("DBG")) fprintf(stderr, "mode %d k %d err %.2f\n", mode, k, ref[4 * i + k] - w * 65535.0); }
                }
                if (cov[i] == 0 && memcmp(ref + 4 * i, dst + 4 * i, 8)) bad++; /* untouched */
            }
        }
    }
    CHECK_EQ(bad, 0);
    CHECK_EQ(diff, 0);
    /* opaque source, full coverage: exactly the source */
    uint16_t s[4] = { 100, 200, 300, 65535 }, d[4] = { 9, 9, 9, 65535 }, f = 65535;
    gfx_blend_row(d, s, &f, 1, GFX_BLEND_SRC_OVER);
    CHECK(d[0] == 100 && d[1] == 200 && d[2] == 300 && d[3] == 65535);
}

static void test_image_check(void) {
    gfx_image im = { (uint8_t *)"x", 10, 10, 40, GFX_ARGB8888 };
    CHECK(gfx_image_check(&im) == GFX_OK);
    im.stride = 39;
    CHECK(gfx_image_check(&im) == GFX_EINVAL);
    im.stride = 40; im.width = -1;
    CHECK(gfx_image_check(&im) == GFX_EINVAL);
    im.width = 10; im.format = (enum gfx_format)9;
    CHECK(gfx_image_check(&im) == GFX_EINVAL);
    im.format = GFX_ARGB8888; im.data = NULL;
    CHECK(gfx_image_check(&im) == GFX_EINVAL);
    im.data = (uint8_t *)"x"; im.width = 1 << 20; im.height = 1 << 20; im.stride = 4 << 20;
    CHECK(gfx_image_check(&im) == GFX_EINVAL); /* over the size limit */
    im.width = 0; im.height = 0; im.stride = 0;
    CHECK(gfx_image_check(&im) == GFX_OK);
}

static void test_rows(void) {
    /* opaque ARGB round trip: exact */
    gfx_image a = t_image(256, 1, GFX_ARGB8888), b = t_image(256, 1, GFX_ARGB8888);
    for (int x = 0; x < 256; x++) t_set32(&a, x, 0, 0xFF000000u | (uint32_t)x << 16 | (uint32_t)(255 - x) << 8 | (uint32_t)x);
    uint16_t row[256 * 4];
    gfx_load_row(row, &a, 0, 0, 256);
    gfx_store_row(&b, 0, 0, 256, row, 0);
    CHECK(memcmp(a.data, b.data, 256 * 4) == 0);
    /* premultiplied translucent: within one code */
    int bad = 0;
    for (int x = 0; x < 256; x++) {
        uint32_t al = (uint32_t)(t_rand64() % 256);
        uint32_t r = al ? (uint32_t)(t_rand64() % (al + 1)) : 0;
        t_set32(&a, x, 0, al << 24 | r << 16 | r << 8 | r);
    }
    gfx_load_row(row, &a, 0, 0, 256);
    gfx_store_row(&b, 0, 0, 256, row, 0);
    for (int x = 0; x < 256; x++) {
        uint32_t p = t_px32(&a, x, 0), q = t_px32(&b, x, 0);
        for (int k = 0; k < 32; k += 8) if (abs((int)((p >> k) & 255) - (int)((q >> k) & 255)) > 1) bad++;
        if ((q >> 24) != (p >> 24)) bad++;
    }
    CHECK_EQ(bad, 0);
    /* exact rounding: 8-bit unpremultiply rounds to nearest (101 * 255 / 200 = 128.8 -> 129) */
    gfx_image one = t_image(1, 1, GFX_ARGB8888);
    t_set32(&one, 0, 0, 200u << 24 | 101u << 16);
    gfx_load_row(row, &one, 0, 0, 1);
    CHECK_EQ(row[0], gfx_mul16(gfx_srgb8_to_linear16(129), 200 * 257));
    free(one.data);
    /* XRGB: alpha read as opaque and written as 0xFF */
    gfx_image xr = t_image(1, 1, GFX_XRGB8888);
    t_set32(&xr, 0, 0, 0x00102030);
    gfx_load_row(row, &xr, 0, 0, 1);
    CHECK_EQ(row[3], 65535);
    gfx_store_row(&xr, 0, 0, 1, row, 0);
    CHECK_EQ(t_px32(&xr, 0, 0), 0xFF102030);
    /* A8: alpha only */
    gfx_image m = t_image(2, 1, GFX_A8);
    m.data[0] = 0; m.data[1] = 200;
    gfx_load_row(row, &m, 0, 0, 2);
    CHECK(row[3] == 0 && row[7] == 200 * 257 && row[4] == 0);
    row[7] = 100 * 257;
    gfx_store_row(&m, 0, 0, 2, row, 0);
    CHECK_EQ(m.data[1], 100);
    row[7] = 100 * 257 + 200; /* 100.78 -> 101: rounded, not truncated */
    gfx_store_row(&m, 0, 0, 2, row, 0);
    CHECK_EQ(m.data[1], 101);
    /* RGBA16: identity */
    gfx_image w = t_image(3, 1, GFX_RGBA16);
    uint16_t px[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    gfx_store_row(&w, 0, 0, 3, px, 1);
    gfx_load_row(row, &w, 0, 0, 3);
    CHECK(memcmp(row, px, sizeof px) == 0);
    free(a.data); free(b.data); free(xr.data); free(m.data); free(w.data);
}

static void test_convert_dither(void) {
    enum { W = 128, H = 128 };
    gfx_image lin = t_image(W, H, GFX_RGBA16), out = t_image(W, H, GFX_ARGB8888), plain = t_image(W, H, GFX_ARGB8888);
    /* a flat field halfway between two codes */
    uint16_t v = (uint16_t)((gfx_srgb8_to_linear16(100) + gfx_srgb8_to_linear16(101)) / 2);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t *p = (uint16_t *)(lin.data + (size_t)y * (size_t)lin.stride + (size_t)x * 8);
            p[0] = p[1] = p[2] = v; p[3] = 65535;
        }
    CHECK(gfx_convert(&out, &lin, 1) == GFX_OK);
    CHECK(gfx_convert(&plain, &lin, 0) == GFX_OK);
    double sum = 0;
    int far = 0, varied = 0;
    uint32_t p0 = t_px32(&plain, 0, 0);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t q = t_px32(&out, x, y);
            int r = (int)((q >> 16) & 255);
            sum += r;
            if (abs(r - (int)((p0 >> 16) & 255)) > 1) far++;
            if (q != p0) varied++;
            if ((q >> 24) != 255) far++;
        }
    double want = ref_encode(v / 65535.0) * 255.0;
    CHECK_NEAR(sum / (W * H), want, 0.03); /* the mean is kept */
    CHECK_EQ(far, 0);                       /* never more than one code off */
    CHECK(varied > W * H / 8);              /* and it does vary */
    /* deterministic */
    gfx_image again = t_image(W, H, GFX_ARGB8888);
    gfx_convert(&again, &lin, 1);
    CHECK(t_hash(&again) == t_hash(&out));
    /* size mismatch refused */
    gfx_image small = t_image(4, 4, GFX_ARGB8888);
    CHECK(gfx_convert(&small, &lin, 0) == GFX_EINVAL);
    free(lin.data); free(out.data); free(plain.data); free(again.data); free(small.data);
}

int main(void) {
    test_tables();
    test_colors();
    test_mul16();
    test_blend();
    test_image_check();
    test_rows();
    test_convert_dither();
    CHECK_DONE("test_gfx_color");
}
