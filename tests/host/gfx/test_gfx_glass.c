/* c2o-gfx: Twinlight's glass material (G10 host part). The contrast floor
 * against adversarial backdrops, hysteresis, reach and alignment (damage-
 * only redraws equal full redraws), the blur, levels and strength, the
 * lens and the rim, the cache, foreground masks, goldens and a fuzz.
 * Our own code. */
#include "gfx_test.h"
#include "gfx_internal.h"
#include "gfx_glass.h"

enum { SW = 640, SH = 400 };

typedef void (*fillfn)(int x, int y, uint16_t *px, int k);

static void put16(gfx_image *im, int x, int y, uint16_t r, uint16_t g, uint16_t b) {
    uint16_t *p = (uint16_t *)(im->data + (size_t)y * (size_t)im->stride + (size_t)x * 8);
    p[0] = r; p[1] = g; p[2] = b; p[3] = 65535;
}
static gfx_color16 get16(const gfx_image *im, int x, int y) {
    const uint16_t *p = t_px16(im, x, y);
    return (gfx_color16){ p[0], p[1], p[2], p[3] };
}

/* A whole-screen backdrop drawn by fn, and the part brect cut out of it. */
static void fill_screen(gfx_image *scr, fillfn fn, int k) {
    for (int y = 0; y < SH; y++)
        for (int x = 0; x < SW; x++) {
            uint16_t px[3];
            fn(x, y, px, k);
            put16(scr, x, y, px[0], px[1], px[2]);
        }
}
static gfx_image cut(const gfx_image *scr, gfx_irect r) {
    gfx_image b = t_image(r.w, r.h, GFX_RGBA16);
    for (int y = 0; y < r.h; y++)
        memcpy(b.data + (size_t)y * (size_t)b.stride, scr->data + (size_t)(y + r.y) * (size_t)scr->stride + (size_t)r.x * 8,
               (size_t)r.w * 8);
    return b;
}

static void bg_black(int x, int y, uint16_t *p, int k) { (void)x; (void)y; (void)k; p[0] = p[1] = p[2] = 0; }
static void bg_white(int x, int y, uint16_t *p, int k) { (void)x; (void)y; (void)k; p[0] = p[1] = p[2] = 65535; }
static void bg_checker(int x, int y, uint16_t *p, int k) { uint16_t v = ((x / k + y / k) & 1) ? 65535 : 0; p[0] = p[1] = p[2] = v; }
static void bg_hgrad(int x, int y, uint16_t *p, int k) { (void)y; (void)k; uint16_t v = (uint16_t)(x * 65535 / (SW - 1)); p[0] = p[1] = p[2] = v; }
static void bg_vgrad(int x, int y, uint16_t *p, int k) { (void)x; (void)k; uint16_t v = (uint16_t)(y * 65535 / (SH - 1)); p[0] = p[1] = p[2] = v; }
static void bg_hot(int x, int y, uint16_t *p, int k) {
    uint16_t base = k ? 65535 : 0, hot = k ? 0 : 65535;
    uint16_t v = (x == 160 && y == 100) ? hot : base;
    p[0] = p[1] = p[2] = v;
}
static void bg_noise(int x, int y, uint16_t *p, int k) {
    uint32_t h = gfx_dither_hash(x, y, (uint32_t)k);
    p[0] = (uint16_t)h; p[1] = (uint16_t)(h >> 8); p[2] = (uint16_t)(h >> 16);
}
static void bg_split(int x, int y, uint16_t *p, int k) { (void)y; (void)k; uint16_t v = x < 160 ? 0 : 65535; p[0] = p[1] = p[2] = v; }
static void bg_colour(int x, int y, uint16_t *p, int k) { (void)k; p[0] = (uint16_t)(x * 200); p[1] = (uint16_t)(y * 300); p[2] = (uint16_t)((x + y) * 120); }

static gfx_glass region(int x, int y, int w, int h, enum gfx_glass_variant v, enum gfx_glass_level lv, enum gfx_glass_fg pref) {
    gfx_glass g;
    memset(&g, 0, sizeof g);
    g.rect = (gfx_irect){ x, y, w, h };
    g.radius = 14; g.smoothing = 0.6f;
    g.variant = v; g.level = lv; g.strength = 0; g.scale = 1;
    g.tokens = GFX_TOKEN_TEXT | GFX_TOKEN_TEXT2 | GFX_TOKEN_ACCENT;
    g.prefer = pref;
    return g;
}

/* Render g over a screen-sized backdrop; dst is the frame. */
static int render(const gfx_glass *g, const gfx_image *scr, gfx_image *dst, gfx_glass_state *st, uint32_t t,
                  gfx_glass_cache *cache, const gfx_irect *changed, gfx_glass_out *out) {
    gfx_irect br = gfx_glass_backdrop_rect(g, SW, SH);
    gfx_image b = cut(scr, br);
    int e = gfx_glass_render(g, &b, br, SW, SH, dst, changed, cache, st, t, &t_al, out);
    free(b.data);
    return e;
}

/* The lowest contrast of any used token against the glass, over the
 * region's inside (corners and the rim band left out). */
static double worst_contrast(const gfx_glass *g, const gfx_image *dst, const gfx_glass_out *o) {
    double worst = 1e9;
    int band = 3, corner = (int)(g->radius * 2.3f) + 1;
    for (int y = g->rect.y + band; y < g->rect.y + g->rect.h - band; y++)
        for (int x = g->rect.x + band; x < g->rect.x + g->rect.w - band; x++) {
            int cx = x < g->rect.x + corner || x >= g->rect.x + g->rect.w - corner;
            int cy = y < g->rect.y + corner || y >= g->rect.y + g->rect.h - corner;
            if (cx && cy) continue;
            gfx_color16 c = get16(dst, x, y);
            for (int k = 0; k < GFX_TOKEN_COUNT; k++) {
                if (!(g->tokens & (1u << k))) continue;
                double r = gfx_contrast(o->token[k], c);
                double need = (k == 0 && g->variant == GFX_GLASS_THIN) ? 7.0 : 4.5;
                if (r / need < worst) worst = r / need;
            }
        }
    return worst; /* >= 1 means every token passes */
}

static void test_contrast_maths(void) {
    gfx_color16 w = { 65535, 65535, 65535, 65535 }, k = { 0, 0, 0, 65535 };
    CHECK_NEAR(gfx_contrast(w, k), 21.0, 1e-9);
    CHECK_NEAR(gfx_contrast(k, w), 21.0, 1e-9);
    CHECK_NEAR(gfx_contrast(w, w), 1.0, 1e-9);
    gfx_color16 steel = gfx_color_from_argb(0xFFA8B9CC);
    CHECK_NEAR(gfx_contrast(steel, k), 10.48, 0.01); /* the plan's value */
}

static void test_reach_rect(void) {
    gfx_glass g = region(50, 40, 120, 60, GFX_GLASS_STANDARD, GFX_GLASS_LENSED, GFX_FG_LIGHT);
    int32_t r = gfx_glass_reach(&g);
    CHECK(r > 0 && r < 400);
    gfx_glass t = g; t.variant = GFX_GLASS_THIN;
    CHECK(gfx_glass_reach(&t) < r); /* fewer blur levels, no lens */
    gfx_glass sol = g; sol.level = GFX_GLASS_SOLID;
    CHECK(gfx_glass_reach(&sol) < 8); /* a solid tint needs nothing behind it */
    gfx_glass mid = g; mid.rect.x = 500; mid.rect.y = 400; /* far from the screen's edges */
    gfx_irect b = gfx_glass_backdrop_rect(&mid, 1000, 1000);
    CHECK(b.x <= mid.rect.x - r && b.y <= mid.rect.y - r);
    CHECK(b.x + b.w >= mid.rect.x + mid.rect.w + r && b.y + b.h >= mid.rect.y + mid.rect.h + r);
    CHECK(b.x % 32 == 0 && b.y % 32 == 0);
    b = gfx_glass_backdrop_rect(&g, SW, SH); /* clipped to the screen */
    CHECK(b.x >= 0 && b.y >= 0 && b.x + b.w <= SW && b.y + b.h <= SH);
}

