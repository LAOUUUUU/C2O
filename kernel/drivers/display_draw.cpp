// CPU drawing for the kernel display (G1): clipping, fills, the test
// pattern, the C2O mark and the boot frame. Pure integer code with no
// library calls, built into the kernel and into the host tests, so a frame
// has the same pixels in both. The mark's polygons are C2O's own brand
// geometry (display_mark.h, generated from brand/c2o-mark-geometry.json).
// Our own code.
#include "display.h"
#include "display_mark.h"

namespace {

// Surfaces: px 4-byte aligned, stride a multiple of 4 (every driver's frame).
inline uint32_t *row(const display_surface *s, uint32_t y) {
    return reinterpret_cast<uint32_t *>(s->px + static_cast<uint64_t>(y) * s->stride);
}


constexpr int64_t SUB = 8;              // 4 x 4 samples at 1/8, 3/8, 5/8, 7/8 of a pixel
constexpr int MAX_PTS = 96;

}  // namespace

extern "C" int display_clip(const struct display_surface *s, struct display_rect *r) {
    if (!s || !s->px || !r || r->x >= s->w || r->y >= s->h || !r->w || !r->h) return 0;
    uint32_t maxw = s->w - r->x, maxh = s->h - r->y;
    if (r->w > maxw) r->w = maxw;
    if (r->h > maxh) r->h = maxh;
    return 1;
}

extern "C" void display_fill(const struct display_surface *s, struct display_rect r, uint32_t rgb) {
    if (!display_clip(s, &r)) return;
    for (uint32_t y = r.y; y < r.y + r.h; y++) {
        uint32_t *p = row(s, y) + r.x;
        for (uint32_t i = 0; i < r.w; i++) p[i] = rgb;
    }
}

