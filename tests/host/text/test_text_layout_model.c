/* c2o-text layout (T6) against a slow, simple model on random paragraphs.
 * Our own code.
 *
 * The fonts have no layout tables, so a cluster's width is the sum of its
 * characters' advances, and every size is a multiple of 10 px, so every
 * number is exact. The model uses the library's grapheme clusters, break
 * opportunities and bidi levels (tested against Unicode's files) and its
 * own everything else: fonts for characters, widths, line breaking from
 * scratch for every candidate, rules L1 and L2, tab stops counted in the
 * text's order, ellipsis, alignment, hit testing, the caret and selection.
 *
 *   test_text_layout_model [ROUNDS [SEED]] */
#include "gfx_test.h"
#include "layout.h"
#include "layout_fonts.h"
#include "ucd.h"

#define MAXT 512   /* bytes */
#define MAXG 256   /* graphemes, lines, glyphs */

static lf_set SET[2];
static fb BYTES[2];
static txt_font FONT[2];
static const txt_font *FALL[1];
static txt_style STY[3];
static txt_span SPAN[64];
static txt_paragraph P;
static char TEXT[MAXT + 16];

/* ---- the model ---- */

typedef struct {
    uint32_t at, end, cp;     /* the grapheme's bytes and first character */
    int style, font, level, tab, brk, dots;
    int width;                /* 1/64 px; a tab's: once placed */
    int x;                    /* left edge, once placed */
} mg;

typedef struct {
    uint32_t start, end, content;
    int width, x, top, height, baseline, ellipsis, rtl;
    int n;                    /* graphemes, visual order */
    mg g[MAXG];
} mline;

static mg G[MAXG];
static int NG;
static mline ML[MAXG];
static int NL, TRUNCATED;
static uint8_t BRK[MAXT + 1], LEVEL[MAXT];
static uint32_t WORK[TXT_BIDI_WORK_WORDS(MAXT)];

static int m_hanging(uint32_t cp) {
    return cp == 0x20 || cp == 0x09 || (cp >= 0x2000 && cp <= 0x2006) || (cp >= 0x2008 && cp <= 0x200A) ||
           cp == 0x3000 || (cp >= 0x0A && cp <= 0x0D) || (cp >= 0x1C && cp <= 0x1E) || cp == 0x85 ||
           cp == 0x2028 || cp == 0x2029;
}
static int m_ignorable(uint32_t cp) { /* those the texts use */
    return cp == 0xAD || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x2066 && cp <= 0x2069) || (cp >= 0x202A && cp <= 0x202E);
}
static int m_break(uint32_t cp) {
    return (cp >= 0x0A && cp <= 0x0D) || (cp >= 0x1C && cp <= 0x1E) || cp == 0x85 || cp == 0x2028 || cp == 0x2029;
}

static int m_style(uint32_t at) {
    int s = 0;
    for (uint32_t i = 0; i < P.nspans; i++)
        if (P.spans[i].start <= at) s = (int)P.spans[i].style;
    return s;
}

static int m_covers(int font, uint32_t at, uint32_t end) {
    uint32_t cp;
    while (at < end) {
        at = (uint32_t)txt_utf8_next(P.text, P.len, at, &cp);
        if (!m_ignorable(cp) && !lf_glyph(&SET[font], cp)) return 0;
    }
    return 1;
}

/* Glyphs of grapheme g in visual order; returns their number. */
static int m_glyphs(const mg *g, uint32_t *glyph, int *adv) {
    int n = 0;
    uint32_t cp, at = g->at;
    if (g->tab || g->brk || g->dots) return 0;
    while (at < g->end) {
        at = (uint32_t)txt_utf8_next(P.text, P.len, at, &cp);
        if (m_ignorable(cp)) continue;
        int id = 0;
        if (g->level & 1) id = lf_glyph(&SET[g->font], txt_mirror(cp));
        if (!id) id = lf_glyph(&SET[g->font], cp);
        glyph[n] = (uint32_t)id;
        adv[n] = lf_advance(&SET[g->font], id) * (int)STY[g->style].size / SET[g->font].upem;
        n++;
    }
    if (g->level & 1)
        for (int i = 0; i < n / 2; i++) {
            uint32_t t = glyph[i]; glyph[i] = glyph[n - 1 - i]; glyph[n - 1 - i] = t;
            int a = adv[i]; adv[i] = adv[n - 1 - i]; adv[n - 1 - i] = a;
        }
    return n;
}

