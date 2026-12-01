/* c2o-gfx: the canvas. Fills, clips, masks, matrices, blend modes, images,
 * gradients, strokes, error handling, and golden scenes compared by hash
 * (GFX_WRITE_PPM=<dir> writes them out to look at; GFX_GOLDEN_PRINT=1
 * prints the hashes). Our own code. */
#include "gfx_test.h"
#include "gfx_internal.h"

static gfx_image fresh(int w, int h, uint32_t fill) {
    gfx_image im = t_image(w, h, GFX_ARGB8888);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) t_set32(&im, x, y, fill);
    return im;
}

static gfx_paint solid(uint32_t argb) { return gfx_paint_solid(gfx_color_from_argb(argb)); }

static void test_init(void) {
    gfx_canvas c;
    gfx_image im = fresh(8, 8, 0);
    CHECK_EQ(gfx_canvas_init(&c, &im, &t_al), GFX_OK);
    gfx_canvas_free(&c);
    gfx_image bad = im;
    bad.stride = 3;
    CHECK_EQ(gfx_canvas_init(&c, &bad, &t_al), GFX_EINVAL);
    for (int b = 0; b < 6; b++) { /* every allocation refused in turn */
        t_budget = b;
        int e = gfx_canvas_init(&c, &im, &t_al_budget);
        if (e == GFX_OK) gfx_canvas_free(&c);
        else CHECK_EQ(e, GFX_ENOMEM);
    }
    free(im.data);
}

static void test_fill_basic(void) {
    gfx_image im = fresh(20, 20, 0xFF102030);
    gfx_canvas c;
    gfx_canvas_init(&c, &im, &t_al);
    gfx_paint p = solid(0xFF336699);
    gfx_fill_rect(&c, 5, 5, 10, 4, &p, GFX_BLEND_SRC_OVER);
    int bad = 0;
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 20; x++) {
            int in = x >= 5 && x < 15 && y >= 5 && y < 9;
            if (t_px32(&im, x, y) != (in ? 0xFF336699u : 0xFF102030u)) bad++;
        }
    CHECK_EQ(bad, 0); /* exact inside, untouched outside */
    /* translucent white over black: the linear-light mix, encoded */
    gfx_image k = fresh(4, 4, 0xFF000000);
    gfx_canvas c2;
    gfx_canvas_init(&c2, &k, &t_al);
    gfx_paint half = solid(0x80FFFFFF);
    gfx_fill_rect(&c2, 0, 0, 4, 4, &half, GFX_BLEND_SRC_OVER);
    double lin = 128.0 / 255.0; /* half-ish of white, in linear light */
    double enc = (lin <= 0.0031308 ? 12.92 * lin : 1.055 * pow(lin, 1 / 2.4) - 0.055) * 255;
    uint32_t v = t_px32(&k, 1, 1);
    CHECK(abs((int)((v >> 16) & 255) - (int)lround(enc)) <= 1);
    CHECK_EQ(v >> 24, 255);
    /* opacity in the paint */
    gfx_image o = fresh(2, 2, 0xFF000000);
    gfx_canvas c3;
    gfx_canvas_init(&c3, &o, &t_al);
    gfx_paint w = solid(0xFFFFFFFF);
    w.opacity = 32896; /* 128/255 */
    gfx_fill_rect(&c3, 0, 0, 2, 2, &w, GFX_BLEND_SRC_OVER);
    CHECK(abs((int)(t_px32(&o, 0, 0) & 255) - (int)(t_px32(&k, 0, 0) & 255)) <= 1);
    gfx_canvas_free(&c); gfx_canvas_free(&c2); gfx_canvas_free(&c3);
    free(im.data); free(k.data); free(o.data);
}