static void test_errors(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_black, 0);
    gfx_glass g = region(40, 40, 100, 60, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_glass_out o;
    gfx_irect br = gfx_glass_backdrop_rect(&g, SW, SH);
    gfx_image b = cut(&scr, br);
    /* a backdrop that doesn't cover the reach, or isn't aligned */
    gfx_irect small = { br.x + 16, br.y, br.w - 16, br.h };
    CHECK_EQ(gfx_glass_render(&g, &b, small, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    gfx_irect odd = { br.x + 1, br.y, br.w, br.h };
    CHECK_EQ(gfx_glass_render(&g, &b, odd, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    /* wrong formats, bad numbers */
    gfx_image d8 = t_image(SW, SH, GFX_ARGB8888);
    CHECK_EQ(gfx_glass_render(&g, &b, br, SW, SH, &d8, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    gfx_glass bad = g; bad.radius = NAN;
    CHECK_EQ(gfx_glass_render(&bad, &b, br, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    bad = g; bad.rect.x = SW - 10; /* outside the screen */
    CHECK_EQ(gfx_glass_render(&bad, &b, br, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    bad = g; bad.variant = (enum gfx_glass_variant)7;
    CHECK_EQ(gfx_glass_render(&bad, &b, br, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    /* an allocator that refuses: an error, nothing drawn, nothing leaked */
    memset(dst.data, 0x11, (size_t)dst.stride * SH);
    uint64_t before = t_hash(&dst);
    for (int budget = 0; budget < 4; budget++) {
        t_budget = budget;
        int e = gfx_glass_render(&g, &b, br, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al_budget, &o);
        if (e != GFX_OK) { CHECK_EQ(e, GFX_ENOMEM); CHECK(t_hash(&dst) == before); }
    }
    CHECK_EQ(gfx_glass_render(&g, &b, br, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_OK);
    free(b.data); free(scr.data); free(dst.data); free(d8.data);
}

/* The heart of it: every token passes everywhere, whatever is behind. */
static void test_contrast_floor(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    struct { fillfn fn; int k; const char *name; } bgs[] = {
        { bg_black, 0, "black" }, { bg_white, 0, "white" }, { bg_checker, 1, "checker1" }, { bg_checker, 4, "checker4" },
        { bg_checker, 16, "checker16" }, { bg_checker, 64, "checker64" }, { bg_hgrad, 0, "hgrad" }, { bg_vgrad, 0, "vgrad" },
        { bg_hot, 0, "hot-on-black" }, { bg_hot, 1, "dark-on-white" }, { bg_noise, 3, "noise" }, { bg_split, 0, "split" },
        { bg_colour, 0, "colour" },
    };
    enum gfx_glass_variant vars[3] = { GFX_GLASS_THIN, GFX_GLASS_STANDARD, GFX_GLASS_LENS };
    enum gfx_glass_level lvs[3] = { GFX_GLASS_SOLID, GFX_GLASS_FROSTED, GFX_GLASS_LENSED };
    int failures = 0, cases = 0;
    for (unsigned b = 0; b < sizeof bgs / sizeof bgs[0]; b++) {
        fill_screen(&scr, bgs[b].fn, bgs[b].k);
        for (int v = 0; v < 3; v++)
            for (int l = 0; l < 3; l++)
                for (int pref = 0; pref < 2; pref++) {
                    gfx_glass g = region(70, 50, 180, 100, vars[v], lvs[l], (enum gfx_glass_fg)pref);
                    gfx_glass_out o;
                    gfx_glass_state st = { 0 };
                    if (render(&g, &scr, &dst, &st, 0, NULL, NULL, &o) != GFX_OK) { failures++; continue; }
                    double w = worst_contrast(&g, &dst, &o);
                    cases++;
                    if (w < 1.0) {
                        failures++;
                        fprintf(stderr, "floor: %s variant %d level %d prefer %d: worst %.3f of the ratio\n",
                                bgs[b].name, v, l, pref, w);
                    }
                }
    }
    CHECK_EQ(cases, 13 * 3 * 3 * 2);
    CHECK_EQ(failures, 0);
    /* every strength, every token set */
    fill_screen(&scr, bg_checker, 8);
    for (int s = 0; s <= 10; s++)
        for (uint32_t tk = 1; tk < 8; tk++) {
            gfx_glass g = region(30, 30, 200, 120, GFX_GLASS_LENS, GFX_GLASS_LENSED, GFX_FG_LIGHT);
            g.strength = s / 10.0f;
            g.tokens = tk;
            gfx_glass_out o;
            render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o);
            if (worst_contrast(&g, &dst, &o) < 1.0) failures++;
        }
    CHECK_EQ(failures, 0);
    free(scr.data); free(dst.data);
}

/* Foreground flips wait out the hysteresis; the floor holds every frame. */
static void test_hysteresis(void) {
    gfx_image black = t_image(SW, SH, GFX_RGBA16), white = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&black, bg_black, 0);
    fill_screen(&white, bg_white, 0);
    gfx_glass g = region(60, 40, 160, 90, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_glass_state st = { 0 };
    gfx_glass_out o;
    int flips = 0, bad = 0;
    enum gfx_glass_fg last = GFX_FG_LIGHT;
    uint32_t last_flip = 0;
    /* flicker every frame for 2 s: at most one flip per 250 ms */
    for (uint32_t t = 0; t < 2000; t += 16) {
        render(&g, ((t / 16) & 1) ? &white : &black, &dst, &st, t, NULL, NULL, &o);
        if (worst_contrast(&g, &dst, &o) < 1.0) bad++;
        if (o.fg != last) {
            if (flips && t - last_flip < GFX_GLASS_HYSTERESIS_MS) bad++;
            flips++;
            last_flip = t;
            last = o.fg;
        }
    }
    CHECK_EQ(bad, 0);
    CHECK(flips <= (int)(2000 / GFX_GLASS_HYSTERESIS_MS + 1));
    /* a steady white backdrop: the dark foreground wins after the wait */
    gfx_glass_state s2 = { 0 };
    render(&g, &black, &dst, &s2, 0, NULL, NULL, &o);
    CHECK_EQ(o.fg, GFX_FG_LIGHT);
    render(&g, &white, &dst, &s2, 100, NULL, NULL, &o);
    CHECK_EQ(o.fg, GFX_FG_LIGHT); /* still waiting (and a heavy tint keeps the floor) */
    CHECK(worst_contrast(&g, &dst, &o) >= 1.0);
    render(&g, &white, &dst, &s2, 100 + GFX_GLASS_HYSTERESIS_MS, NULL, NULL, &o);
    CHECK_EQ(o.fg, GFX_FG_DARK);
    CHECK(o.tint_max < 60000); /* and now it needs much less tint */
    free(black.data); free(white.data); free(dst.data);
}

/* Reach: a change outside it changes nothing; a bigger backdrop changes
 * nothing; a change inside it can. */
static void test_reach_alignment(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), d1 = t_image(SW, SH, GFX_RGBA16), d2 = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_colour, 0);
    enum gfx_glass_variant vars[3] = { GFX_GLASS_THIN, GFX_GLASS_STANDARD, GFX_GLASS_LENS };
    int bad = 0;
    for (int v = 0; v < 3; v++) {
        gfx_glass g = region(290, 180, 60, 40, vars[v], GFX_GLASS_LENSED, GFX_FG_LIGHT);
        int32_t r = gfx_glass_reach(&g);
        CHECK(g.rect.x - r - 1 >= 0 && g.rect.y - r - 1 >= 0 && g.rect.x + g.rect.w + r < SW && g.rect.y + g.rect.h + r < SH);
        gfx_glass_out o;
        render(&g, &scr, &d1, NULL, 0, NULL, NULL, &o);
        uint64_t h1 = t_hash(&d1);
        /* a bigger aligned backdrop (the whole screen) */
        gfx_image whole = cut(&scr, (gfx_irect){ 0, 0, SW, SH });
        memset(d2.data, 0, (size_t)d2.stride * SH);
        CHECK_EQ(gfx_glass_render(&g, &whole, (gfx_irect){ 0, 0, SW, SH }, SW, SH, &d2, NULL, NULL, NULL, 0, &t_al, &o), GFX_OK);
        memset(d1.data, 0, (size_t)d1.stride * SH);
        render(&g, &scr, &d1, NULL, 0, NULL, NULL, &o);
        if (t_hash(&d1) != t_hash(&d2)) bad++;
        free(whole.data);
        /* poke pixels just outside the reach: nothing changes */
        gfx_image poked = t_image(SW, SH, GFX_RGBA16);
        memcpy(poked.data, scr.data, (size_t)scr.stride * SH);
        int px[4][2] = { { g.rect.x - r - 1, g.rect.y + 5 }, { g.rect.x + g.rect.w + r, g.rect.y + 9 },
                         { g.rect.x + 7, g.rect.y - r - 1 }, { g.rect.x + 3, g.rect.y + g.rect.h + r } };
        for (int i = 0; i < 4; i++)
            if (px[i][0] >= 0 && px[i][0] < SW && px[i][1] >= 0 && px[i][1] < SH) put16(&poked, px[i][0], px[i][1], 65535, 0, 65535);
        memset(d1.data, 0, (size_t)d1.stride * SH);
        render(&g, &poked, &d1, NULL, 0, NULL, NULL, &o);
        memset(d2.data, 0, (size_t)d2.stride * SH);
        render(&g, &scr, &d2, NULL, 0, NULL, NULL, &o);
        if (t_hash(&d1) != t_hash(&d2)) bad++;
        /* poke well inside: it does change */
        put16(&poked, g.rect.x + 20, g.rect.y + 20, 65535, 0, 0);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) put16(&poked, g.rect.x + 16 + x, g.rect.y + 16 + y, 65535, 0, 0);
        memset(d1.data, 0, (size_t)d1.stride * SH);
        render(&g, &poked, &d1, NULL, 0, NULL, NULL, &o);
        if (t_hash(&d1) == t_hash(&d2)) bad++;
        (void)h1;
        free(poked.data);
    }
    CHECK_EQ(bad, 0);
    free(scr.data); free(d1.data); free(d2.data);
}

static void test_levels_strength(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16), d2 = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_colour, 0);
    /* solid: the inside is one flat colour */
    gfx_glass g = region(40, 30, 200, 120, GFX_GLASS_STANDARD, GFX_GLASS_SOLID, GFX_FG_LIGHT);
    gfx_glass_out o;
    render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o);
    gfx_color16 c0 = get16(&dst, 140, 90);
    int flat = 1;
    for (int y = 50; y < 130; y++)
        for (int x = 60; x < 220; x++) {
            gfx_color16 c = get16(&dst, x, y);
            if (c.r != c0.r || c.g != c0.g || c.b != c0.b) flat = 0;
        }
    CHECK(flat);
    CHECK_EQ(o.tint_min, 65535);
    /* strength 1 is solid too */
    gfx_glass s1 = g; s1.level = GFX_GLASS_LENSED; s1.strength = 1;
    render(&s1, &scr, &d2, NULL, 0, NULL, NULL, &o);
    CHECK_EQ(o.tint_min, 65535);
    /* frosted varies with what is behind */
    gfx_glass f = g; f.level = GFX_GLASS_FROSTED;
    render(&f, &scr, &dst, NULL, 0, NULL, NULL, &o);
    gfx_color16 a = get16(&dst, 60, 60), b = get16(&dst, 220, 130);
    CHECK(a.r != b.r || a.g != b.g || a.b != b.b);
    CHECK(o.tint_min < 65535);
    /* more strength, more tint */
    uint16_t prev = 0;
    for (int s = 0; s <= 4; s++) {
        f.strength = s / 4.0f;
        render(&f, &scr, &dst, NULL, 0, NULL, NULL, &o);
        CHECK(o.tint_min >= prev);
        prev = o.tint_min;
    }
    free(scr.data); free(dst.data); free(d2.data);
}

static void test_blur_lens_rim(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), fr = t_image(SW, SH, GFX_RGBA16), ln = t_image(SW, SH, GFX_RGBA16);
    /* flat backdrop: the blur keeps it flat, the lens bends nothing visible */
    for (int y = 0; y < SH; y++) for (int x = 0; x < SW; x++) put16(&scr, x, y, 20000, 30000, 40000);
    gfx_glass f = region(60, 40, 160, 100, GFX_GLASS_LENS, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_glass l = f; l.level = GFX_GLASS_LENSED;
    gfx_glass_out o;
    render(&f, &scr, &fr, NULL, 0, NULL, NULL, &o);
    render(&l, &scr, &ln, NULL, 0, NULL, NULL, &o);
    int diff = 0;
    for (int y = 45; y < 135; y++)
        for (int x = 65; x < 215; x++) {
            gfx_color16 a = get16(&fr, x, y), b = get16(&ln, x, y);
            if (abs(a.r - b.r) > 2 || abs(a.g - b.g) > 2 || abs(a.b - b.b) > 2) diff++;
        }
    CHECK_EQ(diff, 0);
    /* rim: the top edge (facing the light) is brighter than the bottom edge */
    gfx_color16 top = get16(&fr, 140, 40), bot = get16(&fr, 140, 139);
    CHECK(top.g > bot.g);
    /* coarse squares (fine ones blur away): the lens moves the edge band,
     * leaves the middle alone */
    fill_screen(&scr, bg_checker, 24);
    render(&f, &scr, &fr, NULL, 0, NULL, NULL, &o);
    render(&l, &scr, &ln, NULL, 0, NULL, NULL, &o);
    int edge = 0, middle = 0;
    for (int x = 90; x < 190; x++) {
        gfx_color16 a = get16(&fr, x, 43), b = get16(&ln, x, 43);
        if (a.r != b.r) edge++;
        a = get16(&fr, x, 90); b = get16(&ln, x, 90);
        if (a.r != b.r) middle++;
    }
    CHECK(edge > 10);
    CHECK_EQ(middle, 0);
    /* the blur smooths: a 1-px checker under frosted glass is nearly flat */
    gfx_glass s = region(60, 40, 160, 100, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    fill_screen(&scr, bg_checker, 1);
    render(&s, &scr, &fr, NULL, 0, NULL, NULL, &o);
    int lo = 65535, hi = 0;
    for (int x = 100; x < 180; x++) { gfx_color16 c = get16(&fr, x, 90); if (c.g < lo) lo = c.g; if (c.g > hi) hi = c.g; }
    CHECK(hi - lo < 300);
    /* outside the region's shape nothing changes */
    memset(fr.data, 0x22, (size_t)fr.stride * SH);
    render(&s, &scr, &fr, NULL, 0, NULL, NULL, &o);
    CHECK(*(const uint32_t *)t_px16(&fr, 60, 40) == 0x22222222u);   /* the corner's outside */
    CHECK(*(const uint32_t *)t_px16(&fr, 59, 90) == 0x22222222u);   /* left of the region */
    CHECK(*(const uint32_t *)t_px16(&fr, 140, 140) == 0x22222222u); /* below it */
    free(scr.data); free(fr.data); free(ln.data);
}

static void test_cache(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), d1 = t_image(SW, SH, GFX_RGBA16), d2 = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_colour, 0);
    gfx_glass g = region(20, 20, 60, 30, GFX_GLASS_THIN, GFX_GLASS_LENSED, GFX_FG_LIGHT);
    gfx_glass_cache cache;
    memset(&cache, 0, sizeof cache);
    gfx_glass_out o;
    render(&g, &scr, &d1, NULL, 0, &cache, NULL, &o);
    CHECK_EQ(o.cached, 0);
    gfx_irect none = { 0, 0, 0, 0 };
    render(&g, &scr, &d2, NULL, 0, &cache, &none, &o);
    CHECK_EQ(o.cached, 1);
    CHECK(t_hash(&d1) == t_hash(&d2));
    /* a change far away keeps the cache; one within reach drops it */
    gfx_irect far = { SW - 4, SH - 4, 4, 4 };
    CHECK(far.x > g.rect.x + g.rect.w + gfx_glass_reach(&g));
    render(&g, &scr, &d2, NULL, 0, &cache, &far, &o);
    CHECK_EQ(o.cached, 1);
    for (int y = 25; y < 35; y++) for (int x = 30; x < 40; x++) put16(&scr, x, y, 65535, 65535, 0);
    gfx_irect near = { 30, 25, 10, 10 };
    /* fresh frames: edge pixels with partial coverage blend again each time */
    memset(d1.data, 0, (size_t)d1.stride * SH);
    memset(d2.data, 0, (size_t)d2.stride * SH);
    render(&g, &scr, &d2, NULL, 0, &cache, &near, &o);
    CHECK_EQ(o.cached, 0);
    render(&g, &scr, &d1, NULL, 0, NULL, NULL, &o); /* fresh, no cache */
    CHECK(t_hash(&d1) == t_hash(&d2));
    /* another region: the cache doesn't match, it is rebuilt */
    gfx_glass g2 = g; g2.rect.x += 16;
    render(&g2, &scr, &d2, NULL, 0, &cache, &none, &o);
    CHECK_EQ(o.cached, 0);
    gfx_glass_cache_free(&cache);
    CHECK(cache.base == NULL && !cache.valid);
    free(scr.data); free(d1.data); free(d2.data);
}

static void test_foreground(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_white, 0);
    gfx_glass g = region(40, 30, 200, 120, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_DARK);
    gfx_glass_out o;
    render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o);
    CHECK_EQ(o.fg, GFX_FG_DARK);
    gfx_image m = t_image(4, 2, GFX_A8);
    uint8_t mv[8] = { 255, 0, 128, 255, 0, 0, 255, 0 };
    memcpy(m.data, mv, 8);
    gfx_color16 under = get16(&dst, 101, 60);
    CHECK_EQ(gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_TEXT, &m, 100, 60), GFX_OK);
    gfx_color16 c = get16(&dst, 100, 60);
    CHECK(c.r == o.token[0].r && c.g == o.token[0].g && c.b == o.token[0].b);
    c = get16(&dst, 101, 60);
    CHECK(c.r == under.r && c.g == under.g);       /* zero coverage: untouched */
    c = get16(&dst, 102, 60);
    CHECK(c.r > o.token[0].r && c.r < under.r);    /* half coverage: in between */
    CHECK_EQ(gfx_glass_draw_fg(&dst, &o, 3, &m, 100, 60), GFX_EINVAL); /* one token at a time */
    CHECK_EQ(gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_TEXT, &m, -2, SH - 1), GFX_OK); /* clipped */
    free(scr.data); free(dst.data); free(m.data);
}

/* ---- goldens ---- */
static void scene(const char *name, enum gfx_glass_fg pref, fillfn fn, int k, uint64_t want) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, fn, k);
    memcpy(dst.data, scr.data, (size_t)scr.stride * SH);
    gfx_glass bar = region(0, 0, SW, 24, GFX_GLASS_THIN, GFX_GLASS_FROSTED, pref);
    bar.radius = 0;
    gfx_glass side = region(10, 34, 90, 150, GFX_GLASS_STANDARD, GFX_GLASS_LENSED, pref);
    gfx_glass btn = region(180, 120, 72, 40, GFX_GLASS_LENS, GFX_GLASS_LENSED, pref);
    btn.radius = 10;
    gfx_glass_out o;
    gfx_image mask = t_image(30, 6, GFX_A8);
    memset(mask.data, 255, 30 * 6);
    CHECK_EQ(render(&bar, &scr, &dst, NULL, 0, NULL, NULL, &o), GFX_OK);
    gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_TEXT, &mask, 12, 9);
    CHECK_EQ(render(&side, &scr, &dst, NULL, 0, NULL, NULL, &o), GFX_OK);
    gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_TEXT2, &mask, 30, 60);
    CHECK_EQ(render(&btn, &scr, &dst, NULL, 0, NULL, NULL, &o), GFX_OK);
    gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_ACCENT, &mask, 201, 137);
    uint64_t h = t_hash(&dst);
    const char *dir = getenv("GFX_WRITE_PPM");
    if (dir) { char p[512]; snprintf(p, sizeof p, "%s/glass-%s.ppm", dir, name); t_write_ppm(&dst, p); }
    if (getenv("GFX_GOLDEN_PRINT")) printf("golden glass-%s 0x%016llx\n", name, (unsigned long long)h);
    if (h != want) {
        check_count++; check_failures++;
        fprintf(stderr, "golden glass-%s: hash 0x%016llx, want 0x%016llx\n", name, (unsigned long long)h, (unsigned long long)want);
    }
    free(scr.data); free(dst.data); free(mask.data);
}