static void m_clusters(void) {
    NG = 0;
    for (uint32_t at = 0, end; at < P.len; at = end) {
        end = (uint32_t)txt_next_grapheme(P.text, P.len, at);
        mg *g = &G[NG++];
        memset(g, 0, sizeof *g);
        g->at = at, g->end = end;
        txt_utf8_next(P.text, P.len, at, &g->cp);
        g->style = m_style(at);
        g->tab = g->cp == '\t';
        g->brk = m_break(g->cp);
        if (!g->tab && !g->brk) {
            uint32_t i = at, cp = 0;
            int shows = 0;
            while (i < end && !shows) {
                i = (uint32_t)txt_utf8_next(P.text, P.len, i, &cp);
                shows = !m_ignorable(cp);
            }
            if (!shows) {
                if (NG > 1 && !G[NG - 2].tab && !G[NG - 2].brk && G[NG - 2].style == g->style)
                    g->font = G[NG - 2].font;
            } else {
                g->font = m_covers(0, at, end) ? 0 : m_covers(1, at, end) ? 1 : lf_glyph(&SET[0], cp) ? 0
                          : lf_glyph(&SET[1], cp) ? 1 : 0;
            }
        }
    }
}

static void m_width(mg *g) {
    uint32_t glyph[MAXT];
    int adv[MAXT], n = m_glyphs(g, glyph, adv);
    g->width = 0;
    for (int i = 0; i < n; i++) g->width += adv[i];
}

static int m_space(void) { return 250 * (int)STY[m_style(0)].size / 1000; } /* the first style's */

static int m_tab(void) {
    if (P.tab) return P.tab;
    return 8 * m_space();
}

/* Where a tab from pen ends: the first multiple of the tab width past the
 * pen that is at least half a space away. */
static int64_t m_stop(int64_t pen, int64_t tab) {
    int64_t stop = tab;
    while (stop <= pen || stop - pen < m_space() / 2) stop += tab;
    return stop;
}

/* The width of graphemes [a, b) laid from a line's start, without what
 * hangs. */
static int64_t m_ink(int a, int b) {
    int64_t pen = 0, ink = 0, tab = m_tab();
    for (int i = a; i < b; i++) {
        pen = G[i].tab ? m_stop(pen, tab) : pen + G[i].width;
        if (!m_hanging(G[i].cp)) ink = pen;
    }
    return ink;
}

static int64_t m_room(void) { return P.width == TXT_NO_WIDTH ? INT64_MAX / 4 : P.width; }

/* The longest line from grapheme s that fits, h the hard end. */
static int m_choose(int s, int h) {
    int best_word = s, best = s;
    for (int p = s + 1; p <= h; p++) {
        if (m_ink(s, p) > m_room()) break;
        best = p;
        if (p == h || BRK[G[p].at] == TXT_BREAK_MAY) best_word = p;
    }
    if (best == h) return h;
    if (best_word > s) return best_word;
    if (best > s) return best;
    int e = s + 1;
    while (e < h && m_ink(s, e + 1) == m_ink(s, s + 1)) e++;
    return e;
}

static int m_strip(int s, int e) {
    while (e > s && m_hanging(G[e - 1].cp)) e--;
    return e;
}

static int m_dots_width(int style) { return 750 * (int)STY[style].size / 1000; }

/* The ellipsis after [s, t) takes the style of the last grapheme with a
 * width there, else the first's. */
static int m_dots_style(int s, int t) {
    for (int i = t - 1; i >= s; i--)
        if (G[i].width > 0 && !G[i].tab) return G[i].style;
    return G[s].style;
}