static void test_clip_save(void) {
    gfx_image im = fresh(20, 20, 0xFF000000);
    gfx_canvas c;
    gfx_canvas_init(&c, &im, &t_al);
    gfx_paint p = solid(0xFFFFFFFF);
    gfx_save(&c);
    gfx_clip_rect(&c, (gfx_irect){ 2, 2, 5, 5 });
    gfx_clip_rect(&c, (gfx_irect){ 4, 0, 100, 100 }); /* intersects */
    gfx_fill_rect(&c, 0, 0, 20, 20, &p, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&im, 5, 5), 0xFFFFFFFF);
    CHECK_EQ(t_px32(&im, 3, 3), 0xFF000000);
    CHECK_EQ(t_px32(&im, 7, 3), 0xFF000000);
    gfx_restore(&c);
    gfx_fill_rect(&c, 10, 10, 2, 2, &p, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&im, 10, 10), 0xFFFFFFFF); /* the clip came back */
    /* a path clip: a circle */
    gfx_image m = fresh(40, 40, 0xFF000000);
    gfx_canvas cm;
    gfx_canvas_init(&cm, &m, &t_al);
    gfx_path circle;
    gfx_path_init(&circle, &t_al);
    gfx_path_ellipse(&circle, 20, 20, 10, 10);
    gfx_save(&cm);
    gfx_clip_path(&cm, &circle, GFX_NONZERO);
    gfx_fill_rect(&cm, 0, 0, 40, 40, &p, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&m, 20, 20), 0xFFFFFFFF);
    CHECK_EQ(t_px32(&m, 2, 2), 0xFF000000);
    /* nested: intersect with a second circle */
    gfx_path c2;
    gfx_path_init(&c2, &t_al);
    gfx_path_ellipse(&c2, 30, 20, 6, 6);
    gfx_save(&cm);
    gfx_clip_path(&cm, &c2, GFX_NONZERO);
    gfx_paint red = solid(0xFFFF0000);
    gfx_fill_rect(&cm, 0, 0, 40, 40, &red, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&m, 27, 20), 0xFFFF0000);  /* in both */
    CHECK_EQ(t_px32(&m, 35, 20), 0xFF000000);  /* only in the second */
    CHECK_EQ(t_px32(&m, 15, 20), 0xFFFFFFFF);  /* only in the first: untouched by red */
    gfx_restore(&cm);
    gfx_restore(&cm);
    gfx_fill_rect(&cm, 0, 0, 4, 4, &red, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&m, 1, 1), 0xFFFF0000);   /* no mask left */
    gfx_restore(&cm);                          /* one too many: ignored */
    CHECK_EQ(cm.depth, 0);
    for (int i = 0; i < GFX_SAVE_DEPTH + 3; i++) gfx_save(&cm);
    CHECK_EQ(cm.error, GFX_ELIMIT);
    for (int i = 0; i < GFX_SAVE_DEPTH + 3; i++) gfx_restore(&cm);
    gfx_path_free(&circle); gfx_path_free(&c2);
    gfx_canvas_free(&c); gfx_canvas_free(&cm);
    free(im.data); free(m.data);
}

static void test_matrix_blend(void) {
    gfx_image im = fresh(30, 30, 0xFF000000);
    gfx_canvas c;
    gfx_canvas_init(&c, &im, &t_al);
    gfx_paint p = solid(0xFFFFFFFF);
    gfx_set_matrix(&c, gfx_matrix_translate(10, 10));
    gfx_concat(&c, gfx_matrix_scale(2, 3)); /* scale first, then translate */
    gfx_fill_rect(&c, 0, 0, 2, 2, &p, GFX_BLEND_SRC_OVER); /* -> 10..14 x 10..16 */
    CHECK_EQ(t_px32(&im, 13, 15), 0xFFFFFFFF);
    CHECK_EQ(t_px32(&im, 14, 15), 0xFF000000);
    CHECK_EQ(t_px32(&im, 13, 16), 0xFF000000);
    gfx_set_matrix(&c, gfx_matrix_identity());
    gfx_fill_rect(&c, 0, 0, 5, 5, &p, GFX_BLEND_CLEAR);
    CHECK_EQ(t_px32(&im, 2, 2), 0);
    gfx_paint q = solid(0x80FF0000);
    gfx_fill_rect(&c, 0, 0, 5, 5, &q, GFX_BLEND_SRC);
    CHECK_EQ(t_px32(&im, 2, 2) >> 24, 0x80);
    /* plus saturates */
    gfx_fill_rect(&c, 20, 20, 2, 2, &p, GFX_BLEND_PLUS);
    gfx_fill_rect(&c, 20, 20, 2, 2, &p, GFX_BLEND_PLUS);
    CHECK_EQ(t_px32(&im, 20, 20), 0xFFFFFFFF);
    /* clear ignores the mask but keeps the clip */
    gfx_clip_rect(&c, (gfx_irect){ 0, 0, 3, 3 });
    gfx_clear(&c, gfx_color_from_argb(0xFF00FF00));
    CHECK_EQ(t_px32(&im, 1, 1), 0xFF00FF00);
    CHECK_EQ(t_px32(&im, 20, 20), 0xFFFFFFFF);
    gfx_canvas_free(&c);
    free(im.data);
}