static void bg_picture(int x, int y, uint16_t *p, int k) {
    (void)k;
    /* soft bands of steel and blue, a bright disc and a few hard stripes */
    double fx = x / (double)SW, fy = y / (double)SH;
    double r = 0.08 + 0.25 * fy, g = 0.10 + 0.30 * fx * fy, b = 0.25 + 0.5 * fx;
    double dx = x - 230, dy = y - 70;
    if (dx * dx + dy * dy < 40 * 40) { r = 0.95; g = 0.92; b = 0.85; }
    if ((x / 6) % 7 == 0 && y > 120) { r = g = b = 0.02; }
    if (k) { r = 0.45 + 0.55 * r; g = 0.45 + 0.55 * g; b = 0.45 + 0.55 * b; } /* a light picture */
    p[0] = (uint16_t)(r * 65535); p[1] = (uint16_t)(g * 65535); p[2] = (uint16_t)(b * 65535);
}

static void test_goldens(void) {
    /* Frozen 2026-12-01 after looking at both (GFX_WRITE_PPM). The material's
     * starting values are to be tuned by eye in the live part of G10; a
     * change here comes with a look at the new picture and a reason. */
    scene("dark", GFX_FG_LIGHT, bg_picture, 0, 0x260ef82738e3e8afull);
    scene("light", GFX_FG_DARK, bg_picture, 1, 0x004c33eaaeebc6d0ull);
}