static void m_metrics(int font, int style, int *asc, int *desc) {
    int upem = SET[font].upem, size = (int)STY[style].size;
    int a = (900 * size + upem * 64 - 1) / (upem * 64) * 64, d = (250 * size + upem * 64 - 1) / (upem * 64) * 64;
    if (a > *asc) *asc = a;
    if (d > *desc) *desc = d;
}

static int m_gap(int font, int style) {
    int upem = SET[font].upem, size = (int)STY[style].size;
    return (10 * size + upem * 32) / (upem * 64) * 64;
}

/* Whether every character of the grapheme is white space, an isolate or one
 * that rule X9 removes: what rule L1 resets. */
static int m_blank(const mg *g) {
    if (g->dots) return 0;
    uint32_t at = g->at, cp;
    while (at < g->end) {
        at = (uint32_t)txt_utf8_next(P.text, P.len, at, &cp);
        uint32_t w = txt_p_bidi(txt_ucd_props(cp));
        if (!(w == TXT_BIDI_WS || w == TXT_BIDI_BN || (w >= TXT_BIDI_LRE && w <= TXT_BIDI_PDI))) return 0;
    }
    return 1;
}

/* The line of graphemes [s, e) with content [s, t), maybe an ellipsis. */
static void m_line(int s, int e, int t, int dots_style, uint32_t end, int base, int top) {
    mline *l = &ML[NL++];
    memset(l, 0, sizeof *l);
    static mg seq[MAXG];
    int n = 0, last = dots_style >= 0 ? t : e;
    for (int i = s; i < last; i++) seq[n++] = G[i];
    /* L1: separators, and white space before them or at the line's end */
    for (int i = 0; i < n; i++) {
        uint32_t c = txt_p_bidi(txt_ucd_props(seq[i].cp));
        if (c != TXT_BIDI_S && c != TXT_BIDI_B) continue;
        seq[i].level = base;
        for (int k = i - 1; k >= 0 && m_blank(&seq[k]); k--) seq[k].level = base;
    }
    for (int k = n - 1; k >= 0; k--) {
        uint32_t w = txt_p_bidi(txt_ucd_props(seq[k].cp));
        if (!(m_blank(&seq[k]) || w == TXT_BIDI_S || w == TXT_BIDI_B)) break;
        seq[k].level = base;
    }
    for (int i = 0; i < n; i++) m_width(&seq[i]); /* after L1: mirroring depends on it */
    if (dots_style >= 0) {
        mg d = { 0 };
        d.at = d.end = t < NG ? G[t].at : (uint32_t)P.len;
        d.dots = 1, d.style = dots_style, d.level = base, d.width = m_dots_width(dots_style);
        seq[n++] = d;
    }
    /* tabs: stops counted from the line's start in the text's order */
    int64_t pen = 0, tab = m_tab(), hang = 0;
    for (int i = 0; i < n; i++) {
        if (seq[i].tab) seq[i].width = (int)(m_stop(pen, tab) - pen);
        pen += seq[i].width;
    }
    for (int i = 0; i < n; i++)
        if (!seq[i].dots && seq[i].at >= (t < NG ? G[t].at : (uint32_t)P.len)) hang += seq[i].width;
    l->width = (int)(pen - hang);
    /* L2 */
    int high = 0, low = 1000;
    for (int i = 0; i < n; i++) {
        if (seq[i].level > high) high = seq[i].level;
        if (seq[i].level & 1 && seq[i].level < low) low = seq[i].level;
    }
    for (int level = high; level >= low; level--)
        for (int i = 0; i < n; i++) {
            if (seq[i].level < level) continue;
            int j = i;
            while (j < n && seq[j].level >= level) j++;
            for (int a = i, z = j - 1; a < z; a++, z--) {
                mg sw = seq[a]; seq[a] = seq[z]; seq[z] = sw;
            }
            i = j - 1;
        }
    int x = base ? (int)-hang : 0;
    for (int i = 0; i < n; i++) {
        seq[i].x = x;
        x += seq[i].width;
    }
    l->n = n;
    memcpy(l->g, seq, sizeof *seq * (size_t)n);
    int asc = 0, desc = 0, gap = 0;
    for (int i = 0; i < n; i++) {
        int font = seq[i].tab || seq[i].brk ? 0 : seq[i].font;
        m_metrics(font, seq[i].style, &asc, &desc);
        if (m_gap(font, seq[i].style) > gap) gap = m_gap(font, seq[i].style);
    }
    { /* the style the line starts with, whatever is on it */
        int style = m_style(s < NG ? G[s].at : P.len ? (uint32_t)P.len - 1 : 0);
        m_metrics(0, style, &asc, &desc);
        if (m_gap(0, style) > gap) gap = m_gap(0, style);
    }
    l->start = s < NG ? G[s].at : (uint32_t)P.len;
    l->end = end;
    l->content = t < NG ? G[t].at : (uint32_t)P.len;
    l->top = top;
    l->height = asc + desc + gap;
    l->baseline = top + gap / 2 / 64 * 64 + asc;
    l->rtl = base;
    l->ellipsis = dots_style >= 0;
}