static void test_mask_image(void) {
    gfx_image im = fresh(10, 10, 0xFF000000);
    gfx_canvas c;
    gfx_canvas_init(&c, &im, &t_al);
    gfx_image mask = t_image(3, 2, GFX_A8);
    uint8_t mv[6] = { 255, 0, 255, 0, 255, 0 };
    memcpy(mask.data, mv, 6);
    gfx_paint p = solid(0xFFFFFFFF);
    gfx_fill_mask(&c, &mask, 4, 4, &p, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&im, 4, 4), 0xFFFFFFFF);
    CHECK_EQ(t_px32(&im, 5, 4), 0xFF000000);
    CHECK_EQ(t_px32(&im, 5, 5), 0xFFFFFFFF);
    gfx_fill_mask(&c, &mask, -2, 8, &p, GFX_BLEND_SRC_OVER); /* partly outside */
    CHECK_EQ(t_px32(&im, 0, 8), 0xFFFFFFFF);
    /* an image drawn 1:1 with nearest is an exact copy */
    gfx_image src = fresh(4, 4, 0);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) t_set32(&src, x, y, 0xFF000000u | (uint32_t)(x * 60) << 16 | (uint32_t)(y * 60) << 8);
    gfx_image dst = fresh(8, 8, 0xFF000000);
    gfx_canvas cd;
    gfx_canvas_init(&cd, &dst, &t_al);
    gfx_draw_image(&cd, &src, gfx_matrix_translate(2, 3), GFX_NEAREST, 65535, GFX_BLEND_SRC_OVER);
    int bad = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) if (t_px32(&dst, x + 2, y + 3) != t_px32(&src, x, y)) bad++;
    CHECK_EQ(bad, 0);
    CHECK_EQ(t_px32(&dst, 1, 3), 0xFF000000);
    /* bilinear 1:1 at pixel centres is exact too */
    gfx_draw_image(&cd, &src, gfx_matrix_translate(2, 3), GFX_BILINEAR, 65535, GFX_BLEND_SRC);
    bad = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) if (t_px32(&dst, x + 2, y + 3) != t_px32(&src, x, y)) bad++;
    CHECK_EQ(bad, 0);
    /* bilinear 2x: between two texels the light mixes in linear light */
    gfx_image two = fresh(2, 1, 0xFF000000);
    t_set32(&two, 1, 0, 0xFFFFFFFF);
    gfx_image big = fresh(4, 1, 0);
    gfx_canvas cb;
    gfx_canvas_init(&cb, &big, &t_al);
    gfx_draw_image(&cb, &two, gfx_matrix_scale(2, 1), GFX_BILINEAR, 65535, GFX_BLEND_SRC);
    uint32_t p1 = t_px32(&big, 1, 0) & 255, p2 = t_px32(&big, 2, 0) & 255;
    CHECK(p1 > 0 && p1 < p2 && p2 < 255);
    CHECK_EQ(t_px32(&big, 0, 0) & 255, 0);
    CHECK_EQ(t_px32(&big, 3, 0) & 255, 255);
    /* a bad image is refused, nothing drawn */
    gfx_image broken = src;
    broken.stride = 1;
    gfx_draw_image(&cb, &broken, gfx_matrix_identity(), GFX_NEAREST, 65535, GFX_BLEND_SRC);
    CHECK_EQ(cb.error, GFX_EINVAL);
    gfx_canvas_free(&c); gfx_canvas_free(&cd); gfx_canvas_free(&cb);
    free(im.data); free(mask.data); free(src.data); free(dst.data); free(two.data); free(big.data);
}