/* Random regions, backdrops and settings: no crash, the floor holds,
 * the same inputs give the same pixels. */
static void test_fuzz(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), d1 = t_image(SW, SH, GFX_RGBA16), d2 = t_image(SW, SH, GFX_RGBA16);
    int bad = 0, floorbad = 0;
    t_live = 0;
    for (int it = 0; it < 300; it++) {
        fillfn fns[6] = { bg_noise, bg_checker, bg_hgrad, bg_split, bg_colour, bg_hot };
        fill_screen(&scr, fns[it % 6], 1 + (int)(t_rand64() % 9));
        gfx_glass g = region((int)(t_rand64() % 200), (int)(t_rand64() % 120), 20 + (int)(t_rand64() % 100),
                             12 + (int)(t_rand64() % 70), (enum gfx_glass_variant)(t_rand64() % 3),
                             (enum gfx_glass_level)(t_rand64() % 3), (enum gfx_glass_fg)(t_rand64() & 1));
        if (g.rect.x + g.rect.w > SW) g.rect.w = SW - g.rect.x;
        if (g.rect.y + g.rect.h > SH) g.rect.h = SH - g.rect.y;
        g.radius = (float)t_range(0, 30);
        g.smoothing = (float)t_range(0, 1);
        g.strength = (float)t_range(0, 1);
        g.scale = (t_rand64() & 1) ? 1.0f : 2.0f;
        g.tokens = 1 + (uint32_t)(t_rand64() % 7);
        gfx_glass_out o1, o2;
        gfx_irect br = gfx_glass_backdrop_rect(&g, SW, SH);
        gfx_image b = cut(&scr, br);
        memset(d1.data, 0, (size_t)d1.stride * SH);
        memset(d2.data, 0, (size_t)d2.stride * SH);
        int e1 = gfx_glass_render(&g, &b, br, SW, SH, &d1, NULL, NULL, NULL, 0, &t_al_count, &o1);
        int e2 = gfx_glass_render(&g, &b, br, SW, SH, &d2, NULL, NULL, NULL, 0, &t_al_count, &o2);
        if (e1 != GFX_OK || e2 != GFX_OK || t_hash(&d1) != t_hash(&d2)) bad++;
        if (g.rect.w > 2 * g.radius * 2.3f + 8 && g.rect.h > 2 * g.radius * 2.3f + 8 && worst_contrast(&g, &d1, &o1) < 1.0) floorbad++;
        free(b.data);
    }
    CHECK_EQ(bad, 0);
    CHECK_EQ(floorbad, 0);
    CHECK_EQ(t_live, 0);
    free(scr.data); free(d1.data); free(d2.data);
}