static uint32_t m_at(int i) { return i < NG ? G[i].at : (uint32_t)P.len; }

static void model(void) {
    NL = 0, TRUNCATED = 0;
    m_clusters();
    int top = 0, stop = 0, first = 0;
    for (size_t p0 = 0, p1; p0 < P.len && !stop; p0 = p1) {
        p1 = txt_bidi_paragraph(P.text, P.len, p0);
        if (P.max_lines && NL >= (int)P.max_lines) {
            TRUNCATED = 1, stop = 1;
            break;
        }
        txt_linebreaks(P.text + p0, p1 - p0, BRK + p0);
        int base = txt_bidi_levels(P.text + p0, p1 - p0, P.direction, LEVEL + p0, WORK);
        int end = first;
        while (end < NG && G[end].at < p1) end++;
        for (int i = first; i < end; i++) G[i].level = LEVEL[G[i].at];
        for (int i = first; i < end; i++) m_width(&G[i]);
        for (int s = first; s < end;) {
            if (P.max_lines && NL >= (int)P.max_lines) {
                TRUNCATED = 1, stop = 1;
                break;
            }
            int h = s + 1;
            while (h < end && BRK[G[h].at] != TXT_BREAK_MUST) h++;
            int wraps = P.wrap && P.width != TXT_NO_WIDTH;
            int last = P.max_lines && NL + 1 == (int)P.max_lines;
            int e = wraps ? m_choose(s, h) : h;
            int cut = last && m_at(e) < P.len;
            if (P.ellipsis && (cut || (!wraps && m_ink(s, e) > m_room()))) {
                /* the longest that fits together with the ellipsis it then
                 * gets: every end is tried */
                int t = s;
                for (int p = s + 1; p <= h; p++) {
                    int q = m_strip(s, p);
                    if (m_ink(s, q) + m_dots_width(m_dots_style(s, q)) <= m_room()) t = q;
                }
                int style = m_dots_style(s, t);
                uint32_t line_end = cut ? (uint32_t)P.len : m_at(h);
                m_line(s, h, t, style, line_end, base, top);
                TRUNCATED = 1;
                if (!wraps) e = h;
            } else {
                m_line(s, e, m_strip(s, e), -1, m_at(e), base, top);
                if (cut) TRUNCATED = 1;
            }
            top += ML[NL - 1].height;
            if (cut) {
                stop = 1;
                break;
            }
            s = e;
        }
        first = end;
    }
    int broken = NG && G[NG - 1].brk;
    if (!P.len || (broken && !stop && !(P.max_lines && NL >= (int)P.max_lines))) {
        m_line(NG, NG, NG, -1, (uint32_t)P.len, P.direction == TXT_DIR_RTL, top);
    }
    /* alignment */
    int widest = 0;
    for (int i = 0; i < NL; i++)
        if (ML[i].width > widest) widest = ML[i].width;
    int box = P.width != TXT_NO_WIDTH ? P.width : widest;
    for (int i = 0; i < NL; i++) {
        mline *l = &ML[i];
        int free = box - l->width, x = l->rtl ? free : 0;
        if (free >= 0 && P.align == TXT_ALIGN_END) x = l->rtl ? 0 : free;
        if (free >= 0 && P.align == TXT_ALIGN_CENTRE) x = free / 2;
        l->x = x;
        for (int k = 0; k < l->n; k++) l->g[k].x += x;
    }
}