static void test_gradients(void) {
    gfx_image im = fresh(64, 8, 0);
    gfx_canvas c;
    gfx_canvas_init(&c, &im, &t_al);
    gfx_stop stops[2] = { { 0, 0xFF000000 }, { 1, 0xFFFFFFFF } };
    gfx_paint g = { 0 };
    g.kind = GFX_PAINT_LINEAR;
    g.p0 = (gfx_point){ 0, 0 };
    g.p1 = (gfx_point){ 64, 0 };
    g.stops = stops;
    g.nstops = 2;
    g.matrix = gfx_matrix_identity();
    g.opacity = 65535;
    gfx_fill_rect(&c, 0, 0, 64, 8, &g, GFX_BLEND_SRC);
    int mono = 1;
    for (int x = 1; x < 64; x++) if ((t_px32(&im, x, 4) & 255) < (t_px32(&im, x - 1, 4) & 255)) mono = 0;
    CHECK(mono);
    /* pixel 0's centre is 1/128 of the way along; in linear light that
     * is already sRGB code ~22 */
    CHECK((t_px32(&im, 0, 4) & 255) < 30);
    CHECK((t_px32(&im, 63, 4) & 255) > 250);
    /* halfway in linear light is brighter than code 128 in sRGB */
    CHECK((t_px32(&im, 32, 4) & 255) > 160);
    /* radial: the centre is the first stop, the rim the last */
    gfx_paint r = g;
    r.kind = GFX_PAINT_RADIAL;
    r.p0 = (gfx_point){ 32, 4 };
    r.radius = 30;
    gfx_fill_rect(&c, 0, 0, 64, 8, &r, GFX_BLEND_SRC);
    CHECK((t_px32(&im, 32, 4) & 255) < 50); /* the centre pixel is 0.7 px from the centre */
    CHECK((t_px32(&im, 63, 4) & 255) > 250);
    /* bad stops are refused */
    gfx_stop bad[2] = { { 0.8f, 0xFF000000 }, { 0.2f, 0xFFFFFFFF } };
    r.stops = bad;
    gfx_fill_rect(&c, 0, 0, 4, 4, &r, GFX_BLEND_SRC);
    CHECK_EQ(c.error, GFX_EINVAL);
    gfx_canvas_free(&c);
    free(im.data);
}

static double covered(const gfx_image *im, uint32_t bg) {
    double s = 0;
    for (int y = 0; y < im->height; y++)
        for (int x = 0; x < im->width; x++)
            if (t_px32(im, x, y) != bg) s += gfx_srgb8_to_linear16((uint8_t)(t_px32(im, x, y) & 255)) / 65535.0;
    return s;
}