extern "C" void display_test_pattern(const struct display_surface *s) {
    if (!s || !s->px || !s->w || !s->h) return;
    uint32_t w = s->w, h = s->h;
    static const uint32_t bars[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
                                      0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    for (uint32_t y = 0; y < h; y++) {
        uint32_t *p = row(s, y);
        for (uint32_t x = 0; x < w; x++) {
            uint32_t v;
            if (y < h / 2) {
                v = bars[static_cast<uint64_t>(x) * 8 / w];
            } else if (y < h * 3 / 4) {
                uint32_t ramp = w > 1 ? static_cast<uint32_t>(static_cast<uint64_t>(x) * 255 / (w - 1)) : 0;
                uint32_t band = static_cast<uint32_t>(static_cast<uint64_t>(y - h / 2) * 3 / (h * 3 / 4 - h / 2));
                v = band == 0 ? ramp << 16 : band == 1 ? ramp << 8 : ramp;
            } else {
                v = display_rgb(x & 0xff, x >> 8, y & 0xff);
            }
            p[x] = v;
        }
    }
    // A 1-pixel white border, then 4x4 corner marks just inside it.
    display_fill(s, { 0, 0, w, 1 }, 0xFFFFFF);
    display_fill(s, { 0, h - 1, w, 1 }, 0xFFFFFF);
    display_fill(s, { 0, 0, 1, h }, 0xFFFFFF);
    display_fill(s, { w - 1, 0, 1, h }, 0xFFFFFF);
    if (w >= 10 && h >= 10) {
        display_fill(s, { 1, 1, 4, 4 }, 0xFF0000);
        display_fill(s, { w - 5, 1, 4, 4 }, 0x00FF00);
        display_fill(s, { 1, h - 5, 4, 4 }, 0x0000FF);
        display_fill(s, { w - 5, h - 5, 4, 4 }, 0xFFFF00);
    }
}

// The C2O mark: brand polygons (display_mark.h) scaled so the mark is
// height pixels tall, its centre on the pixel corner (cx, cy). Points move
// to 1/8-pixel units once; each sample then takes the topmost region (paint
// order) whose rings it is inside by the even-odd rule, with exact integer
// edge tests. Under 96 pixels wide the small mark (one C) is drawn.
extern "C" void display_c2o_mark(const struct display_surface *s, int cx, int cy, int height) {
    if (!s || !s->px || !s->w || !s->h || height < 4) return;
    if (height > 2 * DISPLAY_MAX_SIDE) height = 2 * DISPLAY_MAX_SIDE;
    const mark *m = &mark_full;
    if (static_cast<int64_t>(height) * mark_full.w / mark_full.h < 96) m = &mark_small;
    int64_t hs = static_cast<int64_t>(height) * SUB;                 // mark height in subpixels
    int64_t ws = hs * m->w / m->h;
    int64_t ox = static_cast<int64_t>(cx) * SUB - ws / 2, oy = static_cast<int64_t>(cy) * SUB - hs / 2;
    int npts = m->rings[m->regions[m->nregions - 1].first + m->regions[m->nregions - 1].rings - 1].first +
               m->rings[m->regions[m->nregions - 1].first + m->regions[m->nregions - 1].rings - 1].count;
    if (npts > MAX_PTS) return;
    int64_t px[MAX_PTS], py[MAX_PTS];
    for (int i = 0; i < npts; i++) {
        px[i] = ox + m->pts[i][0] * hs / m->h;
        py[i] = oy + m->pts[i][1] * hs / m->h;
    }
    int64_t bx0[8], by0[8], bx1[8], by1[8];
    for (int r = 0; r < m->nregions && r < 8; r++) {
        const mark_region &g = m->regions[r];
        bx0[r] = ox + g.x0 * hs / m->h - 1;
        by0[r] = oy + g.y0 * hs / m->h - 1;
        bx1[r] = ox + g.x1 * hs / m->h + 1;
        by1[r] = oy + g.y1 * hs / m->h + 1;
    }
    auto inside = [&](int r, int64_t x, int64_t y) {
        if (x < bx0[r] || x > bx1[r] || y < by0[r] || y > by1[r]) return false;
        const mark_region &g = m->regions[r];
        bool in = false;
        for (int k = 0; k < g.rings; k++) {
            const mark_ring &ring = m->rings[g.first + k];
            for (int i = 0, j = ring.count - 1; i < ring.count; j = i++) {
                int64_t x1 = px[ring.first + j], y1 = py[ring.first + j];
                int64_t x2 = px[ring.first + i], y2 = py[ring.first + i];
                if ((y1 > y) == (y2 > y)) continue;
                int64_t lhs = (x - x1) * (y2 - y1), rhs = (y - y1) * (x2 - x1);
                if (y2 > y1 ? lhs < rhs : lhs > rhs) in = !in;      // the edge crosses right of the sample
            }
        }
        return in;
    };
    int nreg = m->nregions < 8 ? m->nregions : 8;
    int64_t x0 = ox / SUB - 1, x1 = (ox + ws) / SUB + 1, y0 = oy / SUB - 1, y1 = (oy + hs) / SUB + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > static_cast<int64_t>(s->w) - 1) x1 = static_cast<int64_t>(s->w) - 1;
    if (y1 > static_cast<int64_t>(s->h) - 1) y1 = static_cast<int64_t>(s->h) - 1;
    for (int64_t y = y0; y <= y1; y++) {
        uint32_t *p = row(s, static_cast<uint32_t>(y));
        for (int64_t x = x0; x <= x1; x++) {
            unsigned count[9] = {};              // per region, [8] = background
            for (int64_t sy = 1; sy < SUB; sy += 2)
                for (int64_t sx = 1; sx < SUB; sx += 2) {
                    int hit = 8;
                    for (int r = nreg - 1; r >= 0 && hit == 8; r--)
                        if (inside(r, x * SUB + sx, y * SUB + sy)) hit = r;
                    count[hit]++;
                }
            if (count[8] == 16) continue;
            uint32_t bg = p[x] & 0xffffff, out = 0;
            for (int shift = 0; shift <= 16; shift += 8) {
                unsigned sum = count[8] * ((bg >> shift) & 0xff);
                for (int r = 0; r < nreg; r++) sum += count[r] * ((m->regions[r].rgb >> shift) & 0xff);
                out |= ((sum + 8) / 16) << shift;
            }
            p[x] = out;
        }
    }
}

extern "C" void display_boot_frame(const struct display_surface *s) {
    if (!s || !s->px || !s->w || !s->h) return;
    display_fill(s, { 0, 0, s->w, s->h }, TWIN_BLACK);
    uint32_t side = s->w < s->h ? s->w : s->h;
    display_c2o_mark(s, static_cast<int>(s->w / 2), static_cast<int>(s->h / 2), static_cast<int>(side / 3));
}

// The carve-out's pure part: k blocks, each block bytes, adjacent in a
// list in any order (duplicates don't count twice). Quadratic in n; n is
// small (the carve-out holds at most a few dozen blocks).
extern "C" int display_find_run(const uint64_t *blocks, int n, int k, uint64_t block, uint64_t *first) {
    if (!blocks || n <= 0 || k <= 0 || !block || !first) return -1;
    uint64_t best = 0;
    bool found = false;
    for (int i = 0; i < n; i++) {
        uint64_t start = blocks[i];
        if (static_cast<uint64_t>(k) > (~0ull - start) / block + 1) continue;   // would wrap
        bool ok = true;
        for (int j = 1; j < k && ok; j++) {
            uint64_t want = start + static_cast<uint64_t>(j) * block;
            bool have = false;
            for (int m = 0; m < n && !have; m++) have = blocks[m] == want;
            ok = have;
        }
        if (ok && (!found || start < best)) { best = start; found = true; }
    }
    if (!found) return -1;
    *first = best;
    return 0;
}
