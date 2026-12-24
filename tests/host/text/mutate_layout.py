#!/usr/bin/env python3
"""Mutation checks for c2o-text's layout, hit testing, cache and drawing
(T6). Our own code.

Copies the two libraries and their tests into a scratch directory (never the
live checkout), applies one mutant at a time, rebuilds the changed object,
and runs the layout tests until one fails. A mutant that does not compile is
reported as INVALID: it proves nothing. A test that doesn't end in 120 s
counts as caught.

    nice -n 15 python3 -I tests/host/text/mutate_layout.py <scratch-dir> [filter[,filter...]]

A mutant runs when its name contains any of the filters.
"""
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
L = "user/lib/text/"
TESTS = ["test_text_layout", "test_text_layout_model", "test_text_draw", "test_text_fuzz", "test_text_bounds"]
FLAGS = ("-std=c11 -D_DEFAULT_SOURCE -O1 -g -w -fsanitize=address,undefined -fsanitize=float-cast-overflow "
         "-fno-sanitize-recover=all -ffp-contract=off -fno-math-errno -Ikernel/include -Itests/host "
         "-Iuser/lib/gfx -Itests/host/gfx -Iuser/lib/text -Itests/host/text").split()

# (name, file, old text, new text): the old text must occur exactly once.
MUTANTS = [
    # ---- layout.c: numbers, characters, scripts ----
    ("round-half", "layout.c", "return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b);", "return a / b;"),
    ("sat-low", "layout.c", "v < -TXT_COORD_MAX ? -TXT_COORD_MAX : (int32_t)v;", "(int32_t)v;"),
    ("hang-nbsp", "layout.c", "cp >= 0x2000 && cp <= 0x200A && cp != 0x2007", "cp >= 0x2000 && cp <= 0x200A"),
    ("hang-no-tab", "layout.c", "return cp == 0x20 || cp == 0x09 ||", "return cp == 0x20 ||"),
    ("script-none", "layout.c", "        if (cp <= r[i].to) return r[i].script;", "        if (cp <= r[i].to) return 0;"),
    # ---- faces ----
    ("ascent-floor", "layout.c", "f->ascent = sat((asc * st->size + em - 1) / em * 64);", "f->ascent = sat((asc * st->size) / em * 64);"),
    ("descent-floor", "layout.c", "f->descent = sat((desc * st->size + em - 1) / em * 64);", "f->descent = sat((desc * st->size) / em * 64);"),
    ("opsz-ignored", "layout.c", "float optical = st->optical ? (float)st->optical : (float)st->size / 64.0f;", "float optical = 14.0f;"),
    ("style-at-next", "layout.c", "        if (c->p->spans[mid].start <= at) lo = mid;", "        if (c->p->spans[mid].start < at) lo = mid;"),
    # ---- shaping and items ----
    ("shape-no-grow", "layout.c", "        need = *n;\n    }", "        return TXT_ELIMIT;\n    }"),
    ("cover-first-only", "layout.c", "        if (covers(c, chain_font(c, style, k), at, end)) return (int)k;", "        if (covers(c, chain_font(c, style, k), at, at + 1)) return (int)k;"),
    ("fallback-order", "layout.c", "    for (uint32_t k = 0; k < c->chain; k++)\n        if (txt_glyph_index(chain_font(c, style, k), first)) return (int)k;", ""),
    ("ignorable-splits", "layout.c", "                face = last->face; /* what shows nothing doesn't split a piece */", "                face = face;"),
    ("item-ignores-level", "layout.c", "last->level == level && (!script", "(!script"),
    ("item-ignores-face", "layout.c", "last->kind == TXT_RUN_TEXT && last->face == face &&", "last->kind == TXT_RUN_TEXT &&"),
    ("item-no-limit", "layout.c", "last->end - last->start < 2 * TXT_ITEM_BYTES &&", "1 &&"),
    ("estimate-first-gets-all", "layout.c", "                c->adv[g] = sat(width * (k + 1) / count - width * k / count);\n                k++;", "                c->adv[g] = k ? 0 : sat(width);\n                k++;"),
    # ---- line ends ----
    ("tab-stop-exact", "layout.c", "int64_t next = pen / c->tab + 1,", "int64_t next = (pen + c->tab - 1) / c->tab,"),
    ("tab-no-minimum", "layout.c", "least = (pen + c->tab_min + c->tab - 1) / c->tab;", "least = 0;"),
    ("tab-minimum-floor", "layout.c", "least = (pen + c->tab_min + c->tab - 1) / c->tab;", "least = (pen + c->tab_min) / c->tab;"),
    ("scan-hang-counts", "layout.c", "            if (!hanging(cp_at(c, p))) ink = pen;", "            ink = pen;"),
    ("scan-strict", "layout.c", "        if (ink > avail) break;\n        fit_cluster = p;", "        if (ink >= avail) break;\n        fit_cluster = p;"),
    ("scan-no-words", "layout.c", "        if (words && (c->brk[p] == TXT_BREAK_MAY || p == h)) fit = p;", ""),
    ("no-slack", "layout.c", "#define SLACK 64 ", "#define SLACK 0 "),
    ("forced-one-cluster", "layout.c", "        else if (c->adv[end] || pen != width) break;", "        else break;"),
    ("forced-takes-zero-width-after-space", "layout.c", "        else if (c->adv[end] || pen != width) break;", "        else if (c->adv[end]) break;"),
    ("forced-tab-free", "layout.c", "        if (c->text[end] == '\\t') pen = next_stop(c, pen);\n        else if", "        if"),
    ("shorter-no-width", "layout.c", "    while (end > s && removed <= 0) {", "    if (end > s) {"),
    ("shorter-tab", "layout.c", "            removed += c->adv[from] + (c->text[from] == '\\t');", "            removed += c->adv[from];"),
    ("shorter-no-word", "layout.c", "        if (c->brk[q] == TXT_BREAK_MAY && gstart(c, q)) return q;\n    return end;", "        ;\n    return end;"),
    ("no-backoff", "layout.c", "k < TXT_MAX_BACKOFF && again(c); k++", "k < 0 && again(c); k++"),
    ("backoff-no-forced", "layout.c", "            if (!q) q = forced(c, s, h); /* one cluster too wide by less than the slack */\n            if (q == end) break;", "            if (!q) break;"),
    ("no-budget", "layout.c", "return c->line_bytes <= 2 * (uint64_t)c->l->len + 4096; }", "return 1; }"),
    ("content-keeps-spaces", "layout.c", "        if (!hanging(cp_at(c, g))) break;\n        end = g;", "        break;"),
    # ---- making lines ----
    ("glyph-limit-none", "layout.c", "    if ((uint64_t)l->nglyphs + n > (uint64_t)TXT_MAX_GROWTH * l->len + TXT_GROWTH_SLACK) return TXT_ELIMIT;\n", ""),
    ("x-offset-dropped", "layout.c", "                sat((int64_t)pen + to_px(g->x_offset, f->size, upem)), -to_px", "                pen, -to_px"),
    ("y-offset-up", "layout.c", "-to_px(g->y_offset, f->size, upem) };\n            cum", "to_px(g->y_offset, f->size, upem) };\n            cum"),
    ("items-ltr-order", "layout.c", "const item *it = &c->items[level & 1 ? last - 1 - k : lo + k];", "const item *it = &c->items[lo + k];"),
    ("run-mid-cluster", "layout.c", "uint32_t a = gceil(c, c->bidi[i].start, end), b = gceil(c, c->bidi[i].end, end);", "uint32_t a = c->bidi[i].start, b = umin(c->bidi[i].end, end);"),
    ("dots-wrong-side", "layout.c", "    if (d && c->base) e = add_dots(c, d, dface, t);\n    if (!e) e = body(c, s, d ? t : end);\n    if (!e && d && !c->base) e = add_dots(c, d, dface, t);", "    if (d && !c->base) e = add_dots(c, d, dface, t);\n    if (!e) e = body(c, s, d ? t : end);\n    if (!e && d && c->base) e = add_dots(c, d, dface, t);"),
    ("tabs-from-left", "layout.c", "txt_run *r = &l->runs[first + (c->base ? nruns - 1 - k : k)];", "txt_run *r = &l->runs[first + k];"),
    ("hang-not-taken", "layout.c", "    *ink = total - hang;", "    *ink = total;"),
    ("hang-tab-kept", "layout.c", "        if (r->kind == TXT_RUN_TAB) hang += r->width;\n", ""),
    ("gap-below", "layout.c", "    ln->baseline = sat((int64_t)ln->top + gap / 2 / 64 * 64 + asc);", "    ln->baseline = sat((int64_t)ln->top + asc);"),
    ("height-no-gap", "layout.c", "l->height, 0, sat((int64_t)asc + desc + gap),", "l->height, 0, sat((int64_t)asc + desc),"),
    ("rtl-hang-right", "layout.c", "    int64_t x = c->base ? -hang : 0;", "    int64_t x = 0;"),
    # ---- ellipsis ----
    ("dots-three", "layout.c", "        if (txt_glyph_index(chain_font(c, style, k), 0x2026)) text = one;", "        if (txt_glyph_index(chain_font(c, style, k), 0x2025)) text = one;"),
    ("dots-one-glyph", "layout.c", "    out->n = (uint8_t)(n < DOTS_MAX ? n : DOTS_MAX);", "    out->n = 1;"),
    ("cut-ignores-dots", "layout.c", "if (pen <= avail - width + SLACK) *cut = g;", "if (pen <= avail + SLACK) *cut = g;"),
    ("cut-by-words", "layout.c", "if (pen <= avail - width + SLACK) *cut = g;", "if (pen <= avail - width + SLACK && (c->brk[g] == TXT_BREAK_MAY || g == h)) *cut = g;"),
    ("cut-keeps-space", "layout.c", "if (hanging(cp_at(c, p))) continue; /* no line ends after it */", ""),
    ("cut-scan-start-style", "layout.c", "uint32_t now = style_at(c, c->p0 + styled);", "uint32_t now = style_at(c, c->p0 + s);"),
    ("cut-scan-any-cluster", "layout.c", "        if (c->adv[p]) styled = p;\n", "        styled = p;\n"),
    ("cut-scan-first-misfit", "layout.c", "        if (pen > avail + SLACK) break;\n", "        if (pen > avail + SLACK || (style != UINT32_MAX && pen > avail - width + SLACK)) break;\n"),
    ("cut-scan-tab-free", "layout.c", "        if (c->text[p] == '\\t')\n            pen = next_stop(c, pen);\n        else\n            for", "        if (c->text[p] != '\\t')\n            for"),
    ("cut-no-width-keeps-space", "layout.c", "else cut = content_end(c, s, h);", "else cut = h;"),
    ("cut-no-shorten", "layout.c", "        if (e || ink <= avail || cut == s || k == TXT_MAX_BACKOFF || !again(c)) break;", "        break;"),
    ("cut-style-first", "layout.c", "e = ellipsis_for(c, style_at(c, c->p0 + dots_at(c, s, cut)), &d, &face);", "e = ellipsis_for(c, style_at(c, c->p0 + s), &d, &face);"),
    ("cut-style-any-width", "layout.c", "if (c->adv[cut]) return cut;", "return cut;"),
    ("cut-not-truncated", "layout.c", "    c->l->truncated = 1;\n    return e;", "    return e;"),
    # ---- lines of a paragraph ----
    ("max-lines-one-more", "layout.c", "int last = p->max_lines && l->nlines + 1 == p->max_lines;", "int last = p->max_lines && l->nlines == p->max_lines;"),
    ("wrap-ignored", "layout.c", "int wraps = p->wrap && p->width != TXT_NO_WIDTH;", "int wraps = p->width != TXT_NO_WIDTH;"),
    ("nowrap-no-ellipsis", "layout.c", "if (p->ellipsis && (cut || (!wraps && ink > avail))) {", "if (p->ellipsis && cut) {"),
    ("cut-line-end", "layout.c", "            if (cut) l->lines[l->nlines - 1].end = (uint32_t)l->len;\n", ""),
    ("cut-no-truncated", "layout.c", "        } else if (cut) {\n            l->truncated = 1;\n        }", "        }"),
    ("ink-reading-free", "layout.c", "    c->read_left -= decoded < c->read_left ? decoded : c->read_left;\n", ""),
    ("ink-reading-unchecked", "layout.c", "if (!c->ink_left || !c->read_left) return 0;", "if (!c->ink_left) return 0;"),
    ("decoded-no-points", "font.c", "    if (e) return e;\n    o->decoded += n;\n", "    if (e) return e;\n"),
    ("decoded-no-contours", "font.c", "    o->decoded += contours;\n", ""),
    ("decoded-failure-free", "font.c", "if (o.decoded + o.components > 1) *decoded", "if (!e && o.decoded + o.components > 1) *decoded"),
    ("draw-reading-free", "draw.c", "c->points = !e && c->path.npts > decoded ? c->path.npts : decoded;", "c->points = e ? 0 : c->path.npts;"),
    ("draw-path-free", "draw.c", "c->points = !e && c->path.npts > decoded ? c->path.npts : decoded;", "c->points = decoded;"),
    # ---- the whole text ----
    ("check-span-order", "layout.c", "(i ? p->spans[i].start <= p->spans[i - 1].start : p->spans[i].start != 0))", "(i ? 0 : p->spans[i].start != 0))"),
    ("check-size", "layout.c", "if (!s->font || !s->size || s->size > TXT_MAX_SIZE ||", "if (!s->font || !s->size ||"),
    ("check-width", "layout.c", "(p->width < 0 || p->width > TXT_MAX_WIDTH)", "p->width < 0"),
    ("check-text-limit", "layout.c", "return p->len > TXT_MAX_TEXT ? TXT_ELIMIT : TXT_OK;", "return TXT_OK;"),
    ("tab-default", "layout.c", "c->tab = p->tab ? p->tab : 8 * space;", "c->tab = p->tab ? p->tab : 4 * space;"),
    ("levels-per-byte", "layout.c", "                if (!gstart(c, i)) c->levels[i] = c->levels[i - 1];", "                ;"),
    ("no-last-empty-line", "layout.c", "    if (!len || (broken && !stop", "    if (!len || (0 && broken && !stop"),
    ("empty-line-style", "layout.c", "if (at >= l->len && l->len) at = l->len - 1;", ";"),
    ("height-own-style", "layout.c", "int32_t asc = own->ascent, desc = own->descent, gap = own->gap;", "int32_t asc = 0, desc = 0, gap = 0; (void)own;"),
    ("align-overflow", "layout.c", "        if (free >= 0 && c->p->align == TXT_ALIGN_END) x = ln->rtl ? 0 : free;", "        if (c->p->align == TXT_ALIGN_END) x = ln->rtl ? 0 : free;"),
    ("align-centre", "layout.c", "x = free / 2;", "x = free;"),
    ("align-no-rtl", "layout.c", "int64_t free = box - ln->width, x = ln->rtl ? free : 0;", "int64_t free = box - ln->width, x = 0;"),
    ("free-plans", "layout.c", "        for (uint32_t i = 0; i < l->nfaces * NSCRIPTS * 2; i++) put(al, c.plans[i]);", ""),
    # ---- hit.c ----
    ("share-ignorable", "hit.c", "uint32_t shows = (uint32_t)txt_gstart(l->shows, g);\n        if", "uint32_t shows = 1;\n        if"),
    ("share-rtl-as-ltr", "hit.c", "box bx = { g, gnext(l, g, to), r->level & 1 ? x1 - b : x0 + a, r->level & 1 ? x1 - a : x0 + b, r };", "box bx = { g, gnext(l, g, to), x0 + a, x0 + b, r };"),
    ("edge-unclamped", "hit.c", "return v > TXT_COORD_MAX ? TXT_COORD_MAX : v < -TXT_COORD_MAX ? -TXT_COORD_MAX : (int32_t)v;", "return (int32_t)v;"),
    ("boxes-rtl-groups", "hit.c", "uint32_t cluster = g[rtl ? n - 1 - i : i].cluster, j = i;", "uint32_t cluster = g[i].cluster, j = i;"),
    ("hit-takes-break", "hit.c", "if (b->run->kind == TXT_RUN_BREAK || b->x1 <= b->x0) return;", "if (b->x1 < b->x0) return;"),
    ("hit-half", "hit.c", "int left = x < b->x0 + (b->x1 - b->x0) / 2;", "int left = x < b->x0;"),
    ("hit-rtl-sides", "hit.c", "if (b->run->level & 1) return left ?", "if (0) return left ?"),
    ("hit-line-bound", "hit.c", "        if (l->lines[mid].top <= y) lo = mid;", "        if (l->lines[mid].top < y) lo = mid;"),
    ("caret-upstream-ignored", "hit.c", "    if (pos.upstream && at) { /* after the character before */", "    if (0) {"),
    ("caret-after-break", "hit.c", "if (!txt_gstart(l->breaks, before)) {", "{"),
    ("caret-mid-cluster", "hit.c", "    while (at && at < l->len && !txt_gstart(l->graphemes, at)) at--;\n", ""),
    ("caret-hidden", "hit.c", "else if (f.dots && at >= ln->content) set_caret(l, i, leading(&f.ellipsis), out);", "else if (0) ;"),
    ("caret-empty-line", "hit.c", "else set_caret(l, i, ln->x, out);                                                 /* an empty line */", "else set_caret(l, i, 0, out);"),
    ("select-part", "hit.c", ": b->g0 >= s->from && b->g1 <= s->to;", ": b->g0 < s->to && b->g1 > s->from;"),
    ("select-no-merge", "hit.c", "if (open && s.lo <= x1 && s.hi >= x0) {", "if (open && s.lo < x1 && s.hi > x0) {"),
    ("select-no-swap", "hit.c", "    if (from > to) {\n        uint32_t t = from;", "    if (0) {\n        uint32_t t = from;"),
    ("select-mid-cluster", "hit.c", "    while (from && !txt_gstart(l->graphemes, from)) from--;\n    while (to < l->len && !txt_gstart(l->graphemes, to)) to++;\n", ""),
    # ---- draw.c: the cache ----
    ("hash-no-quarter", "draw.c", " || e->quarter != quarter) return 0;", ") return 0;"),
    ("key-no-instance", "draw.c", "        if (e->in.coord[i] != f->in.coord[i]) return 0;", "        ;"),
    ("key-no-size", "draw.c", "e->size != f->size || ", ""),
    ("hit-not-newest", "draw.c", "            unlink_lru(c, e);\n            push_newest(c, e);\n            return e;", "            return e;"),
    ("hit-not-pinned", "draw.c", "            e->draw = c->draw;\n            unlink_lru", "            unlink_lru"),
    ("evict-pinned", "draw.c", "while (c->bytes + cost > c->limit && c->oldest && c->oldest->draw != c->draw) {", "while (c->bytes + cost > c->limit && c->oldest) {"),
    ("limit-exceeded", "draw.c", "    if (c->bytes + cost > c->limit) return NULL;\n    entry *e", "    entry *e"),
    ("drop-keeps-bytes", "draw.c", "    c->bytes -= txt_cache_cost(e->width, e->height);\n", ""),
    ("unlink-tail", "draw.c", "    else c->oldest = e->newer;", "    else ;"),
    ("bounds-floor", "draw.c", "    r->w = (int32_t)gfx_ceilf(x1) - r->x;", "    r->w = (int32_t)gfx_floorf(x1) - r->x;"),
    ("side-limit", "draw.c", "r.w > TXT_CACHE_SIDE || r.h > TXT_CACHE_SIDE", "r.w > 4 * TXT_CACHE_SIDE"),
    ("scratch-not-cleared", "draw.c", "    for (int32_t y = 0; y < r.h; y++) __builtin_memset(c->scratch + (size_t)y * TXT_CACHE_SIDE, 0, (size_t)r.w);\n", ""),
    ("error-forgotten", "draw.c", "    n->error = (int8_t)e;\n", ""),
    # ---- draw.c: drawing ----
    ("quarter-dropped", "draw.c", "(float)quarter / 4.0f, 0.0f", "0.0f, 0.0f"),
    ("y-truncated", "draw.c", "y = floor_div(py + 32, 64);", "y = floor_div(py, 64);"),
    ("x-truncated", "draw.c", "int64_t quarters = floor_div(px + 8, 16)", "int64_t quarters = floor_div(px, 16)"),
    ("cull-tight", "draw.c", "int64_t left = (int64_t)clip.x * 64 - 64, right = ((int64_t)clip.x + clip.w) * 64 + 64;\n    int64_t top = (int64_t)clip.y * 64 - 64, bottom = ((int64_t)clip.y + clip.h) * 64 + 64;", "int64_t left = (int64_t)clip.x * 64, right = ((int64_t)clip.x + clip.w) * 64;\n    int64_t top = (int64_t)clip.y * 64, bottom = ((int64_t)clip.y + clip.h) * 64;"),
    ("cull-lines", "draw.c", "(int64_t)y + r->ink_y1 <= top || (int64_t)y + r->ink_y0 >= bottom)", "(int64_t)y + r->ink_y0 <= top || (int64_t)y + r->ink_y1 >= bottom)"),
    ("no-raster-limit", "draw.c", "if (s->rasters >= TXT_DRAW_MAX_RASTERS || ", "if ("),
    ("no-area-limit", "draw.c", "if (s->area <= TXT_DRAW_MAX_AREA) return 1;", "return 1;"),
    ("no-piece-points-limit", "draw.c", "if (s->points > TXT_DRAW_MAX_POINTS) {", "if (0) {"),
    ("matrix-not-restored", "draw.c", "    gfx_set_matrix(canvas, matrix);\n", ""),
    ("colour-unchecked", "draw.c", "        if (l->faces[l->runs[i].face].colour >= ncolours) return TXT_EINVAL;", "        ;"),
]