static void test_strokes(void) {
    gfx_image im = fresh(40, 40, 0xFF000000);
    gfx_canvas c;
    gfx_canvas_init(&c, &im, &t_al);
    gfx_paint w = solid(0xFFFFFFFF);
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_move_to(&p, 5, 10);
    gfx_path_line_to(&p, 25, 10);
    gfx_stroke s = { 2, GFX_CAP_BUTT, GFX_JOIN_MITER, 4 };
    gfx_stroke_path(&c, &p, &s, &w, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&im, 10, 9), 0xFFFFFFFF);
    CHECK_EQ(t_px32(&im, 10, 10), 0xFFFFFFFF);
    CHECK_EQ(t_px32(&im, 10, 11), 0xFF000000);
    CHECK_EQ(t_px32(&im, 4, 9), 0xFF000000);   /* butt: stops at the end */
    CHECK_EQ(t_px32(&im, 25, 9), 0xFF000000);
    CHECK_NEAR(covered(&im, 0xFF000000), 40, 0.01);
    /* square caps reach half the width further */
    gfx_image sq = fresh(40, 40, 0xFF000000);
    gfx_canvas cs;
    gfx_canvas_init(&cs, &sq, &t_al);
    s.cap = GFX_CAP_SQUARE;
    gfx_stroke_path(&cs, &p, &s, &w, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&sq, 4, 9), 0xFFFFFFFF);
    CHECK_NEAR(covered(&sq, 0xFF000000), 44, 0.01);
    /* round caps add a circle's worth */
    gfx_image rc = fresh(40, 40, 0xFF000000);
    gfx_canvas cr;
    gfx_canvas_init(&cr, &rc, &t_al);
    s.cap = GFX_CAP_ROUND;
    gfx_stroke_path(&cr, &p, &s, &w, GFX_BLEND_SRC_OVER);
    CHECK_NEAR(covered(&rc, 0xFF000000), 40 + 3.14159265, 0.05);
    /* a right-angle corner: a miter fills the corner square, a bevel half of it */
    gfx_path_reset(&p);
    gfx_path_move_to(&p, 10, 30);
    gfx_path_line_to(&p, 30, 30);
    gfx_path_line_to(&p, 30, 10);
    gfx_image mj = fresh(40, 40, 0xFF000000), bj = fresh(40, 40, 0xFF000000);
    gfx_canvas cmj, cbj;
    gfx_canvas_init(&cmj, &mj, &t_al);
    gfx_canvas_init(&cbj, &bj, &t_al);
    gfx_stroke sm = { 4, GFX_CAP_BUTT, GFX_JOIN_MITER, 4 }, sb = { 4, GFX_CAP_BUTT, GFX_JOIN_BEVEL, 4 };
    gfx_stroke_path(&cmj, &p, &sm, &w, GFX_BLEND_SRC_OVER);
    gfx_stroke_path(&cbj, &p, &sb, &w, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&mj, 31, 31), 0xFFFFFFFF);
    CHECK_NEAR(covered(&mj, 0xFF000000) - covered(&bj, 0xFF000000), 2, 0.01); /* the miter's extra triangle */
    /* a miter limit below the ratio turns it into a bevel */
    gfx_image ml = fresh(40, 40, 0xFF000000);
    gfx_canvas cml;
    gfx_canvas_init(&cml, &ml, &t_al);
    sm.miter_limit = 1.2f; /* a right angle needs sqrt(2) */
    gfx_stroke_path(&cml, &p, &sm, &w, GFX_BLEND_SRC_OVER);
    CHECK(t_hash(&ml) == t_hash(&bj));
    /* a closed rectangle's stroke leaves the inside alone */
    gfx_image cl = fresh(40, 40, 0xFF000000);
    gfx_canvas ccl;
    gfx_canvas_init(&ccl, &cl, &t_al);
    gfx_path_reset(&p);
    gfx_path_rect(&p, 10, 10, 20, 20);
    gfx_stroke s2 = { 2, GFX_CAP_BUTT, GFX_JOIN_MITER, 4 };
    gfx_stroke_path(&ccl, &p, &s2, &w, GFX_BLEND_SRC_OVER);
    CHECK_EQ(t_px32(&cl, 20, 20), 0xFF000000);
    CHECK_EQ(t_px32(&cl, 9, 9), 0xFFFFFFFF);
    CHECK_NEAR(covered(&cl, 0xFF000000), 22 * 22 - 18 * 18, 0.01);
    /* a circle's stroke: about circumference x width */
    gfx_image ci = fresh(60, 60, 0xFF000000);
    gfx_canvas cci;
    gfx_canvas_init(&cci, &ci, &t_al);
    gfx_path_reset(&p);
    gfx_path_ellipse(&p, 30, 30, 20, 20);
    gfx_stroke s3 = { 4, GFX_CAP_BUTT, GFX_JOIN_ROUND, 4 };
    gfx_stroke_path(&cci, &p, &s3, &w, GFX_BLEND_SRC_OVER);
    CHECK_NEAR(covered(&ci, 0xFF000000) / (2 * 3.14159265 * 20 * 4), 1, 0.005);
    /* a dot: a zero-length line with round caps is a disc */
    gfx_image dot = fresh(20, 20, 0xFF000000);
    gfx_canvas cdot;
    gfx_canvas_init(&cdot, &dot, &t_al);
    gfx_path_reset(&p);
    gfx_path_move_to(&p, 10, 10);
    gfx_path_line_to(&p, 10, 10);
    gfx_stroke s4 = { 6, GFX_CAP_ROUND, GFX_JOIN_ROUND, 4 };
    gfx_stroke_path(&cdot, &p, &s4, &w, GFX_BLEND_SRC_OVER);
    CHECK_NEAR(covered(&dot, 0xFF000000), 3.14159265 * 9, 0.1);
    /* bad stroke values are refused */
    gfx_stroke bad = { NAN, GFX_CAP_BUTT, GFX_JOIN_MITER, 4 };
    gfx_stroke_path(&cdot, &p, &bad, &w, GFX_BLEND_SRC_OVER);
    CHECK_EQ(cdot.error, GFX_EINVAL);
    gfx_path_free(&p);
    gfx_canvas_free(&c); gfx_canvas_free(&cs); gfx_canvas_free(&cr); gfx_canvas_free(&cmj);
    gfx_canvas_free(&cbj); gfx_canvas_free(&cml); gfx_canvas_free(&ccl); gfx_canvas_free(&cci); gfx_canvas_free(&cdot);
    free(im.data); free(sq.data); free(rc.data); free(mj.data); free(bj.data); free(ml.data); free(cl.data); free(ci.data); free(dot.data);
}