/* ---- the comparisons ---- */

static const char *why;
static char WHY[256];
#define DIFFER(...) do { snprintf(WHY, sizeof WHY, __VA_ARGS__); why = WHY; return 0; } while (0)

static int same_layout(const txt_layout *l) {
    if ((int)l->nlines != NL) DIFFER("%u lines, want %d", l->nlines, NL);
    if (l->truncated != TRUNCATED) DIFFER("truncated %d, want %d", l->truncated, TRUNCATED);
    for (int i = 0; i < NL; i++) {
        const txt_line *a = &l->lines[i];
        const mline *b = &ML[i];
        if (a->start != b->start || a->end != b->end || a->content != b->content || a->width != b->width ||
            a->x != b->x || a->top != b->top || a->height != b->height || a->baseline != b->baseline ||
            a->ellipsis != b->ellipsis || a->rtl != b->rtl)
            DIFFER("line %d: %u-%u/%u w%d x%d top%d h%d b%d e%d r%d, want %u-%u/%u w%d x%d top%d h%d b%d e%d r%d", i,
                   a->start, a->end, a->content, a->width, a->x, a->top, a->height, a->baseline, a->ellipsis, a->rtl,
                   b->start, b->end, b->content, b->width, b->x, b->top, b->height, b->baseline, b->ellipsis, b->rtl);
        uint32_t g = a->nruns ? l->runs[a->first_run].first_glyph : 0, gend = g;
        for (uint32_t k = a->first_run; k < a->first_run + a->nruns; k++) gend += l->runs[k].nglyphs;
        for (int k = 0; k < b->n; k++) {
            uint32_t glyph[MAXT];
            int adv[MAXT], n = m_glyphs(&b->g[k], glyph, adv), x = b->g[k].x;
            if (b->g[k].dots) n = 1, glyph[0] = (uint32_t)lf_glyph(&SET[0], 0x2026), adv[0] = b->g[k].width;
            for (int j = 0; j < n; j++, g++) {
                if (g >= gend) DIFFER("line %d: too few glyphs", i);
                const txt_placed *p = &l->glyphs[g];
                if (p->glyph != glyph[j] || p->cluster != b->g[k].at || p->x != x || p->y != b->baseline)
                    DIFFER("line %d glyph %d: %u@%u %d,%d, want %u@%u %d,%d", i, k, p->glyph, p->cluster, p->x, p->y,
                           glyph[j], b->g[k].at, x, b->baseline);
                x += adv[j];
            }
        }
        if (g != gend) DIFFER("line %d: %u glyphs too many", i, gend - g);
    }
    return 1;
}

/* The model's line with byte `at`, and its grapheme there (-1: none). */
static int m_line_of(uint32_t at) {
    int i = 0;
    while (i + 1 < NL && ML[i + 1].start <= at) i++;
    return i;
}
static const mg *m_box(int line, uint32_t at) {
    for (int k = 0; k < ML[line].n; k++)
        if (!ML[line].g[k].dots && ML[line].g[k].at <= at && at < ML[line].g[k].end) return &ML[line].g[k];
    return NULL;
}
static const mg *m_dots(int line) {
    for (int k = 0; k < ML[line].n; k++)
        if (ML[line].g[k].dots) return &ML[line].g[k];
    return NULL;
}
static const mg *m_last(int line) { /* the last in the text that isn't a break */
    const mg *last = NULL;
    for (int k = 0; k < ML[line].n; k++) {
        const mg *g = &ML[line].g[k];
        if (!g->dots && !g->brk && (!last || g->at > last->at)) last = g;
    }
    return last;
}
static int m_lead(const mg *g) { return g->level & 1 ? g->x + g->width : g->x; }
static int m_trail(const mg *g) { return g->level & 1 ? g->x : g->x + g->width; }