def sh(cmd, cwd, timeout=600):
    try:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None, b"timeout"
    return r.returncode, r.stdout + r.stderr


def sources(scratch):
    s = sorted(glob.glob(os.path.join(scratch, "user/lib/text/*.c")) +
               glob.glob(os.path.join(scratch, "user/lib/gfx/*.c")))
    return [os.path.relpath(p, scratch) for p in s]


def obj(rel):
    return "obj/" + rel.replace("/", "_")[:-2] + ".o"


def setup(scratch):
    if os.path.exists(scratch):
        shutil.rmtree(scratch)
    for d in ("user/lib/text", "user/lib/gfx", "tests/host/text", "tests/host/gfx", "kernel/include"):
        shutil.copytree(os.path.join(ROOT, d), os.path.join(scratch, d))
    shutil.copy(os.path.join(ROOT, "tests/host/check.h"), os.path.join(scratch, "tests/host/check.h"))
    os.makedirs(os.path.join(scratch, "obj"))
    for rel in sources(scratch) + ["tests/host/text/%s.c" % t for t in TESTS]:
        code, out = sh(["clang"] + FLAGS + ["-c", rel, "-o", obj(rel)], scratch)
        if code:
            sys.exit("setup: %s does not compile: %s" % (rel, out.decode(errors="replace")[-2000:]))