/* ---- the G10 review's findings (each failed before its fix) ---- */

/* An allocator that both counts live blocks and refuses after a budget. */
static int bc_budget, bc_live;
static void *bc_alloc(size_t n, void *u) { (void)u; if (bc_budget <= 0) return NULL; bc_budget--; void *p = malloc(n); if (p) bc_live++; return p; }
static void bc_free(void *p, void *u) { (void)u; if (p) bc_live--; free(p); }
static const gfx_allocator bc_al = { bc_alloc, bc_free, NULL };

static gfx_image screen_img(int w, int h, fillfn fn, int k) {
    gfx_image im = t_image(w, h, GFX_RGBA16);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) { uint16_t px[3]; fn(x, y, px, k); put16(&im, x, y, px[0], px[1], px[2]); }
    return im;
}

static int render_on(const gfx_glass *g, const gfx_image *scr, gfx_image *dst, gfx_irect br, gfx_glass_cache *cache,
                     const gfx_irect *changed, gfx_glass_state *st, uint32_t t, const gfx_allocator *al, gfx_glass_out *o) {
    gfx_image b = cut(scr, br);
    int e = gfx_glass_render(g, &b, br, scr->width, scr->height, dst, changed, cache, st, t, al, o);
    free(b.data);
    return e;
}

/* 1. hostile settings never reach undefined maths in the helpers */
static void test_review_validation(void) {
    gfx_glass g = region(50, 40, 100, 60, GFX_GLASS_LENS, GFX_GLASS_LENSED, GFX_FG_LIGHT);
    float bad[] = { NAN, INFINITY, -INFINITY, 1e30f, 1e9f, -5.0f, 0.0f, 17.0f };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        gfx_glass b = g;
        b.scale = bad[i];
        CHECK_EQ(gfx_glass_reach(&b), 0);
        gfx_irect r = gfx_glass_backdrop_rect(&b, 640, 400);
        CHECK(r.w == 0 && r.h == 0);
    }
    gfx_glass v = g; v.variant = (enum gfx_glass_variant)9;
    CHECK_EQ(gfx_glass_reach(&v), 0);
    v = g; v.level = (enum gfx_glass_level)9;
    CHECK(gfx_glass_backdrop_rect(&v, 640, 400).w == 0);
    v = g; v.strength = NAN;
    CHECK(gfx_glass_backdrop_rect(&v, 640, 400).w == 0);
    gfx_irect z = gfx_glass_backdrop_rect(NULL, 640, 400);
    CHECK(z.w == 0 && z.h == 0);
    CHECK(gfx_glass_backdrop_rect(&g, 640, 400).w > 0);
    /* every valid scale up to 16: a finite reach */
    for (float sc = 0.5f; sc <= 16.0f; sc *= 2) { gfx_glass b = g; b.scale = sc; CHECK(gfx_glass_reach(&b) > 0 && gfx_glass_reach(&b) < 1000); }
}