static void m_caret(uint32_t at, int upstream, int *x, int *line) {
    if (upstream && at) {
        int k = 0;
        while (k + 1 < NG && G[k + 1].at < at) k++;
        if (!G[k].brk) {
            int i = m_line_of(G[k].at);
            const mg *b = m_box(i, G[k].at);
            if (b) {
                *x = m_trail(b), *line = i;
                return;
            }
        }
    }
    int i = m_line_of(at);
    *line = i;
    const mg *b = m_box(i, at), *d = m_dots(i), *last = m_last(i);
    if (b) *x = m_lead(b);
    else if (d && at >= ML[i].content) *x = m_lead(d);
    else if (ML[i].start == P.len) *x = ML[i].x;
    else if (last) *x = m_trail(last);
    else *x = ML[i].x;
}

static void m_hit(int px, int py, uint32_t *offset, int *upstream) {
    int i = 0;
    while (i + 1 < NL && ML[i + 1].top <= py) i++;
    const mg *best = NULL;
    long distance = 0;
    for (int k = 0; k < ML[i].n; k++) {
        const mg *g = &ML[i].g[k];
        if (g->brk || g->width <= 0) continue;
        long d = px < g->x ? (long)g->x - px : px >= g->x + g->width ? (long)px - (g->x + g->width) + 1 : 0;
        if (!best || d < distance) best = g, distance = d;
    }
    *upstream = 0;
    if (!best) {
        *offset = ML[i].start;
        for (int k = 0; k < ML[i].n; k++)
            if (ML[i].g[k].brk) *offset = ML[i].g[k].at;
        return;
    }
    if (best->dots) {
        *offset = best->at;
        return;
    }
    int left = px < best->x + best->width / 2;
    if (best->level & 1) {
        if (left) *offset = best->end, *upstream = 1;
        else *offset = best->at;
    } else {
        if (left) *offset = best->at;
        else *offset = best->end, *upstream = 1;
    }
}

static size_t m_select(uint32_t from, uint32_t to, txt_box *out) {
    size_t n = 0;
    for (int i = 0; i < NL; i++) {
        const mline *l = &ML[i];
        if (l->start >= to || (i + 1 < NL && ML[i + 1].start <= from)) continue;
        int open = 0, x0 = 0, x1 = 0;
        for (int k = 0; k < l->n; k++) {
            const mg *g = &l->g[k];
            int in = g->dots ? from < l->end && to > l->content : g->at >= from && g->end <= to;
            if (!in || g->width <= 0) continue;
            if (open && g->x <= x1 && g->x + g->width >= x0) {
                if (g->x < x0) x0 = g->x;
                if (g->x + g->width > x1) x1 = g->x + g->width;
                continue;
            }
            if (open) out[n++] = (txt_box){ x0, l->top, x1 - x0, l->height };
            x0 = g->x, x1 = g->x + g->width, open = 1;
        }
        if (open) out[n++] = (txt_box){ x0, l->top, x1 - x0, l->height };
    }
    return n;
}