def run(scratch, changed):
    """"INVALID", "survived" or "caught by NAME" for the tree as it is."""
    if changed:
        code, _ = sh(["clang"] + FLAGS + ["-c", changed, "-o", "obj/mutant.o"], scratch)
        if code:
            return "INVALID"
    lib = ["obj/mutant.o" if rel == changed else obj(rel) for rel in sources(scratch)]
    for t in TESTS:
        code, out = sh(["clang", "-fsanitize=address,undefined", obj("tests/host/text/%s.c" % t)] + lib +
                       ["-o", "obj/t"], scratch)
        if code:
            return "INVALID"
        code, out = sh(["./obj/t"], scratch, timeout=120)
        if code != 0:
            return "caught by " + t
    return "survived"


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
    base = run(scratch, None)
    if base != "survived":
        print("baseline not green:", base)
        return 1
    results = {}
    for name, rel, old, new in MUTANTS:
        if only and not any(f in name for f in only):
            continue
        rel = L + rel
        path = os.path.join(scratch, rel)
        text = open(path).read()
        if text.count(old) != 1:
            results[name] = "NOT-FOUND"
            print("%-36s NOT-FOUND (%d)" % (name, text.count(old)), flush=True)
            continue
        open(path, "w").write(text.replace(old, new))
        r = run(scratch, rel)
        open(path, "w").write(text)
        results[name] = r
        print("%-36s %s" % (name, r), flush=True)
    caught = sum(1 for r in results.values() if r.startswith("caught"))
    print("%d/%d caught; survived: %s; invalid or not found: %s" % (
        caught, len(results), ", ".join(n for n, r in results.items() if r == "survived"),
        ", ".join(n for n, r in results.items() if r in ("INVALID", "NOT-FOUND"))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
