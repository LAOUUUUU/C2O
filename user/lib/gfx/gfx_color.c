/* c2o-gfx: colour tables, pixel rows, conversion, dither and blending.
 * Our own code. The sRGB transfer function is the one in IEC 61966-2-1
 * (piecewise: linear below 0.04045 / 0.0031308, power 2.4 above).
 *
 * Pixels are blended as premultiplied 16-bit linear light. 8-bit pixels
 * are premultiplied in their sRGB encoding (as client buffers usually are),
 * so a load unpremultiplies in 8 bits, decodes through gfx_dec8 and
 * premultiplies in linear; a store does the reverse through gfx_enc16,
 * which keeps 8 fraction bits so a dithered store can round with noise.
 */
#include "gfx_internal.h"
#pragma STDC FP_CONTRACT OFF /* no fused multiply-add: the same bits everywhere */
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

uint16_t gfx_dec8[256];
uint16_t gfx_enc16[65536];
int gfx_ready;
/* Dither offsets in 1/256 code, triangular in [-255, 255]: a 64x64 tile per
 * channel, made from gfx_dither_hash so it is the same everywhere. */
static int16_t dith[3][64 * 64];

static double decode(double c) { return c <= 0.04045 ? c / 12.92 : gfx_pow((c + 0.055) / 1.055, 2.4); }
static double encode(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * gfx_pow(l, 1.0 / 2.4) - 0.055; }

void gfx_init(void) {
    if (gfx_ready) return;
    for (int i = 0; i < 256; i++) gfx_dec8[i] = (uint16_t)(decode(i / 255.0) * 65535.0 + 0.5);
    for (int v = 0; v < 65536; v++) {
        /* floor, not round: then (enc + 128) >> 8 rounds exactly (no double rounding) */
        double e = encode(v / 65535.0) * 255.0 * 256.0;
        gfx_enc16[v] = (uint16_t)(e > 65280.0 ? 65280.0 : e);
    }
    for (uint32_t k = 0; k < 3; k++)
        for (int32_t i = 0; i < 64 * 64; i++) {
            uint32_t h = gfx_dither_hash(i & 63, i >> 6, k);
            dith[k][i] = (int16_t)((int32_t)(h & 255u) + (int32_t)((h >> 8) & 255u) - 255);
        }
    gfx_ready = 1;
}

uint16_t gfx_srgb8_to_linear16(uint8_t v) { gfx_init(); return gfx_dec8[v]; }
uint8_t gfx_linear16_to_srgb8(uint16_t v) { gfx_init(); return (uint8_t)((gfx_enc16[v] + 128u) >> 8); }

int gfx_bytes_per_pixel(enum gfx_format f) {
    switch (f) {
    case GFX_ARGB8888: case GFX_XRGB8888: return 4;
    case GFX_A8: return 1;
    case GFX_RGBA16: return 8;
    }
    return 0;
}

int gfx_image_check(const gfx_image *im) {
    if (!im) return GFX_EINVAL;
    int bpp = gfx_bytes_per_pixel(im->format);
    if (!bpp || im->width < 0 || im->height < 0 || im->width > GFX_MAX_SIDE || im->height > GFX_MAX_SIDE)
        return GFX_EINVAL;
    if (im->width == 0 || im->height == 0) return GFX_OK;
    if (!im->data || im->stride < 0 || (int64_t)im->stride < (int64_t)im->width * bpp) return GFX_EINVAL;
    if ((uint64_t)im->stride * (uint64_t)im->height > GFX_MAX_BYTES) return GFX_EINVAL;
    return GFX_OK;
}

gfx_color16 gfx_color_from_argb(uint32_t argb) {
    gfx_init();
    uint32_t a = (argb >> 24) * 257u;
    gfx_color16 c;
    c.r = gfx_mul16(gfx_dec8[(argb >> 16) & 255], a);
    c.g = gfx_mul16(gfx_dec8[(argb >> 8) & 255], a);
    c.b = gfx_mul16(gfx_dec8[argb & 255], a);
    c.a = (uint16_t)a;
    return c;
}

/* Unpremultiply a linear channel: round(c * 65535 / a), clamped. */
static uint32_t unpremul16(uint32_t c, uint32_t a) {
    if (c >= a) return 65535;
    return (c * 65535u + a / 2) / a;
}

uint32_t gfx_color_to_argb(gfx_color16 c) {
    gfx_init();
    if (c.a == 0) return 0;
    uint32_t a8 = ((uint32_t)c.a * 255u + 32767u) / 65535u;
    uint32_t r = (gfx_enc16[unpremul16(c.r, c.a)] + 128u) >> 8;
    uint32_t g = (gfx_enc16[unpremul16(c.g, c.a)] + 128u) >> 8;
    uint32_t b = (gfx_enc16[unpremul16(c.b, c.a)] + 128u) >> 8;
    return a8 << 24 | r << 16 | g << 8 | b;
}

uint32_t gfx_dither_hash(int32_t x, int32_t y, uint32_t k) {
    uint32_t h = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u ^ (k + 1u) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}