static int same_queries(const txt_layout *l) {
    for (int k = 0; k <= NG; k++) {
        uint32_t at = m_at(k);
        for (int up = 0; up < 2; up++) {
            txt_caret c;
            if (txt_layout_caret(l, (txt_position){ at, (uint8_t)up }, &c)) DIFFER("caret failed");
            int x, line;
            m_caret(at, up, &x, &line);
            if (c.x != x || (int)c.line != line || c.top != ML[line].top || c.height != ML[line].height)
                DIFFER("caret %u%s: %d@%u, want %d@%d", at, up ? "^" : "", c.x, c.line, x, line);
        }
    }
    int height = NL ? ML[NL - 1].top + ML[NL - 1].height : 0;
    for (int k = 0; k < 60; k++) {
        int x = (int)(t_rand64() % 40000) - 8000, y = (int)(t_rand64() % (uint64_t)(height + 2000)) - 1000;
        if (k % 2 && NL) { /* near a box's edge */
            const mline *m = &ML[t_rand64() % (uint64_t)NL];
            if (m->n) {
                const mg *g = &m->g[t_rand64() % (uint64_t)m->n];
                x = g->x + (int)(t_rand64() % 3) - 1 + (k % 4 == 1 ? g->width / 2 : 0);
                y = m->top + (int)(t_rand64() % (uint64_t)m->height);
            }
        }
        txt_position p = txt_layout_hit(l, x, y);
        uint32_t offset;
        int up;
        m_hit(x, y, &offset, &up);
        if (p.offset != offset || p.upstream != up)
            DIFFER("hit %d,%d: %u%s, want %u%s", x, y, p.offset, p.upstream ? "^" : "", offset, up ? "^" : "");
    }
    for (int k = 0; k < 12; k++) {
        uint32_t a = m_at((int)(t_rand64() % (uint64_t)(NG + 1))), b = m_at((int)(t_rand64() % (uint64_t)(NG + 1)));
        if (k == 0) a = 0, b = (uint32_t)P.len;
        static txt_box got[MAXG * 2], want[MAXG * 2];
        size_t n = txt_layout_select(l, a, b, got, MAXG * 2);
        size_t m = a == b ? 0 : m_select(a < b ? a : b, a < b ? b : a, want);
        if (n != m || memcmp(got, want, n * sizeof *got))
            DIFFER("select %u..%u: %zu boxes (first %d+%d), want %zu (first %d+%d)", a, b, n, n ? got[0].x : 0,
                   n ? got[0].w : 0, m, m ? want[0].x : 0, m ? want[0].w : 0);
    }
    return 1;
}

/* ---- random paragraphs ---- */

static const char *const TOKENS[] = {
    "a", "a", "b", "i", "m", "w", "c", "d", "A", "0", "1", " ", " ", " ", " ", "  ", "-", ".", "!", ",",
    "(", ")", ">", "\t", "\n", "\r\n", "\xe2\x80\xa8", "\x1c", "\xd7\x90", "\xd7\x91", "\xd7\x92", "\xd7\x93",
    "\xcc\x81", "\xc2\xad", "\xc2\xa0", "\xe2\x80\x8f", "\xe2\x81\xa7", "\xe2\x81\xa9", "\xe2\x80\x8b",
    "\xe4\xb8\x80", "\xe4\xba\x8c", "\xd0\xb1", "\xe2\x98\xba", "\xff", "\xe2\x80\xae", "\xe2\x80\xac",
};
#define NTOKENS (sizeof TOKENS / sizeof *TOKENS)