static void test_rgba16_target(void) {
    /* drawing into RGBA16 then converting equals drawing into ARGB8888
     * (within one code: one rounding instead of per-draw rounding) */
    gfx_image a = fresh(32, 32, 0xFF202020);
    gfx_image l = t_image(32, 32, GFX_RGBA16);
    gfx_convert(&l, &a, 0);
    gfx_canvas ca, cl;
    gfx_canvas_init(&ca, &a, &t_al);
    gfx_canvas_init(&cl, &l, &t_al);
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_round_rect(&p, 3.5f, 4.25f, 20, 18, 6, 0.6f);
    gfx_paint q = solid(0xC04080FF);
    gfx_fill_path(&ca, &p, GFX_NONZERO, &q, GFX_BLEND_SRC_OVER);
    gfx_fill_path(&cl, &p, GFX_NONZERO, &q, GFX_BLEND_SRC_OVER);
    gfx_image back = fresh(32, 32, 0);
    gfx_convert(&back, &l, 0);
    int bad = 0;
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            uint32_t u = t_px32(&a, x, y), v = t_px32(&back, x, y);
            for (int k = 0; k < 32; k += 8) if (abs((int)((u >> k) & 255) - (int)((v >> k) & 255)) > 1) bad++;
        }
    CHECK_EQ(bad, 0);
    gfx_path_free(&p);
    gfx_canvas_free(&ca); gfx_canvas_free(&cl);
    free(a.data); free(l.data); free(back.data);
}

/* ---- golden scenes ---- */

static void scene_shapes(gfx_canvas *c) {
    gfx_clear(c, gfx_color_from_argb(0xFF000000));
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_paint steel = solid(0xFFA8B9CC), blue = solid(0xFF00599C), white = solid(0xE0F2F4F7);
    for (int i = 0; i < 5; i++) {
        gfx_path_reset(&p);
        gfx_path_round_rect(&p, 8.0f + i * 30.0f, 8, 24, 24, 3.0f + i * 2.5f, i / 4.0f);
        gfx_fill_path(c, &p, GFX_NONZERO, i & 1 ? &blue : &steel, GFX_BLEND_SRC_OVER);
    }
    gfx_path_reset(&p);
    gfx_path_ellipse(&p, 40, 70, 24, 18);
    gfx_fill_path(c, &p, GFX_NONZERO, &blue, GFX_BLEND_SRC_OVER);
    gfx_path_reset(&p);
    for (int k = 0; k < 5; k++) {
        double a = -1.5707963 + k * 4 * 3.14159265358979 / 5;
        float x = (float)(110 + 26 * cos(a)), y = (float)(68 + 26 * sin(a));
        if (k == 0) gfx_path_move_to(&p, x, y); else gfx_path_line_to(&p, x, y);
    }
    gfx_path_close(&p);
    gfx_fill_path(c, &p, GFX_EVENODD, &white, GFX_BLEND_SRC_OVER);
    gfx_path_free(&p);
}

static void scene_strokes(gfx_canvas *c) {
    gfx_clear(c, gfx_color_from_argb(0xFF0B0D10));
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_paint steel = solid(0xFFA8B9CC);
    enum gfx_join joins[3] = { GFX_JOIN_MITER, GFX_JOIN_BEVEL, GFX_JOIN_ROUND };
    enum gfx_cap caps[3] = { GFX_CAP_BUTT, GFX_CAP_SQUARE, GFX_CAP_ROUND };
    for (int i = 0; i < 3; i++) {
        gfx_path_reset(&p);
        gfx_path_move_to(&p, 12.0f + i * 50.0f, 40);
        gfx_path_line_to(&p, 30.0f + i * 50.0f, 12);
        gfx_path_line_to(&p, 48.0f + i * 50.0f, 40);
        gfx_stroke s = { 6, caps[i], joins[i], 4 };
        gfx_stroke_path(c, &p, &s, &steel, GFX_BLEND_SRC_OVER);
    }
    gfx_path_reset(&p);
    gfx_path_move_to(&p, 10, 80);
    gfx_path_cubic_to(&p, 50, 40, 90, 120, 150, 70);
    gfx_stroke s = { 3, GFX_CAP_ROUND, GFX_JOIN_ROUND, 4 };
    gfx_paint blue = solid(0xFF418AD1);
    gfx_stroke_path(c, &p, &s, &blue, GFX_BLEND_SRC_OVER);
    gfx_path_free(&p);
}

