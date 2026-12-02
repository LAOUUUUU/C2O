/* c2o-gfx: Twinlight's glass material, the algorithms (milestone G10,
 * host part). Our own code, from the desktop plan (research/desktop,
 * section 1.2) and textbook optics; see docs/modules/glass.md.
 *
 * The window server renders glass, never the client: for each glass
 * region it recomposes the layers below the region (grown by its reach)
 * into an RGBA16 backdrop, then gfx_glass_render blurs it, lifts and tints
 * it, bends it at the edge, adds the rim, and blends the result onto the
 * frame. Nothing about the backdrop goes back to the client: text and
 * symbols on glass are A8 masks that the server colours with
 * gfx_glass_draw_fg, from the foreground the contrast floor chose.
 *
 * Guarantees, checked by the host tests:
 * - the contrast floor: every foreground token the region uses meets its
 *   ratio (4.5:1; 7:1 for body text on thin glass) against the glass at
 *   every pixel of the region but the outermost rim band, whatever lies
 *   behind (checkerboards, gradients, one hot pixel, noise, a backdrop that
 *   flips every frame);
 * - reach: backdrop pixels farther than gfx_glass_reach from the region
 *   can't change it, and a larger backdrop gives the same pixels (the blur
 *   grid is aligned in device coordinates), so damage-only redraws equal
 *   full redraws;
 * - determinism: same inputs, same bits.
 */
#ifndef C2O_GFX_GLASS_H
#define C2O_GFX_GLASS_H
#include "gfx.h"

enum gfx_glass_variant {
    GFX_GLASS_THIN = 0,     /* menus, tooltips, the top bar */
    GFX_GLASS_STANDARD = 1, /* sidebars, the launcher bar, notices, popovers */
    GFX_GLASS_LENS = 2,     /* small floating controls */
};

enum gfx_glass_level {
    GFX_GLASS_SOLID = 0,    /* reduce transparency: the tint, opaque, and the rim */
    GFX_GLASS_FROSTED = 1,  /* blur, lift, tint, rim */
    GFX_GLASS_LENSED = 2,   /* + the edge lens */
};

enum gfx_glass_fg {
    GFX_FG_LIGHT = 0,       /* light foreground on a dark tint */
    GFX_FG_DARK = 1,        /* dark foreground on a light tint */
};

/* The foreground tokens a region's content may use. */
enum {
    GFX_TOKEN_TEXT = 1,     /* text */
    GFX_TOKEN_TEXT2 = 2,    /* secondary text, symbols (steel) */
    GFX_TOKEN_ACCENT = 4,   /* links, focus, accent text */
};
#define GFX_TOKEN_COUNT 3

typedef struct gfx_glass {
    gfx_irect rect;             /* the region, device pixels */
    float radius, smoothing;    /* its continuous-curvature corners, device pixels */
    enum gfx_glass_variant variant;
    enum gfx_glass_level level;
    float strength;             /* the glass-strength setting: 0 clear .. 1 solid */
    float scale;                /* device pixels per logical pixel */
    uint32_t tokens;            /* GFX_TOKEN_* used on this region (0: text) */
    enum gfx_glass_fg prefer;   /* the theme's foreground: LIGHT in the dark theme */
} gfx_glass;

/* What the server keeps per region between frames (zero it at first). */
typedef struct gfx_glass_state {
    int valid;
    enum gfx_glass_fg fg;       /* the foreground in use */
    int pending;                /* the other foreground has been better since ... */
    uint32_t pending_since_ms;
} gfx_glass_state;

/* A foreground change waits until the other foreground has been the better
 * one for this long without a break (the tint keeps the floor meanwhile).
 * A clock that goes backwards restarts the wait. */
#define GFX_GLASS_HYSTERESIS_MS 250u

/* A cache of the blurred backdrop, owned by the caller (zero it at first,
 * free it with gfx_glass_cache_free). */
typedef struct gfx_glass_cache {
    uint16_t *base;             /* the blurred backdrop at 1/4 resolution */
    int32_t w, h;
    gfx_irect key;              /* the device rect it covers */
    int32_t levels;
    gfx_irect dirty;            /* changes not yet in `base` (skipped as out of reach) */
    int valid;
    gfx_allocator al;
} gfx_glass_cache;

typedef struct gfx_glass_out {
    enum gfx_glass_fg fg;                       /* the foreground chosen */
    gfx_color16 token[GFX_TOKEN_COUNT];         /* colours for TEXT, TEXT2, ACCENT */
    uint16_t tint_min, tint_max;                /* tint alphas used (0..65535) */
    uint32_t tokens;                            /* the tokens the floor holds for */
    int cached;                                 /* the blur came from the cache */
} gfx_glass_out;

/* How far (device pixels) beyond the region the backdrop must reach; 0
 * when g is NULL or its settings are invalid. */
int32_t gfx_glass_reach(const gfx_glass *g);

/* The backdrop rect to recompose for g on a screen_w x screen_h output:
 * the region grown by its reach, aligned outwards to the blur grid, clipped
 * to the screen; empty when g is invalid. gfx_glass_render accepts this rect
 * or any larger aligned one inside the screen. */
gfx_irect gfx_glass_backdrop_rect(const gfx_glass *g, int32_t screen_w, int32_t screen_h);

/* Render one region onto dst (RGBA16, device coordinates from (0, 0)).
 * backdrop: RGBA16, the layers below the region, covering `brect` (from
 * gfx_glass_backdrop_rect, or a larger aligned rect); changed: the part of
 * the backdrop that differs from the last call with this cache (NULL: all
 * of it; a rect with w or h 0: nothing). cache and state may be NULL; the
 * backdrop may be NULL for GFX_GLASS_SOLID. out is zeroed first, so it is
 * defined on an error too. */
int gfx_glass_render(const gfx_glass *g, const gfx_image *backdrop, gfx_irect brect,
                     int32_t screen_w, int32_t screen_h, const gfx_image *dst,
                     const gfx_irect *changed, gfx_glass_cache *cache, gfx_glass_state *state,
                     uint32_t now_ms, const gfx_allocator *al, gfx_glass_out *out);

/* Paint an A8 mask (glyphs, symbols) at device (x, y) onto dst (RGBA16) in
 * the colour gfx_glass_render chose for `token`: only a token in o->tokens
 * (the floor never checked the others). Clipped to dst only, not to the
 * region's outline: the server keeps masks inside the region. */
int gfx_glass_draw_fg(const gfx_image *dst, const gfx_glass_out *o, uint32_t token,
                      const gfx_image *mask, int32_t x, int32_t y);

void gfx_glass_cache_free(gfx_glass_cache *c);

/* The WCAG 2.x contrast ratio of two linear colours (premultiplied,
 * opaque). Exposed for the tests and the server's checks. */
double gfx_contrast(gfx_color16 a, gfx_color16 b);

#endif