/* One sRGB-encoded channel from a linear one: round, or round with a
 * triangular dither of +-1 code (two uniform thresholds summed). */
static uint32_t enc_channel(uint32_t lin, int dither, int32_t x, int32_t y, uint32_t k) {
    int32_t e = (int32_t)gfx_enc16[lin] + 128;
    if (dither) {
        e += dith[k][(y & 63) * 64 + (x & 63)];
        if (e < 0) e = 0;
        if (e > 65535) e = 65535;
    }
    return (uint32_t)e >> 8;
}

void gfx_load_row(uint16_t *out, const gfx_image *im, int32_t x, int32_t y, int32_t n) {
    const uint8_t *row = im->data + (size_t)y * (size_t)im->stride;
    switch (im->format) {
    case GFX_RGBA16:
        __builtin_memcpy(out, row + (size_t)x * 8, (size_t)n * 8);
        return;
    case GFX_A8:
        for (int32_t i = 0; i < n; i++) {
            out[4 * i] = out[4 * i + 1] = out[4 * i + 2] = 0;
            out[4 * i + 3] = (uint16_t)(row[x + i] * 257u);
        }
        return;
    case GFX_XRGB8888:
    case GFX_ARGB8888: {
        int opaque = im->format == GFX_XRGB8888;
        const uint8_t *p = row + (size_t)x * 4;
        for (int32_t i = 0; i < n; i++, p += 4) {
            uint32_t b = p[0], g = p[1], r = p[2], a = opaque ? 255u : p[3];
            uint16_t *o = out + 4 * i;
            if (a == 255) {
                o[0] = gfx_dec8[r]; o[1] = gfx_dec8[g]; o[2] = gfx_dec8[b]; o[3] = 65535;
            } else if (a == 0) {
                o[0] = o[1] = o[2] = o[3] = 0;
            } else {
                uint32_t a16 = a * 257u;
                r = r >= a ? 255 : (r * 255u + a / 2) / a;
                g = g >= a ? 255 : (g * 255u + a / 2) / a;
                b = b >= a ? 255 : (b * 255u + a / 2) / a;
                o[0] = gfx_mul16(gfx_dec8[r], a16);
                o[1] = gfx_mul16(gfx_dec8[g], a16);
                o[2] = gfx_mul16(gfx_dec8[b], a16);
                o[3] = (uint16_t)a16;
            }
        }
        return;
    }
    }
}

void gfx_store_row(const gfx_image *im, int32_t x, int32_t y, int32_t n, const uint16_t *in, int dither) {
    uint8_t *row = im->data + (size_t)y * (size_t)im->stride;
    switch (im->format) {
    case GFX_RGBA16:
        __builtin_memcpy(row + (size_t)x * 8, in, (size_t)n * 8);
        return;
    case GFX_A8:
        for (int32_t i = 0; i < n; i++) row[x + i] = (uint8_t)(((uint32_t)in[4 * i + 3] * 255u + 32767u) / 65535u);
        return;
    case GFX_XRGB8888:
    case GFX_ARGB8888: {
        int opaque = im->format == GFX_XRGB8888;
        uint8_t *p = row + (size_t)x * 4;
        for (int32_t i = 0; i < n; i++, p += 4) {
            const uint16_t *c = in + 4 * i;
            int32_t px = x + i;
            uint32_t a = c[3];
            if (opaque || a == 65535) {
                uint32_t r = c[0], g = c[1], b = c[2];
                if (opaque && a != 65535 && a) { /* show what an opaque surface would */
                    r = unpremul16(r, a); g = unpremul16(g, a); b = unpremul16(b, a);
                } else if (opaque && !a) { r = g = b = 0; }
                p[2] = (uint8_t)enc_channel(r, dither, px, y, 0);
                p[1] = (uint8_t)enc_channel(g, dither, px, y, 1);
                p[0] = (uint8_t)enc_channel(b, dither, px, y, 2);
                p[3] = 255;
            } else if (a == 0) {
                p[0] = p[1] = p[2] = p[3] = 0;
            } else {
                uint32_t a8 = (a * 255u + 32767u) / 65535u;
                if (a8 == 0) { p[0] = p[1] = p[2] = p[3] = 0; continue; }
                uint32_t r = enc_channel(unpremul16(c[0], a), dither, px, y, 0);
                uint32_t g = enc_channel(unpremul16(c[1], a), dither, px, y, 1);
                uint32_t b = enc_channel(unpremul16(c[2], a), dither, px, y, 2);
                p[2] = (uint8_t)((r * a8 + 127u) / 255u);
                p[1] = (uint8_t)((g * a8 + 127u) / 255u);
                p[0] = (uint8_t)((b * a8 + 127u) / 255u);
                p[3] = (uint8_t)a8;
            }
        }
        return;
    }
    }
}