static void scene_paints(gfx_canvas *c) {
    gfx_clear(c, gfx_color_from_argb(0xFF000000));
    gfx_stop st[3] = { { 0, 0xFF00599C }, { 0.5f, 0xFFA8B9CC }, { 1, 0xFF000000 } };
    gfx_paint g = { 0 };
    g.kind = GFX_PAINT_LINEAR; g.p0 = (gfx_point){ 0, 0 }; g.p1 = (gfx_point){ 160, 0 };
    g.stops = st; g.nstops = 3; g.matrix = gfx_matrix_identity(); g.opacity = 65535;
    gfx_fill_rect(c, 0, 0, 160, 40, &g, GFX_BLEND_SRC_OVER);
    gfx_paint r = g;
    r.kind = GFX_PAINT_RADIAL; r.p0 = (gfx_point){ 40, 70 }; r.radius = 28;
    gfx_path p;
    gfx_path_init(&p, &t_al);
    gfx_path_ellipse(&p, 40, 70, 28, 28);
    gfx_fill_path(c, &p, GFX_NONZERO, &r, GFX_BLEND_SRC_OVER);
    gfx_path_free(&p);
    /* a small checker image, scaled and rotated, bilinear */
    gfx_image chk = t_image(8, 8, GFX_ARGB8888);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) t_set32(&chk, x, y, ((x ^ y) & 1) ? 0xFFF2F4F7 : 0x8000599C);
    gfx_matrix m = gfx_matrix_mul(gfx_matrix_mul(gfx_matrix_translate(-4, -4), gfx_matrix_rotate(0.4f)),
                                  gfx_matrix_mul(gfx_matrix_scale(4, 4), gfx_matrix_translate(115, 70)));
    gfx_draw_image(c, &chk, m, GFX_BILINEAR, 65535, GFX_BLEND_SRC_OVER);
    free(chk.data);
}

typedef struct { const char *name; void (*draw)(gfx_canvas *); uint64_t want; } scene;
static scene scenes[] = {
    /* Frozen 2026-12-01 after looking at each scene (GFX_WRITE_PPM). A change
     * here must come with a look at the new picture and a reason. */
    { "shapes", scene_shapes, 0x6c110f6a3c10c891ull },
    { "strokes", scene_strokes, 0x15b3c06bdaf32521ull },
    { "paints", scene_paints, 0x2ca4df3cf2415801ull },
};

static void test_goldens(void) {
    const char *dir = getenv("GFX_WRITE_PPM");
    int print = getenv("GFX_GOLDEN_PRINT") != NULL;
    for (unsigned i = 0; i < sizeof scenes / sizeof scenes[0]; i++) {
        gfx_image im = fresh(160, 100, 0);
        gfx_canvas c;
        gfx_canvas_init(&c, &im, &t_al);
        scenes[i].draw(&c);
        CHECK_EQ(c.error, GFX_OK);
        uint64_t h = t_hash(&im);
        /* deterministic: drawn again, the same bits */
        gfx_image im2 = fresh(160, 100, 0);
        gfx_canvas c2;
        gfx_canvas_init(&c2, &im2, &t_al);
        scenes[i].draw(&c2);
        CHECK(t_hash(&im2) == h);
        if (print) printf("golden %s 0x%016llx\n", scenes[i].name, (unsigned long long)h);
        if (dir) {
            char path[512];
            snprintf(path, sizeof path, "%s/%s.ppm", dir, scenes[i].name);
            t_write_ppm(&im, path);
        }
        if (h != scenes[i].want) {
            check_count++; check_failures++;
            fprintf(stderr, "golden %s: hash 0x%016llx, want 0x%016llx\n", scenes[i].name,
                    (unsigned long long)h, (unsigned long long)scenes[i].want);
        }
        gfx_canvas_free(&c); gfx_canvas_free(&c2);
        free(im.data); free(im2.data);
    }
}

int main(void) {
    test_init();
    test_fill_basic();
    test_clip_save();
    test_matrix_blend();
    test_mask_image();
    test_gradients();
    test_strokes();
    test_rgba16_target();
    test_goldens();
    CHECK_DONE("test_gfx_canvas");
}