static void random_paragraph(void) {
    size_t len = 0;
    int n = (int)(t_rand64() % (t_rand64() % 4 ? 24 : 90));
    /* some rounds draw from a few tokens only: long words, many breaks */
    size_t few = t_rand64() % 3 ? 0 : 1 + t_rand64() % 6, pick[6];
    for (size_t i = 0; i < few; i++) pick[i] = t_rand64() % NTOKENS;
    for (int i = 0; i < n; i++) {
        const char *t = TOKENS[few ? pick[t_rand64() % few] : t_rand64() % NTOKENS];
        size_t k = strlen(t);
        if (len + k > MAXT) break;
        memcpy(TEXT + len, t, k);
        len += k;
    }
    memset(&P, 0, sizeof P);
    P.text = TEXT;
    P.len = len;
    static const int sizes[] = { 10, 20, 30 };
    for (int i = 0; i < 3; i++)
        STY[i] = (txt_style){ .font = &FONT[0], .size = (uint32_t)TXT_PX(sizes[(t_rand64() + (uint64_t)i) % 3]),
                              .colour = (uint8_t)i };
    /* now and then a big one, whose ellipsis is many letters wide */
    if (!(t_rand64() % 5)) STY[t_rand64() % 3].size = (uint32_t)TXT_PX(t_rand64() % 2 ? 100 : 200);
    if (t_rand64() % 2) STY[1] = STY[2] = STY[0];
    P.styles = STY;
    P.nstyles = 3;
    uint32_t nspans = 0;
    SPAN[nspans++] = (txt_span){ 0, (uint32_t)(t_rand64() % 3) };
    if (t_rand64() % 2)
        for (size_t at = 1 + t_rand64() % 8; at < len && nspans < 64; at += 1 + t_rand64() % 12)
            SPAN[nspans++] = (txt_span){ (uint32_t)at, (uint32_t)(t_rand64() % 3) };
    P.spans = SPAN;
    P.nspans = nspans;
    FALL[0] = &FONT[1];
    P.fallback = FALL;
    P.nfallback = 1;
    P.direction = (enum txt_dir)(t_rand64() % 3);
    switch (t_rand64() % 8) {
    case 0: P.width = TXT_NO_WIDTH; break;
    case 1: P.width = 0; break;
    case 2: P.width = (int)(t_rand64() % 800); break;
    case 3: P.width = 320 * (int)(t_rand64() % 30); break; /* whole letters */
    default: P.width = (int)(t_rand64() % 12000); break;
    }
    P.align = (txt_align)(t_rand64() % 3);
    P.wrap = t_rand64() % 4 != 0;
    P.ellipsis = t_rand64() % 3 == 0;
    P.max_lines = t_rand64() % 3 ? 0 : (uint32_t)(t_rand64() % 5);
    P.tab = t_rand64() % 2 ? 0 : (int)(100 + t_rand64() % 3000);
}

static void dump(void) {
    fprintf(stderr, "text (%zu):", P.len);
    for (size_t i = 0; i < P.len; i++) fprintf(stderr, " %02x", (unsigned char)TEXT[i]);
    fprintf(stderr, "\nwidth %d wrap %d ell %d max %u dir %d align %d tab %d\nspans:", P.width, P.wrap, P.ellipsis,
            P.max_lines, (int)P.direction, (int)P.align, P.tab);
    for (uint32_t i = 0; i < P.nspans; i++) fprintf(stderr, " %u:%u", P.spans[i].start, STY[P.spans[i].style].size / 64);
    fprintf(stderr, "\n");
}

int main(int argc, char **argv) {
    long rounds = argc > 1 ? atol(argv[1]) : 30000;
    lf_latin(&SET[0]);
    lf_hebrew(&SET[1]);
    for (int i = 0; i < 2; i++) {
        lf_build(&SET[i], 0, &BYTES[i]);
        CHECK_EQ(txt_font_open(&FONT[i], BYTES[i].b, BYTES[i].n, 0), TXT_OK);
    }
    t_rng = argc > 2 ? strtoull(argv[2], NULL, 0) | 1 : 0x7A11A6E5u;
    long lines = 0, cuts = 0, wrapped = 0;
    for (long i = 0; i < rounds && !check_failures; i++) {
        random_paragraph();
        txt_layout l;
        CHECK_EQ(txt_layout_make(&l, &P, &t_al), TXT_OK);
        model();
        why = "";
        check_count++;
        if (!same_layout(&l) || !same_queries(&l)) {
            check_failures++;
            fprintf(stderr, "round %ld: %s\n", i, why);
            dump();
        }
        lines += NL;
        cuts += TRUNCATED;
        wrapped += NL > 1;
        txt_layout_free(&l);
    }
    printf("test_text_layout_model: %ld paragraphs, %ld lines, %ld with more than one, %ld truncated\n", rounds, lines,
           wrapped, cuts);
    CHECK_DONE("test_text_layout_model");
}