int gfx_convert(const gfx_image *dst, const gfx_image *src, int dither) {
    if (gfx_image_check(dst) || gfx_image_check(src)) return GFX_EINVAL;
    if (dst->width != src->width || dst->height != src->height) return GFX_EINVAL;
    gfx_init();
    uint16_t buf[4 * 256];
    for (int32_t y = 0; y < src->height; y++)
        for (int32_t x = 0; x < src->width; x += 256) {
            int32_t n = src->width - x < 256 ? src->width - x : 256;
            gfx_load_row(buf, src, x, y, n);
            gfx_store_row(dst, x, y, n, buf, dither);
        }
    return GFX_OK;
}

/* ---- blending ---- */

static inline uint16_t sat16(uint32_t v) { return v > 65535u ? 65535 : (uint16_t)v; }

void gfx_blend_row_scalar(uint16_t *dst, const uint16_t *src, const uint16_t *cov, int32_t n, enum gfx_blend mode) {
    for (int32_t i = 0; i < n; i++, dst += 4, src += 4) {
        uint32_t c = cov[i];
        if (c == 0) continue;
        uint32_t ic = 65535u - c;
        switch (mode) {
        case GFX_BLEND_SRC_OVER: {
            uint16_t s[4];
            for (int k = 0; k < 4; k++) s[k] = gfx_mul16(src[k], c);
            uint32_t inv = 65535u - s[3];
            for (int k = 0; k < 4; k++) dst[k] = sat16((uint32_t)s[k] + gfx_mul16(dst[k], inv));
            break;
        }
        case GFX_BLEND_SRC:
            for (int k = 0; k < 4; k++) dst[k] = sat16((uint32_t)gfx_mul16(src[k], c) + gfx_mul16(dst[k], ic));
            break;
        case GFX_BLEND_CLEAR:
            for (int k = 0; k < 4; k++) dst[k] = gfx_mul16(dst[k], ic);
            break;
        case GFX_BLEND_MULTIPLY: {
            uint32_t sa = src[3], da = dst[3];
            for (int k = 0; k < 4; k++) {
                uint32_t s = src[k], d = dst[k];
                /* one rounding of the exact sum s*d + s*(1-da) + d*(1-sa) */
                uint64_t f = (uint64_t)s * d + (uint64_t)s * (65535u - da) + (uint64_t)d * (65535u - sa);
                uint32_t fr = (uint32_t)((f * 2 + 65535u) / 131070u);
                dst[k] = sat16((uint32_t)gfx_mul16(sat16(fr), c) + gfx_mul16(d, ic));
            }
            break;
        }
        case GFX_BLEND_SCREEN:
            for (int k = 0; k < 4; k++) {
                uint32_t s = src[k], d = dst[k];
                uint32_t f = s + d - gfx_mul16(s, d);
                dst[k] = sat16((uint32_t)gfx_mul16(sat16(f), c) + gfx_mul16(d, ic));
            }
            break;
        case GFX_BLEND_PLUS:
            for (int k = 0; k < 4; k++) dst[k] = sat16((uint32_t)dst[k] + gfx_mul16(src[k], c));
            break;
        }
    }
}

#ifdef __ARM_NEON
/* Two pixels at a time: x = a*b + 32768; (x + (x >> 16)) >> 16, as gfx_mul16. */
static inline uint16x8_t mul16x8(uint16x8_t a, uint16x8_t b) {
    uint32x4_t lo = vmlal_u16(vdupq_n_u32(32768u), vget_low_u16(a), vget_low_u16(b));
    uint32x4_t hi = vmlal_u16(vdupq_n_u32(32768u), vget_high_u16(a), vget_high_u16(b));
    lo = vaddq_u32(lo, vshrq_n_u32(lo, 16));
    hi = vaddq_u32(hi, vshrq_n_u32(hi, 16));
    return vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16));
}

static void src_over_neon(uint16_t *dst, const uint16_t *src, const uint16_t *cov, int32_t n) {
    int32_t i = 0;
    const uint16x8_t ones = vdupq_n_u16(65535);
    for (; i + 2 <= n; i += 2) {
        uint16x8_t c = vcombine_u16(vdup_n_u16(cov[i]), vdup_n_u16(cov[i + 1]));
        uint16x8_t s = mul16x8(vld1q_u16(src + 4 * i), c);
        /* each pixel's alpha in all four lanes */
        uint16x8_t sa = vcombine_u16(vdup_lane_u16(vget_low_u16(s), 3), vdup_lane_u16(vget_high_u16(s), 3));
        uint16x8_t d = mul16x8(vld1q_u16(dst + 4 * i), vsubq_u16(ones, sa));
        vst1q_u16(dst + 4 * i, vqaddq_u16(s, d));
    }
    if (i < n) gfx_blend_row_scalar(dst + 4 * i, src + 4 * i, cov + i, n - i, GFX_BLEND_SRC_OVER);
}
#endif

void gfx_blend_row(uint16_t *dst, const uint16_t *src, const uint16_t *cov, int32_t n, enum gfx_blend mode) {
#ifdef __ARM_NEON
    if (mode == GFX_BLEND_SRC_OVER) { src_over_neon(dst, src, cov, n); return; }
#endif
    gfx_blend_row_scalar(dst, src, cov, n, mode);
}