/* 2-4. the cache never serves a stale blur */
static void test_review_cache(void) {
    enum { W = 300, H = 400 };
    gfx_image scr = screen_img(W, H, bg_colour, 0), d1 = t_image(W, H, GFX_RGBA16), d2 = t_image(W, H, GFX_RGBA16);
    gfx_glass fr = region(40, 150, 140, 60, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_glass_cache cache;
    memset(&cache, 0, sizeof cache);
    gfx_glass_out o;
    gfx_irect none = { 0, 0, 0, 0 };
    gfx_irect br = gfx_glass_backdrop_rect(&fr, W, H);
    /* (2) a solid call in between, while the backdrop changes: the next
     * frosted call must not reuse the old blur */
    CHECK_EQ(render_on(&fr, &scr, &d1, br, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
    gfx_glass so = fr; so.level = GFX_GLASS_SOLID;
    gfx_image white = screen_img(W, H, bg_white, 0);
    CHECK_EQ(render_on(&so, &white, &d1, gfx_glass_backdrop_rect(&so, W, H), &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
    memset(d1.data, 0, (size_t)d1.stride * H);
    memset(d2.data, 0, (size_t)d2.stride * H);
    CHECK_EQ(render_on(&fr, &white, &d1, br, &cache, &none, NULL, 0, &t_al, &o), GFX_OK);
    CHECK_EQ(o.cached, 0);
    render_on(&fr, &white, &d2, br, NULL, NULL, NULL, 0, &t_al, &o);
    CHECK(t_hash(&d1) == t_hash(&d2));
    /* (3) a call that fails while rebuilding: the old blur is dropped */
    CHECK_EQ(render_on(&fr, &scr, &d1, br, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK); /* cache of scr */
    for (int budget = 0; budget < 60; budget++) {
        bc_budget = budget;
        if (render_on(&fr, &white, &d1, br, &cache, NULL, NULL, 0, &bc_al, &o) == GFX_OK) break;
        CHECK_EQ(cache.valid, 0);
        /* a following "nothing changed" call rebuilds */
        memset(d1.data, 0, (size_t)d1.stride * H);
        CHECK_EQ(render_on(&fr, &white, &d1, br, &cache, &none, NULL, 0, &t_al, &o), GFX_OK);
        CHECK_EQ(o.cached, 0);
        CHECK_EQ(render_on(&fr, &scr, &d1, br, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK); /* back to a cache of scr */
    }
    gfx_glass_cache_free(&cache);
    /* (4) a change skipped for one region is remembered for another that
     * shares the backdrop rect and reaches it */
    gfx_glass g1 = region(150, 150, 140, 40, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_glass g2 = region(150, 120, 140, 70, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_irect b1 = gfx_glass_backdrop_rect(&g1, W, H), b2 = gfx_glass_backdrop_rect(&g2, W, H);
    CHECK(b1.x == b2.x && b1.y == b2.y && b1.w == b2.w && b1.h == b2.h);
    int32_t r = gfx_glass_reach(&g1);
    gfx_irect c = { 10, 0, 20, g1.rect.y - r }; /* outside g1's reach, inside g2's */
    CHECK(c.h > 0 && c.y + c.h <= g1.rect.y - r && c.y < g2.rect.y + g2.rect.h + r && g2.rect.y - r < c.y + c.h);
    memset(&cache, 0, sizeof cache);
    gfx_image scr2 = screen_img(W, H, bg_colour, 0);
    CHECK_EQ(render_on(&g1, &scr2, &d1, b1, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
    for (int y = c.y; y < c.y + c.h; y++) for (int x = c.x; x < c.x + c.w; x++) put16(&scr2, x, y, 65535, 0, 0);
    CHECK_EQ(render_on(&g1, &scr2, &d1, b1, &cache, &c, NULL, 0, &t_al, &o), GFX_OK);
    CHECK_EQ(o.cached, 1); /* fine for g1: the change is out of its reach */
    memset(d1.data, 0, (size_t)d1.stride * H);
    memset(d2.data, 0, (size_t)d2.stride * H);
    CHECK_EQ(render_on(&g2, &scr2, &d1, b2, &cache, &none, NULL, 0, &t_al, &o), GFX_OK);
    CHECK_EQ(o.cached, 0); /* g2 reaches it: rebuilt */
    render_on(&g2, &scr2, &d2, b2, NULL, NULL, NULL, 0, &t_al, &o);
    CHECK(t_hash(&d1) == t_hash(&d2));
    /* a variant with a longer reach on the same backdrop rect, likewise */
    gfx_glass_cache_free(&cache);
    gfx_glass_cache_free(&cache); /* twice is fine */
    free(scr.data); free(scr2.data); free(white.data); free(d1.data); free(d2.data);
}

/* 5, 9, 17, 20: tokens outside the set, tint reports, solid without a
 * backdrop, misaligned images */
static void test_review_api(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_colour, 0);
    gfx_glass g = region(40, 40, 200, 100, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    g.tokens = GFX_TOKEN_TEXT;
    gfx_glass_out o;
    CHECK_EQ(render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o), GFX_OK);
    CHECK_EQ(o.tokens, GFX_TOKEN_TEXT);
    gfx_image m = t_image(2, 2, GFX_A8);
    memset(m.data, 255, 4);
    CHECK_EQ(gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_TEXT, &m, 50, 50), GFX_OK);
    CHECK_EQ(gfx_glass_draw_fg(&dst, &o, GFX_TOKEN_ACCENT, &m, 50, 50), GFX_EINVAL); /* the floor never checked it */
    g.tokens = 0; /* 0 means text */
    render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o);
    CHECK_EQ(o.tokens, GFX_TOKEN_TEXT);
    /* a region too small for an inside: the tint report is still the tint */
    gfx_glass tiny = region(100, 100, 5, 5, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    tiny.radius = 2;
    render(&tiny, &scr, &dst, NULL, 0, NULL, NULL, &o);
    CHECK(o.tint_min >= (uint16_t)(0.42 * 65535) && o.tint_max >= o.tint_min);
    /* solid needs no backdrop */
    gfx_glass so = g; so.level = GFX_GLASS_SOLID;
    CHECK_EQ(gfx_glass_render(&so, NULL, (gfx_irect){ 0, 0, 0, 0 }, SW, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_OK);
    CHECK_EQ(o.tint_min, 65535);
    /* a frame whose pixels aren't 2-byte aligned is refused */
    gfx_image odd = dst;
    odd.data = dst.data + 1;
    odd.width = SW - 1;
    {
        gfx_irect br = gfx_glass_backdrop_rect(&g, SW - 1, SH);
        CHECK_EQ(render_on(&g, &scr, &dst, br, NULL, NULL, NULL, 0, &t_al, &o), GFX_OK); /* aligned: fine */
        gfx_image bk = cut(&scr, br);
        CHECK_EQ(gfx_glass_render(&g, &bk, br, SW - 1, SH, &odd, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
        gfx_image obk = bk;
        obk.data = (uint8_t *)malloc((size_t)bk.stride * (size_t)bk.height + 1) ;
        memcpy(obk.data + 1, bk.data, (size_t)bk.stride * (size_t)bk.height);
        gfx_image obk1 = obk;
        obk1.data = obk.data + 1;
        CHECK_EQ(gfx_glass_render(&g, &obk1, br, SW - 1, SH, &dst, NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
        free(obk.data);
        free(bk.data);
    }
    /* out is defined even on an error */
    memset(&o, 0x5a, sizeof o);
    gfx_glass bad = g; bad.radius = NAN;
    CHECK_EQ(render(&bad, &scr, &dst, NULL, 0, NULL, NULL, &o), GFX_EINVAL);
    CHECK(o.tint_min == 0 && o.tint_max == 0 && o.cached == 0 && o.tokens == 0);
    free(scr.data); free(dst.data); free(m.data);
}

/* 10: a clock that goes backwards restarts the wait; a flip back resets it */
static void test_review_hysteresis(void) {
    gfx_image black = t_image(SW, SH, GFX_RGBA16), white = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&black, bg_black, 0);
    fill_screen(&white, bg_white, 0);
    gfx_glass g = region(60, 40, 160, 90, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_glass_state st = { 0 };
    gfx_glass_out o;
    render(&g, &black, &dst, &st, 1000, NULL, NULL, &o);
    render(&g, &white, &dst, &st, 1000, NULL, NULL, &o); /* the wait starts */
    render(&g, &white, &dst, &st, 900, NULL, NULL, &o);  /* backwards: restart, no flip */
    CHECK_EQ(o.fg, GFX_FG_LIGHT);
    render(&g, &white, &dst, &st, 1100, NULL, NULL, &o);
    CHECK_EQ(o.fg, GFX_FG_LIGHT);
    render(&g, &white, &dst, &st, 1150, NULL, NULL, &o);
    CHECK_EQ(o.fg, GFX_FG_DARK);
    /* a flip back during the wait resets it */
    gfx_glass_state s2 = { 0 };
    render(&g, &black, &dst, &s2, 0, NULL, NULL, &o);
    render(&g, &white, &dst, &s2, 100, NULL, NULL, &o);
    render(&g, &black, &dst, &s2, 200, NULL, NULL, &o);
    render(&g, &white, &dst, &s2, 360, NULL, NULL, &o);  /* 260 ms after the first start, 0 after the reset */
    CHECK_EQ(o.fg, GFX_FG_LIGHT);
    /* the 32-bit clock wraps forwards: still counts */
    gfx_glass_state s3 = { 0 };
    render(&g, &black, &dst, &s3, 0xFFFFFF00u, NULL, NULL, &o);
    render(&g, &white, &dst, &s3, 0xFFFFFF00u, NULL, NULL, &o);
    render(&g, &white, &dst, &s3, 0x00000010u, NULL, NULL, &o); /* 272 ms later */
    CHECK_EQ(o.fg, GFX_FG_DARK);
    free(black.data); free(white.data); free(dst.data);
}

/* 11: a backdrop one block short on any side is refused */
static void test_review_coverage(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_colour, 0);
    gfx_glass g = region(260, 170, 100, 50, GFX_GLASS_THIN, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_irect need = gfx_glass_backdrop_rect(&g, SW, SH);
    CHECK(need.x >= 32 && need.y >= 32 && need.x + need.w <= SW - 1 && need.y + need.h <= SH - 1);
    gfx_irect shorts[4] = { { need.x + 32, need.y, need.w - 32, need.h }, { need.x, need.y + 32, need.w, need.h - 32 },
                            { need.x, need.y, need.w - 1, need.h }, { need.x, need.y, need.w, need.h - 1 } };
    gfx_glass_out o;
    for (int i = 0; i < 4; i++) CHECK_EQ(render_on(&g, &scr, &dst, shorts[i], NULL, NULL, NULL, 0, &t_al, &o), GFX_EINVAL);
    CHECK_EQ(render_on(&g, &scr, &dst, need, NULL, NULL, NULL, 0, &t_al, &o), GFX_OK);
    free(scr.data); free(dst.data);
}

/* 12: every allocation refused in turn, with and without a cache: an
 * error, nothing drawn, nothing leaked */
static void test_review_alloc(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_colour, 0);
    gfx_glass g = region(100, 80, 160, 90, GFX_GLASS_STANDARD, GFX_GLASS_LENSED, GFX_FG_LIGHT);
    gfx_irect br = gfx_glass_backdrop_rect(&g, SW, SH);
    gfx_glass_out o;
    for (int with_cache = 0; with_cache < 2; with_cache++) {
        int ok = 0;
        for (int budget = 0; budget < 200 && !ok; budget++) {
            gfx_glass_cache cache;
            memset(&cache, 0, sizeof cache);
            memset(dst.data, 0x33, (size_t)dst.stride * SH);
            uint64_t before = t_hash(&dst);
            bc_live = 0;
            bc_budget = budget;
            int e = render_on(&g, &scr, &dst, br, with_cache ? &cache : NULL, NULL, NULL, 0, &bc_al, &o);
            if (e == GFX_OK) ok = 1;
            else { CHECK_EQ(e, GFX_ENOMEM); CHECK(t_hash(&dst) == before); }
            gfx_glass_cache_free(&cache);
            CHECK_EQ(bc_live, 0);
        }
        CHECK(ok);
    }
    free(scr.data); free(dst.data);
}

/* 13-15: reach and the floor at random sizes, positions, alignments and
 * scales: everything outside the reach replaced (white, black, noise)
 * changes nothing; the whole-screen backdrop gives the same pixels; the
 * floor holds */
static void test_review_random(void) {
    int bad = 0, floorbad = 0;
    float scales[] = { 1, 1.5f, 2, 3, 4.5f, 8, 16 };
    for (int it = 0; it < 36; it++) {
        int sw = 200 + (int)(t_rand64() % 400), sh = 150 + (int)(t_rand64() % 300);
        gfx_glass g = region(0, 0, 30 + (int)(t_rand64() % 120), 20 + (int)(t_rand64() % 90), (enum gfx_glass_variant)(t_rand64() % 3),
                             (enum gfx_glass_level)(1 + t_rand64() % 2), (enum gfx_glass_fg)(t_rand64() & 1));
        if (g.rect.w > sw) g.rect.w = sw;
        if (g.rect.h > sh) g.rect.h = sh;
        switch (t_rand64() % 3) { /* anywhere, or flush right/bottom */
        case 0: g.rect.x = (int)(t_rand64() % (uint64_t)(sw - g.rect.w + 1)); g.rect.y = (int)(t_rand64() % (uint64_t)(sh - g.rect.h + 1)); break;
        case 1: g.rect.x = sw - g.rect.w; g.rect.y = (int)(t_rand64() % (uint64_t)(sh - g.rect.h + 1)); break;
        default: g.rect.x = (int)(t_rand64() % (uint64_t)(sw - g.rect.w + 1)); g.rect.y = sh - g.rect.h; break;
        }
        g.scale = scales[t_rand64() % 7];
        g.radius = (float)t_range(0, 20);
        g.strength = (float)t_range(0, 0.9);
        g.tokens = 1 + (uint32_t)(t_rand64() % 7);
        gfx_image scr = screen_img(sw, sh, bg_noise, (int)(t_rand64() % 9) + 1);
        gfx_image ref = t_image(sw, sh, GFX_RGBA16), d = t_image(sw, sh, GFX_RGBA16);
        gfx_irect br = gfx_glass_backdrop_rect(&g, sw, sh);
        gfx_glass_out o0, o1;
        if (render_on(&g, &scr, &ref, br, NULL, NULL, NULL, 0, &t_al, &o0) != GFX_OK) { bad++; goto next; }
        {
            int needbig = g.rect.w > 2 * g.radius * 2.3f + 8 && g.rect.h > 2 * g.radius * 2.3f + 8;
            if (needbig && worst_contrast(&g, &ref, &o0) < 1.0) floorbad++;
        }
        /* the whole screen as the backdrop */
        if (render_on(&g, &scr, &d, (gfx_irect){ 0, 0, sw, sh }, NULL, NULL, NULL, 0, &t_al, &o1) != GFX_OK ||
            t_hash(&d) != t_hash(&ref) || o1.fg != o0.fg) bad++;
        /* everything outside the reach replaced */
        int32_t r = gfx_glass_reach(&g);
        fillfn fills[3] = { bg_white, bg_black, bg_noise };
        for (int f = 0; f < 3; f++) {
            gfx_image alt = screen_img(sw, sh, fills[f], 7);
            for (int y = 0; y < sh; y++)
                for (int x = 0; x < sw; x++)
                    if (x >= g.rect.x - r && x < g.rect.x + g.rect.w + r && y >= g.rect.y - r && y < g.rect.y + g.rect.h + r)
                        memcpy(alt.data + (size_t)y * (size_t)alt.stride + (size_t)x * 8, t_px16(&scr, x, y), 8);
            memset(d.data, 0, (size_t)d.stride * (size_t)sh);
            if (render_on(&g, &alt, &d, br, NULL, NULL, NULL, 0, &t_al, &o1) != GFX_OK || t_hash(&d) != t_hash(&ref) || o1.fg != o0.fg) bad++;
            free(alt.data);
        }
    next:
        free(scr.data); free(ref.data); free(d.data);
    }
    CHECK_EQ(bad, 0);
    CHECK_EQ(floorbad, 0);
    /* the floor on the lens variant at large scales, strengths and token sets */
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_checker, 5);
    for (int si = 3; si < 7; si++)
        for (uint32_t tk = 1; tk < 8; tk += 3) {
            gfx_glass g = region(80, 60, 300, 200, GFX_GLASS_LENS, GFX_GLASS_LENSED, (enum gfx_glass_fg)(tk & 1));
            g.scale = scales[si];
            g.strength = (float)((tk % 3) * 0.3);
            g.tokens = tk;
            gfx_glass_out o;
            if (render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o) != GFX_OK || worst_contrast(&g, &dst, &o) < 1.0) floorbad++;
        }
    CHECK_EQ(floorbad, 0);
    free(scr.data); free(dst.data);
}

/* The cache's key, dirty rect and invalidation, case by case. */
static void test_review_cache2(void) {
    gfx_glass_out o;
    gfx_irect none = { 0, 0, 0, 0 };
    gfx_glass_cache cache;
    /* (a) the same backdrop rect for two pyramid depths: the key includes it */
    {
        enum { W = 256, H = 192 };
        gfx_image scr = screen_img(W, H, bg_noise, 3), d1 = t_image(W, H, GFX_RGBA16), d2 = t_image(W, H, GFX_RGBA16);
        gfx_glass st = region(80, 60, 96, 72, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
        gfx_glass th = st; th.variant = GFX_GLASS_THIN;
        gfx_irect b = gfx_glass_backdrop_rect(&st, W, H), bt = gfx_glass_backdrop_rect(&th, W, H);
        CHECK(b.x == bt.x && b.y == bt.y && b.w == bt.w && b.h == bt.h);
        memset(&cache, 0, sizeof cache);
        CHECK_EQ(render_on(&st, &scr, &d1, b, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
        memset(d1.data, 0, (size_t)d1.stride * H);
        CHECK_EQ(render_on(&th, &scr, &d1, b, &cache, &none, NULL, 0, &t_al, &o), GFX_OK);
        CHECK_EQ(o.cached, 0);
        render_on(&th, &scr, &d2, b, NULL, NULL, NULL, 0, &t_al, &o);
        CHECK(t_hash(&d1) == t_hash(&d2));
        gfx_glass_cache_free(&cache);
        free(scr.data); free(d1.data); free(d2.data);
    }
    enum { W = 300, H = 400 };
    gfx_image scr = screen_img(W, H, bg_colour, 0), white = screen_img(W, H, bg_white, 0);
    gfx_image d1 = t_image(W, H, GFX_RGBA16), d2 = t_image(W, H, GFX_RGBA16);
    gfx_glass fr = region(150, 150, 140, 40, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
    gfx_irect br = gfx_glass_backdrop_rect(&fr, W, H);
    int32_t r = gfx_glass_reach(&fr);
    /* (b) a rebuild clears what was dirty: a later change out of reach reuses it */
    {
        gfx_image s2 = screen_img(W, H, bg_colour, 0);
        memset(&cache, 0, sizeof cache);
        CHECK_EQ(render_on(&fr, &s2, &d1, br, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
        gfx_irect in = { 200, 160, 4, 4 };
        put16(&s2, 201, 161, 65535, 65535, 65535);
        CHECK_EQ(render_on(&fr, &s2, &d1, br, &cache, &in, NULL, 0, &t_al, &o), GFX_OK);
        CHECK_EQ(o.cached, 0);
        gfx_irect out = { 10, 0, 20, fr.rect.y - r };
        CHECK(out.h > 0);
        put16(&s2, 12, 2, 65535, 0, 0);
        CHECK_EQ(render_on(&fr, &s2, &d1, br, &cache, &out, NULL, 0, &t_al, &o), GFX_OK);
        CHECK_EQ(o.cached, 1);
        gfx_glass_cache_free(&cache);
        free(s2.data);
    }
    /* (c) storing the new blur fails: no stale key or missing buffer is left
     * behind for the region the cache held before */
    {
        gfx_glass g0 = fr; g0.variant = GFX_GLASS_THIN;
        gfx_irect b0 = gfx_glass_backdrop_rect(&g0, W, H);
        CHECK(b0.w != br.w || b0.h != br.h);
        int stored = 0;
        for (int budget = 0; budget < 200 && !stored; budget++) {
            memset(&cache, 0, sizeof cache);
            CHECK_EQ(render_on(&g0, &scr, &d1, b0, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
            bc_budget = budget;
            int e = render_on(&fr, &white, &d1, br, &cache, NULL, NULL, 0, &bc_al, &o);
            stored = e == GFX_OK && cache.valid;
            memset(d1.data, 0, (size_t)d1.stride * H);
            memset(d2.data, 0, (size_t)d2.stride * H);
            CHECK_EQ(render_on(&g0, &scr, &d1, b0, &cache, &none, NULL, 0, &t_al, &o), GFX_OK);
            render_on(&g0, &scr, &d2, b0, NULL, NULL, NULL, 0, &t_al, &o);
            CHECK(t_hash(&d1) == t_hash(&d2));
            gfx_glass_cache_free(&cache);
        }
        CHECK(stored);
    }
    /* (d) a call refused as invalid drops the cache: the next "nothing
     * changed" doesn't cover what that call was told */
    {
        memset(&cache, 0, sizeof cache);
        CHECK_EQ(render_on(&fr, &scr, &d1, br, &cache, NULL, NULL, 0, &t_al, &o), GFX_OK);
        gfx_glass bad = fr; bad.radius = NAN;
        gfx_irect all = { 0, 0, W, H };
        CHECK_EQ(render_on(&bad, &white, &d1, br, &cache, &all, NULL, 0, &t_al, &o), GFX_EINVAL);
        memset(d1.data, 0, (size_t)d1.stride * H);
        memset(d2.data, 0, (size_t)d2.stride * H);
        CHECK_EQ(render_on(&fr, &white, &d1, br, &cache, &none, NULL, 0, &t_al, &o), GFX_OK);
        CHECK_EQ(o.cached, 0);
        render_on(&fr, &white, &d2, br, NULL, NULL, NULL, 0, &t_al, &o);
        CHECK(t_hash(&d1) == t_hash(&d2));
        gfx_glass_cache_free(&cache);
    }
    /* (e) strength 1 is solid: no backdrop needed */
    {
        gfx_glass s1 = fr; s1.strength = 1.0f;
        CHECK_EQ(gfx_glass_render(&s1, NULL, none, W, H, &d1, NULL, NULL, NULL, 0, &t_al, &o), GFX_OK);
    }
    free(scr.data); free(white.data); free(d1.data); free(d2.data);
}

/* The rim is round(scale) device pixels: two rows at scale 2, one at 1. */
static void test_review_rim(void) {
    gfx_image scr = t_image(SW, SH, GFX_RGBA16), dst = t_image(SW, SH, GFX_RGBA16);
    fill_screen(&scr, bg_black, 0);
    for (int sc = 1; sc <= 2; sc++) {
        gfx_glass g = region(100, 100, 200, 120, GFX_GLASS_STANDARD, GFX_GLASS_FROSTED, GFX_FG_LIGHT);
        g.radius = 0;
        g.scale = (float)sc;
        gfx_glass_out o;
        memset(dst.data, 0, (size_t)dst.stride * SH);
        CHECK_EQ(render(&g, &scr, &dst, NULL, 0, NULL, NULL, &o), GFX_OK);
        uint16_t top = t_px16(&dst, 200, 100)[1], second = t_px16(&dst, 200, 101)[1], inside = t_px16(&dst, 200, 104)[1];
        CHECK(top > inside);
        if (sc == 2) CHECK(second > inside);
        else CHECK_EQ(second, inside);
    }
    free(scr.data); free(dst.data);
}

int main(void) {
    gfx_init();
    test_contrast_maths();
    test_reach_rect();
    test_errors();
    test_contrast_floor();
    test_hysteresis();
    test_reach_alignment();
    test_levels_strength();
    test_blur_lens_rim();
    test_cache();
    test_foreground();
    test_goldens();
    test_fuzz();
    test_review_validation();
    test_review_cache();
    test_review_cache2();
    test_review_rim();
    test_review_api();
    test_review_hysteresis();
    test_review_coverage();
    test_review_alloc();
    test_review_random();
    CHECK_DONE("test_gfx_glass");
}
