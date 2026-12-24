#!/usr/bin/env python3
"""Mutation checks for the window server's pure parts, the program library and
the heap (G9.1).

  mutate.py SCRATCH_COPY [NAME-REGEX]

SCRATCH_COPY is a copy of the tree without .git (never the live checkout). Each
mutant changes one place in one file; the host test that should catch it is
built with ASan and UBSan and run. One that doesn't build proves nothing and is
reported as such. Three at a time; run it with `nice -n 15`.
Our own code; standard library only.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

SES = "user/winserver/session.c"
OUT = "user/winserver/outq.c"
SCN = "user/winserver/scene.c"
CMP = "user/winserver/compose.c"
MAIN = "user/winserver/main.c"
SEAT = "user/winserver/seat.c"
HDR = "user/winserver/ws.h"
CLI = "user/lib/win/win_client.c"
HEAP = "user/lib/heap.c"
W, C, H = ("test_ws",), ("test_win_client",), ("test_heap",)
S = ("test_ws_session", "test_ws")             # the second only if the first misses it
R = ("test_ws_session random",)                # its random test alone has to catch it
SRC = ["tests/host/g9/fake.c", MAIN, SES, OUT, SCN, CMP, SEAT, "user/lib/win/win_codec.c", CLI, HEAP, "user/winhello_core.c"]    # a new part: here too

# name, file, old, new, test. Three can't be caught and say why.
MUTANTS = [
    # ---- outq.c ----
    ("o-dropfds", OUT, "for (uint32_t i = 0; i < o->nfds; i++) w->sys->close(w->sys->u, o->fds[i]);", "", W),
    ("o-retry-early", OUT, "if (!o->w.len || w->now < o->retry) return;", "if (!o->w.len) return;", W),
    ("o-retry-stays", OUT, "    o->retry = 0;\n", "", W),
    ("o-sent-twice", OUT, "case WS_OK: win_writer_reset(&o->w); break;", "case WS_OK: break;", W),
    ("o-no-retry", OUT, "case WS_NOMEM: o->retry = w->now + WS_RETRY_NS; break;", "case WS_NOMEM: break;", W),
    ("o-gone-kept", OUT, "    default: c->over = 1;\n", "    default: break;\n", W),
    ("o-full-first", OUT, "    if (r == WIN_C_FULL) {\n", "    if (0) {\n", W),
    ("o-full-stays", OUT, "w->sys->close(w->sys->u, fd);\n    c->over = 1;", "w->sys->close(w->sys->u, fd);", W),
    ("o-fd-leak", OUT, "    if (fd >= 0) w->sys->close(w->sys->u, fd);\n", "", S),
    ("o-waits", OUT, "return c->out.w.len && !c->out.retry;", "return c->out.w.len != 0;", W),
    ("o-waits-never", OUT, "return c->out.w.len && !c->out.retry;", "return 0;", W),
    ("o-deadline", OUT, "return c->out.retry ? c->out.retry : WS_NEVER;", "return WS_NEVER;", W),
    # ---- session.c: ids, slots, room ----
    ("s-fail-goes-on", SES, "why, length(why), -1);\n    c->reading = 0;\n    c->over = 1;\n", "why, length(why), -1);\n    c->reading = 0;\n", S),
    ("s-fail-code", SES, "struct win_fatal f = { .code = code, .op = op, .id = id };", "struct win_fatal f = { .code = code, .op = op };", W),
    ("s-refuse", SES, "if (win_put(&o, WIN_FATAL, &f, &p, 1, 0, 0) == WIN_C_OK)", "if (0)", W),
    ("i-at-lo", SES, "if (t->ref[mid].id < id) lo = mid + 1;", "if (t->ref[mid].id <= id) lo = mid + 1;", S),
    ("i-find-near", SES, "return i < t->n && t->ref[i].id == id ? t->ref[i].slot : NONE;", "return i < t->n ? t->ref[i].slot : NONE;", S),
    ("i-find-end", SES, "return i < t->n && t->ref[i].id == id ? t->ref[i].slot : NONE;", "return t->ref[i].id == id ? t->ref[i].slot : NONE;", S),
    ("i-drop-one", SES, "for (t->n--; i < t->n; i++) t->ref[i] = t->ref[i + 1];", "for (t->n--; i + 1 < t->n; i++) t->ref[i] = t->ref[i + 1];", S),
    ("i-drop-swap", SES, "for (t->n--; i < t->n; i++) t->ref[i] = t->ref[i + 1];", "t->ref[i] = t->ref[--t->n];", S),
    ("i-again", SES, "    if (id <= t->last) {", "    if (ids_find(t, id) != NONE) {", S),
    ("i-again-last", SES, "    if (id <= t->last) {", "    if (id < t->last) {", S),
    ("i-max", SES, "ids_held(t) == t->max) {", "ids_held(t) + 1 == t->max) {", S),
    ("i-max-none", SES, "    if (ids_held(t) == t->max) {", "    if (0) {", S),
    ("i-max-made", SES, "    if (ids_held(t) == t->max) {", "    if (t->made == t->max) {", S),
    ("i-max-ids", SES, "    if (ids_held(t) == t->max) {", "    if (t->n == t->max) {", S),
    ("i-held", HDR, "return (uint32_t)t->made - t->nfree;", "return t->n;", S),
    ("i-no-reuse", SES, "uint32_t slot = t->nfree ? t->free[--t->nfree] : t->made++;", "uint32_t slot = t->made++;", S),
    ("i-last", SES, "    t->last = id;\n", "", S),
    ("i-never-made", SES, "if (slot == NONE && id > t->last) session_fail", "if (0) session_fail", S),
    ("i-gone-fatal", SES, "if (slot == NONE && id > t->last) session_fail", "if (slot == NONE) session_fail", S),
    ("k-leak", SES, "    heap_free(*at, &c->room);\n", "", S),
    ("k-no-room", SES, "    if (n && !(p = heap_alloc(n, &c->room))) {", "    if (n && !(p = heap_alloc(n, &c->room)) && 0) {", S),
    ("k-over", SES, "heap_init(&c->room, (uint8_t *)c + used, WS_CLIENT_BYTES - used);", "heap_init(&c->room, (uint8_t *)c + used, WS_CLIENT_BYTES);", S),
    # ---- session.c: who has a buffer ----
    ("u-pool-early", SES, "    if (--p->uses) return;\n", "    --p->uses;\n", S),
    ("u-pool-bytes", SES, "    c->pool_bytes -= p->bytes;\n", "", S),
    ("u-pool-slot", SES, "    slot_free(&c->pools, (uint32_t)(p - c->pool));\n", "", S),
    ("u-pool-at", SES, "    p->at = 0;\n    slot_free(", "    slot_free(", S),
    ("u-none", SES, "    if (b) b->uses++;\n", "", S),
    ("u-each", SES, "if (!b || --b->uses || !b->owed) return;", "if (!b || (--b->uses, !b->owed)) return;", S),
    ("u-unasked", SES, "if (!b || --b->uses || !b->owed) return;", "if (!b || --b->uses) return;", S),
    ("u-twice", SES, "    b->owed = 0;\n", "", S),
    ("u-dying", SES, "if (b == c->dying || c->over) return;", "if (c->over) return;", S),
    # It is told of its buffers, but it is over: nobody reads that.
    ("u-over", SES, "if (b == c->dying || c->over) return;", "if (b == c->dying) return;", S),
    # ---- session.c: the tree and the end of things ----
    ("t-last", SES, "    else parent->child = s;\n    parent->last = s;\n", "    else parent->child = s;\n", S),
    ("t-unlink-prev", SES, "if (s->sibling) s->sibling->prev = s->prev;", "if (s->sibling) ;", S),
    ("t-unlink-last", SES, "    else p->last = s->prev;\n", "", S),
    ("t-unlink-first", SES, "    else p->child = s->sibling;\n", "", S),
    ("t-unlink-parent", SES, "    s->parent = s->prev = s->sibling = 0;\n", "    s->prev = s->sibling = 0;\n", S),
    ("t-before-prev", SES, "    next->prev = s;\n", "", S),
    ("t-before-first", SES, "    if (s->prev) s->prev->sibling = s;\n    else parent->child = s;\n    next->prev", "    if (s->prev) s->prev->sibling = s;\n    next->prev", S),
    ("t-free-id", SES, "    ids_drop(&c->surfaces, s->id);\n", "", S),
    ("t-free-slot", SES, "    slot_free(&c->surfaces, (uint32_t)(s - c->surface));\n", "", S),
    ("t-free-lists", SES, "i < sizeof lists / sizeof lists[0]; i++) heap_free", "i < 0; i++) heap_free", S),
    ("t-free-cur", SES, "    unuse(w, c, s->cur.buffer);\n", "", S),
    ("t-free-next", SES, "    unuse(w, c, s->next.buffer);\n", "", S),
    ("t-free-mask", SES, "    unuse(w, c, s->cur.glass.mask);\n", "", S),
    ("t-free-nextmask", SES, "    unuse(w, c, s->next.glass.mask);\n", "", S),
    ("t-free-cursor", SES, "    unuse(w, c, s->cursor.buffer);\n", "", S),
    ("t-doom-one", SES, "        if (c->gone == c->doomed) c->doomed = 0;\n", "        c->doomed = 0;\n", S),
    ("t-doom-owned", SES, "        if (s->role != WIN_ROLE_WINDOW) continue;\n", "        continue;\n", S),
    ("t-doom-flags", SES, "        unlink(s);\n        s->owner_flags = 0;\n", "        unlink(s);\n", S),
    ("t-off-next", SES, "    if (n->buffer == b) n->buffer = 0, unuse(w, c, b); ", "    ", S),
    ("t-off-nextmask", SES, "    if (n->glass.mask == b) n->glass.mask = 0, unuse(w, c, b);\n", "", S),
    ("t-off-cur", SES, "if (u->buffer == b) u->buffer = 0, unuse(w, c, b), what |= WS_HAS_BUFFER;", "if (u->buffer == b) u->buffer = 0, unuse(w, c, b);", S),
    ("t-off-mask", SES, "unuse(w, c, b), what |= WS_HAS_GLASS;", "unuse(w, c, b);", S),
    ("t-off-damage", SES, "        u->damage = (struct ws_rects){ .all = 1 };\n", "        u->damage = (struct ws_rects){ 0 };\n", S),
    ("t-off-damage-leak", SES, "        heap_free(u->damage.r, &c->room);\n", "", S),
    ("t-off-what", SES, "        u->what = what;\n", "", S),
    ("t-off-answer", SES, "        u->configure = 0;\n", "", S),
    ("t-off-cursor", SES, "    s->cursor.buffer = 0;\n    unuse(w, c, b);\n", "    s->cursor.buffer = 0;\n", S),
    ("t-dying-pool", SES, "    pool_unuse(w, c, b->pool);\n    slot_free", "    slot_free", S),
    ("t-dying-slot", SES, "    slot_free(&c->buffers, (uint32_t)(b - c->buffer));\n    c->dying", "    c->dying", S),
    ("t-dying-from", SES, "    c->dying_at = 0;\n", "    c->dying_at = 1;\n", S),
    ("s-unmake", SES, "        if (!c->surfaces.n) return 0;\n", "        if (c->surfaces.n < 2) return 0;\n", W),
    ("s-pools-kept", SES, "i < c->pools.made; i++)\n        if", "i + 1 < c->pools.made; i++)\n        if", W),
    ("s-pools-gone", SES, "if (c->pool[i].at) s->pool_unmap", "if (1) s->pool_unmap", S),
    ("s-state-kept", SES, "    if (c->state) s->state_free(s->u, c->state);\n", "", W),
    # ---- session.c: the connection, pools, buffers ----
    ("s-hello-twice", SES, "    if (c->hello) {", "    if (0) {", W),
    ("s-version", SES, "if (q->version_min > WIN_VERSION) {", "if (q->version_max > WIN_VERSION) {", W),
    ("s-version-any", SES, "if (q->version_min > WIN_VERSION) {", "if (0) {", W),
    ("s-activation", SES, "    c->activation = q->activation;\n", "", S),
    ("s-app", SES, "    __builtin_memcpy(c->app, rec->tail, rec->tail_len); ", "    ", S),
    ("s-poollimit", SES, "if (q->bytes > WS_MAX_POOL_BYTES - c->pool_bytes) {", "if (q->bytes + c->pool_bytes > WS_MAX_POOL_BYTES) {", W),
    ("s-poollimit-one", SES, "if (q->bytes > WS_MAX_POOL_BYTES - c->pool_bytes) {", "if (q->bytes >= WS_MAX_POOL_BYTES - c->pool_bytes) {", W),
    ("s-poolsum", SES, "    c->pool_bytes += q->bytes;\n", "", W),
    ("s-poolerr", SES, "r == WS_NOMEM ? WIN_E_MEMORY : WIN_E_FORMAT", "WIN_E_FORMAT", W),
    ("s-pool-stays", SES, "    ids_drop(&c->pools, id);\n", "", S),
    ("s-buffer-stays", SES, "    ids_drop(&c->buffers, id);\n    c->dying", "    c->dying", S),
    ("s-buffer-gone-id", SES, "        ids_drop(&c->buffers, q->id);\n", "", S),
    ("s-buffer-gone-slot", SES, "        slot_free(&c->buffers, slot);\n", "", S),
    ("s-buffer-uses", SES, "    p->uses++;\n", "", S),
    ("s-fits", SES, "if (!win_buffer_fits(q->offset, q->stride, q->h_px, p->bytes)) {", "if (!win_buffer_fits(0, q->stride, q->h_px, p->bytes)) {", W),
    ("s-fits-none", SES, "if (!win_buffer_fits(q->offset, q->stride, q->h_px, p->bytes)) {", "if (0) {", W),
    ("s-offset", SES, ".at = p->at + q->offset,", ".at = p->at,", W),
    # ---- session.c: surfaces ----
    ("s-serial", SES, "if (!++c->serial) c->serial = 1; ", "c->serial = 1; ", S),
    ("s-serial-0", SES, "if (!++c->serial) c->serial = 1; ", "++c->serial; ", S),
    ("s-configure-want", SES, ".r = s->want.r, .states = s->want.states,", ".states = s->want.states,", S),
    ("s-parent-icon", SES, "if (parent && (parent->role == WIN_ROLE_ICON || ", "if (parent && (", S),
    ("s-parent-role", SES, "|| (q->role == WIN_ROLE_WINDOW && parent->role != WIN_ROLE_WINDOW)))", "))", S),
    ("s-create-over", SES, "        if (c->over) return 0;\n", "", S),
    ("s-create-gone", SES, "if (q->parent && !parent && q->role != WIN_ROLE_WINDOW) {", "if (0) {", S),
    ("s-create-owner", SES, "if (q->parent && !parent && q->role != WIN_ROLE_WINDOW) {", "if (q->parent && !parent) {", S),
    ("s-create-gone-id", SES, "        ids_drop(&c->surfaces, q->id);\n", "", S),
    ("s-create-gone-slot", SES, "        slot_free(&c->surfaces, slot);\n", "", S),
    ("s-create-input", SES, ", .cur.input.all = 1 };", " };", S),
    ("s-create-opacity", SES, "    s->set.opacity = 65535;\n", "", S),
    ("s-attach-what", SES, "    n->what |= WS_HAS_BUFFER;\n", "", S),
    ("s-attach-first", SES, "    use(b);\n    unuse(w, c, n->buffer); ", "    unuse(w, c, n->buffer);\n    use(b); ", S),
    ("s-attach-uses", SES, "    unuse(w, c, n->buffer);                     /* one", "    /* one", S),
    ("r-add", SES, "uint32_t had = add ? to->n : 0;", "uint32_t had = 0;", S),
    ("r-add-always", SES, "uint32_t had = add ? to->n : 0;", "uint32_t had = to->n;", S),
    ("r-all-stays", SES, "(add && to->all) || ", "", S),
    ("r-max", SES, "had + q->count > WIN_MAX_RECTS;", "had + q->count >= WIN_MAX_RECTS;", S),
    ("r-max-none", SES, "had + q->count > WIN_MAX_RECTS;", "0;", S),
    ("g-format", SES, "    if (b && b->format != WIN_A8) {", "    if (0) {", S),
    ("g-uses", SES, "    unuse(w, c, g->mask);\n", "", S),
    ("p-self", SES, "if (t == s || (t != p", "if ((t != p", S),
    ("p-sibling", SES, "(t->parent != p || t->role != WIN_ROLE_SUB)", "(t->role != WIN_ROLE_SUB)", S),
    ("p-sibling-role", SES, "(t->parent != p || t->role != WIN_ROLE_SUB)", "(t->parent != p)", S),
    ("p-under", SES, "        s->under = t->under;\n", "", S),
    ("p-below", SES, "next = q->below ? t : t->sibling;", "next = t->sibling;", S),
    ("p-below-parent", SES, "        s->under = q->below != 0;\n", "        s->under = 0;\n", S),
    ("p-between", SES, "        while (next && next->under) next = next->sibling;\n", "", S),
    ("f-limit", SES, "    if (n == WIN_MAX_FRAMES) {", "    if (n == WIN_MAX_FRAMES - 1) {", S),
    ("f-limit-none", SES, "    if (n == WIN_MAX_FRAMES) {", "    if (0) {", S),
    ("f-answered", SES, "uint32_t n = s->nframes-- + s->nasked - 1;", "uint32_t n = s->nframes-- - 1;", S),
    # ---- session.c: COMMIT ----
    ("c-count", SES, "    s->commits++;\n", "", S),
    ("c-what-stays", SES, "    n->what = 0;\n", "", S),
    ("c-pending-stays", SES, "        n->buffer = 0;\n        if (u->buffer)", "        if (u->buffer)", S),
    ("c-owed", SES, "        if (u->buffer) u->buffer->owed = 1;\n", "", S),
    ("c-src-take", SES, "        u->src = n->src;\n", "", S),
    ("c-opaque", SES, "    if (u->what & WS_HAS_OPAQUE) move_rects", "    move_rects", S),
    ("c-input", SES, "    if (u->what & WS_HAS_INPUT) move_rects", "    move_rects", S),
    ("c-damage-stays", SES, "    move_rects(c, &u->damage, &n->damage);\n", "    if (n->damage.n || n->damage.all) move_rects(c, &u->damage, &n->damage);\n", S),
    ("c-rects-leak", SES, "    heap_free(to->r, &c->room);\n", "", S),
    ("c-glass-leak", SES, "        heap_free(u->glass.r, &c->room);\n", "", S),
    ("c-mask-owed", SES, "        if (u->glass.mask) u->glass.mask->owed = 1;\n", "", S),
    ("c-mask-kept", SES, "    unuse(w, c, mask);\n", "", S),
    ("c-shown-kept", SES, "    unuse(w, c, shown);\n", "", S),
    ("s-configure-0", SES, "if (!++s->configure) s->configure = 1;", "++s->configure;", S),
    ("s-configure-shared", SES, "if (!++s->configure) s->configure = 1;", "s->configure = session_serial(s->client);", S),
    ("c-answer-any", SES, "(int32_t)(q->configure - s->configure) <= 0 &&", "1 &&", R),
    ("c-answer-old", SES, "&& (int32_t)(q->configure - s->answered) >= 0 ?", "?", R),
    ("c-answer-wrap", SES, "(int32_t)(q->configure - s->configure) <= 0", "q->configure <= s->configure", S),
    ("c-tokens", SES, "s->frame[s->nframes++].commit = s->commits;", "s->nframes++;", S),
    ("c-subs-under", SES, "z -= k->role == WIN_ROLE_SUB && k->under;", ";", S),
    ("c-subs-role", SES, "        if (k->role != WIN_ROLE_SUB) continue;\n", "", S),
    ("c-subs-x", SES, "        k->x = k->next_x;\n", "", S),
    # ---- session.c: settings, requests ----
    ("w-min-max", SES, "if (t->max_w && t->max_w < t->min_w) t->max_w = t->min_w;", "", S),
    ("w-min-nomax", SES, "if (t->max_h && t->max_h < t->min_h)", "if (t->max_h < t->min_h)", S),
    ("w-max-min", SES, "if (t->max_h && t->min_h > t->max_h) t->min_h = t->max_h;", "", S),
    ("w-max-none", SES, "if (t->max_w && t->min_w > t->max_w)", "if (t->min_w > t->max_w)", S),
    ("w-all", SES, "if (q->what & WIN_SET_LEVEL) t->level", "t->level", S),
    ("w-owner-role", SES, "        if (o->role != WIN_ROLE_WINDOW) {\n            session_fail(w, c, WIN_E_ROLE, WIN_WINDOW_OWNER", "        if (0) {\n            session_fail(w, c, WIN_E_ROLE, WIN_WINDOW_OWNER", S),
    ("w-circle", SES, "for (const struct ws_surface *k = o; k; k = k->parent)", "for (const struct ws_surface *k = o; k; k = 0)", S),
    ("w-owner-flags", SES, "s->owner_flags = o ? q->flags : 0;", "s->owner_flags = q->flags;", S),
    ("w-cursor-owed", SES, "if (use(b)) b->owed = 1; ", "use(b); ", S),
    ("w-cursor-kept", SES, "    unuse(w, c, old);\n", "", S),
    ("w-title-len", SES, "        s->title_len = rec->tail_len;\n", "", S),
    ("w-areas-n", SES, "        s->nareas = f->areas.count;\n", "", S),
    ("q-role", SES, "        if (a->role && s->role != a->role) {", "        if (0) {", S),
    ("q-other-role", SES, "    if ((*o)->role == role) return 1;", "    return 1;", S),
    ("q-menu-all", SES, "if (f->id.id || a->op != WIN_MENU) {", "if (1) {", S),
    ("q-order", SES, "case WIN_WINDOW_ORDER: return other(", "case WIN_WINDOW_ORDER: return 1 + other(", S),
    ("q-order-gone", SES, "return other(w, c, f->window_order.other, WIN_ROLE_WINDOW, &ch->other);", "return other(w, c, f->window_order.other, WIN_ROLE_WINDOW, &ch->other), 1;", S),
    ("q-setting", SES, "return a->kind == WS_ASK || setting(w, c, s);", "return a->kind == WS_ASK || setting(w, c, s) || 1;", S),
    ("q-takefd", SES, "    *at = -1;\n    return fd;", "    return fd;", S),
    ("q-takefd-none", SES, "    if (!rec->nfds) return -1;\n", "", S),
    ("q-pong", SES, "c->pong = f->token.token;", "", W),
    ("q-offer-drop", SES, "        ids_drop(&c->offers, id);\n", "", S),
    ("q-offer-slot", SES, "        slot_free(&c->offers, slot);\n", "", S),
    ("q-offer-none", SES, "    if (!id) return 1;                          /* CLIP", "    /* CLIP", S),
    ("q-offer-drag", SES, "look(w, c, &c->offers, a->op, f->drag_begin.offer) != NONE &&", "", S),
    ("s-other-pid", SES, "    if (m->pid != c->pid) {", "    if (0) {", W),
    ("s-unchecked", SES, "int r = win_check_packet(&c->in);", "int r = WIN_C_OK;", W),
    ("s-before-hello", SES, "if (!c->hello && c->rec.op != WIN_HELLO) {", "if (0) {", W),
    ("s-goes-on", SES, "if (!c->reading || c->over) return 0;", "if (!c->reading) return 0;", S),
    # ---- scene.c ----
    ("d-empty", SCN, "    if (box_empty(b)) return;\n", "", W),
    ("d-x0", SCN, "if (a->x0 < b.x0) b.x0 = a->x0;", "", W),
    ("d-y0", SCN, "if (a->y0 < b.y0) b.y0 = a->y0;", "", W),
    ("d-x1", SCN, "if (a->x1 > b.x1) b.x1 = a->x1;", "", W),
    ("d-y1", SCN, "if (a->y1 > b.y1) b.y1 = a->y1;", "", W),
    ("c-unclipped", SCN, "damage_add(&s->damage, box_and(b, (struct ws_box){ 0, 0, s->w, s->h }));", "damage_add(&s->damage, b);", W),
    ("c-resize-old", SCN, "    s->damage.n = 0; ", "    ", W),
    ("c-resize-none", SCN, "    scene_damage(s, (struct ws_box){ 0, 0, w, h });\n", "", W),
    ("c-units", SCN, "(int32_t)(px_fx * WIN_FX / scale)", "(int32_t)(px_fx)", W),
    ("c-units-32", SCN, "static int32_t units(int64_t px_fx,", "static int32_t units(int32_t px_fx,", W),
    ("c-nobuffer", SCN, "    if (!c->buffer) return;\n", "", W),
    ("c-dst", SCN, "    if (!uw) {", "    if (1) {", W),
    ("c-src", SCN, "uw = units(c->src.w ? c->src.w : ", "uw = units(0 ? c->src.w : ", W),
    ("c-top-above", SCN, "    if (s->top) s->top->above = f;\n    else s->bottom = f;", "    if (s->top) s->top->above = f;\n    s->bottom = f;", W),
    ("c-top-below", SCN, "    f->below = s->top;\n", "    f->below = 0;\n", W),
    ("c-out-above", SCN, "if (f->above) f->above->below = f->below;", "if (f->above) ;", W),
    ("c-out-below", SCN, "if (f->below) f->below->above = f->above;", "if (f->below) ;", W),
    ("c-old-place", SCN, "    scene_damage(s, f->whole);                  /* where it was */\n", "", W),
    ("c-new-place", SCN, "f->at.y1 + m->bottom };\n    scene_damage(s, f->whole);\n", "f->at.y1 + m->bottom };\n", W),
    ("c-placed-again", SCN, "        f->placed = 1;\n", "", W),
    ("c-placed-empty", SCN, "if (!f->placed && w && h) {", "if (!f->placed) {", W),
    ("c-middle", SCN, "h < s->h ? (s->h - h) / 2 : 0;", "(s->h - h) / 2;", W),
    ("c-roles", SCN, "if (!f || f->role != WIN_ROLE_WINDOW) return; ", "if (!f) return; ", W),
    ("c-none", SCN, "if (!f || f->role != WIN_ROLE_WINDOW) return; ", "if (f->role != WIN_ROLE_WINDOW) return; ", S),
    ("c-hidden", SCN, "if (!w || !h || f->hidden) return;", "if (!w || !h) return;", S),
    ("c-margin", SCN, "f->at.x0 - m->left, f->at.y0 - m->top,", "f->at.x0, f->at.y0,", S),
    ("c-empty", SCN, "    f->at = f->whole = (struct ws_box){ 0 };\n", "", S),
    ("c-gone-seen", SCN, "        scene_damage(s, f->whole);\n        take_out(s, f);", "        take_out(s, f);", W),
    ("c-gone-stays", SCN, "        scene_damage(s, f->whole);\n        take_out(s, f);", "        scene_damage(s, f->whole);", W),
    # ---- compose.c ----
    ("p-alpha", CMP, "from[i] & 0xffffff;", "from[i];", W),
    ("p-mask", CMP, "if (!p || p->format == WIN_A8) return;", "if (!p) return;", W),
    ("p-none", CMP, "if (!p || p->format == WIN_A8) return;", "if (p->format == WIN_A8) return;", W),
    ("p-clip-window", CMP, "    b = box_and(b, f->at);\n", "", W),
    ("p-clip-buffer", CMP, "    b = box_and(b, (struct ws_box){ f->at.x0, f->at.y0, f->at.x0 + (int32_t)p->w - sx, f->at.y0 + (int32_t)p->h - sy });\n", "", W),
    ("p-clip-w", CMP, "f->at.x0 + (int32_t)p->w - sx,", "f->at.x0 + (int32_t)p->w,", W),
    ("p-clip-h", CMP, "f->at.y0 + (int32_t)p->h - sy }", "f->at.y0 + (int32_t)p->h }", W),
    # The loops don't run for an empty box either; the check keeps the pointers in range.
    ("p-empty", CMP, "    if (box_empty(b)) return;\n", "", W),
    ("p-row", CMP, "(y - f->at.y0 + sy) * p->stride;", "(y - f->at.y0 + sy) * p->w * 4;", W),
    ("p-stride", CMP, "copy_row(to->px + (int64_t)y * to->stride + b.x0,", "copy_row(to->px + (int64_t)y * to->w + b.x0,", W),
    ("p-black-x", CMP, "x < b.x1; x++) row[x] = 0;", "x <= b.x1; x++) row[x] = 0;", W),
    ("p-black-y", CMP, "for (int32_t y = b.y0; y < b.y1; y++) {\n        uint32_t *row", "for (int32_t y = b.y0 + 1; y < b.y1; y++) {\n        uint32_t *row", W),
    ("p-order", CMP, "f = s->bottom; f; f = f->above", "f = s->top; f; f = f->below", W),
    ("p-frame-under", CMP, "if (framed) s->frame.draw(s->frame.u, f, 0, to, part);", "", S),
    ("p-frame-box", CMP, "s->frame.draw && !box_empty(part);", "s->frame.draw != 0;", S),
    ("p-cursor", CMP, "    if (s->cursor.draw) s->cursor.draw(s->cursor.u, 0, 1, to, b);\n", "", S),
    ("p-and-y1", HDR, "if (a.y1 > b.y1) a.y1 = b.y1;", "", W),
    ("p-and-x0", HDR, "if (a.x0 < b.x0) a.x0 = b.x0;", "", W),
    # ---- main.c ----
    ("m-again-now", MAIN, "if (!d->n || w->now < w->show_after) return;", "if (!d->n) return;", W),
    ("m-stale", MAIN, "if (take_screen(w) != WS_OK) w->stop = WS_BAD;", "take_screen(w);", W),
    ("m-bad", MAIN, "    default: w->stop = WS_BAD;\n    }", "    default: break;\n    }", W),
    ("m-shown", MAIN, "        d->n = 0;\n", "", W),
    ("m-connect-gone", MAIN, "if (r == WS_GONE) w->stop = 1; ", "", W),
    ("m-connect-bytes", MAIN, "if (m->nfds == 1 && !m->len) {", "if (m->nfds == 1) {", W),
    ("m-connect-two", MAIN, "if (m->nfds == 1 && !m->len) {", "if (m->nfds && !m->len) {", W),
    ("m-connect-max", MAIN, "if (w->nclients == WS_MAX_CLIENTS)", "if (w->nclients > WS_MAX_CLIENTS)", W),
    ("m-connect-nofd", MAIN, "                m->fds[0] = -1;\n", "", W),
    ("m-fds", MAIN, "            close_fds(w);\n        }\n    }\n}\n\nstatic void end_program", "        }\n    }\n}\n\nstatic void end_program", W),
    ("m-gone", MAIN, "            if (r != WS_OK) {\n                c->over = 1;", "            if (r != WS_OK) {", W),
    # Nothing can follow a FATAL in a packet (win_codec.c), so what comes later says nothing.
    ("m-turn", MAIN, "k < WS_TURN_PACKETS && !c->over", "k < WS_TURN_PACKETS", W),
    ("m-last-words", MAIN, "    out_send(w, c);                             /* the FATAL, if it can still be told */\n", "", W),
    ("m-hole", MAIN, "    w->client[i] = w->client[--w->nclients];", "    --w->nclients;", W),
    ("m-end-order", MAIN, "for (int i = w->nclients - 1; i >= 0; i--)", "for (int i = 0; i < w->nclients; i++)", W),
    ("m-deadline-show", MAIN, "w->scene.damage.n ? w->show_after : WS_NEVER;", "WS_NEVER;", W),
    ("m-deadline-retry", MAIN, "        t = sooner(t, out_deadline(c));\n", "", W),
    ("m-deadline-over", MAIN, "        if (c->over) return 0; ", "        ", W),
    ("m-deadline-read", MAIN, "        if (c->read_after) t = sooner(t, c->read_after);\n", "", W),
    ("m-deadline-connect", MAIN, "    if (w->connect_after) t = sooner(t, w->connect_after);\n", "", W),
    ("m-room-never", MAIN, "(out_waits(c) ? WS_WRITE : 0)", "0", W),
    ("m-read-awake", MAIN, "        if (!c->read_after) it[n++]", "        it[n++]", W),
    ("m-read-early", MAIN, "        if (w->now < c->read_after) continue;\n", "", W),
    ("m-read-stays", MAIN, "        c->read_after = 0;\n", "", W),
    ("m-read-ends", MAIN, "            if (r == WS_NOMEM) {                /* the", "            if (0) {                /* the", W),
    ("m-connect-awake", MAIN, "    if (!w->connect_after) it[n++]", "    it[n++]", W),
    ("m-connect-early", MAIN, "    if (w->now < w->connect_after) return;\n", "", W),
    ("m-connect-stays", MAIN, "    w->connect_after = 0;\n", "", W),
    ("m-pressed", MAIN, "    (void)w, (void)p;\n    return 0;", "    (void)w, (void)p;\n    return 1;", S),
    ("m-configure", MAIN, "if (ch->kind == WS_NEW && ch->s->role == WIN_ROLE_WINDOW) {", "if (ch->kind == WS_NEW) {", W),
    ("m-output-size", MAIN, "(int32_t)((int64_t)d->h * WIN_FX * WIN_FX / scale) };", "(int32_t)((int64_t)d->w * WIN_FX * WIN_FX / scale) };", W),
    ("m-life", MAIN, "    if (it[0].got) w->stop = 1;\n", "", W),
    ("m-wait-bad", MAIN, "!= WS_OK) w->stop = WS_BAD;\n    if (it[0]", "== 99) w->stop = WS_BAD;\n    if (it[0]", W),
    # ---- win_client.c ----
    ("l-env-prefix", CLI, "if (*w || !*e) continue;", "if (!*e) continue;", C),
    ("l-env-empty", CLI, "if (*w || !*e) continue;", "if (*w) continue;", C),
    ("l-env-max", CLI, "return *e || fd >= C2O_FD_MAX ? -1 : fd;", "return *e ? -1 : fd;", C),
    ("l-env-rest", CLI, "return *e || fd >= C2O_FD_MAX ? -1 : fd;", "return fd >= C2O_FD_MAX ? -1 : fd;", C),
    ("l-connect-room", CLI, "    if ((r = sys_channel_create(e))) {\n        win_close(c);", "    if ((r = sys_channel_create(e))) {", C),
    ("l-connect-wait", CLI, "== C2O_EAGAIN) {\n        struct c2o_wait w", "== 12345) {\n        struct c2o_wait w", C),
    ("l-connect-fd", CLI, "        sys_close(e[1]);\n        win_close(c);", "        win_close(c);", C),
    ("l-connect-ours", CLI, "        sys_close(e[1]);\n        win_close(c);", "        sys_close(e[1]);", C),
    ("l-close-unread", CLI, "    drop_unread(c);\n    for (uint32_t", "    for (uint32_t", C),
    ("l-close-out", CLI, "    for (uint32_t i = 0; i < c->out.nfds; i++) sys_close(c->out.fds[i]);\n", "", C),
    ("l-close-state", CLI, "    if (c->state) sys_munmap(addr(c->state), sizeof *c->state);\n", "", C),
    ("l-close-twice", CLI, "    if (c->room) sys_munmap(addr(c->room), ROOM);\n    *c = (struct win_client){ .ch = -1 };", "    if (c->room) sys_munmap(addr(c->room), ROOM);", C),
    ("l-send-nomem", CLI, "    c->no_memory = r == C2O_ENOMEM;\n", "", C),
    ("l-send-full", CLI, "if (r == C2O_EAGAIN || r == C2O_ENOMEM) return 1;", "if (r == C2O_ENOMEM) return 1;", C),
    ("l-send-again", CLI, "    if (r) return WIN_LOST;\n    win_writer_reset(&c->out);\n", "    if (r) return WIN_LOST;\n", C),
    ("l-add-full", CLI, "    if (r != WIN_C_FULL) return r;\n    int s", "    if (1) return r;\n    int s", C),
    ("l-add-lost", CLI, "return s < 0 ? s : s ? WIN_C_FULL :", "return s ? WIN_C_FULL :", C),
    ("l-fatal", CLI, "    if (ev->op == WIN_FATAL) c->fatal = ev->f.fatal;\n", "", C),
    ("l-welcome-twice", CLI, "long a = c->state ? C2O_EINVAL", "long a = 0 ? C2O_EINVAL", C),
    ("l-welcome-fd", CLI, "    sys_close(ev->fds[0]);\n", "", C),
    ("l-welcome-bad", CLI, "    if (a < 0) return WIN_LOST;\n    c->state", "    if (a < 0) return 0;\n    c->state", C),
    ("l-welcome-kept", CLI, "    c->welcome = ev->f.welcome;\n", "", C),
    ("l-sender", CLI, "    c->server = from.pid;\n", "", C),
    ("l-broken", CLI, "if (r != WIN_C_END) return WIN_LOST;", "if (0) return WIN_LOST;", C),
    ("l-event-send", CLI, "int waiting = win_send(c); ", "int waiting = 0; ", C),
    ("l-event-hup", CLI, "if (r != C2O_EAGAIN || waiting == WIN_LOST) return WIN_LOST;", "if (r != C2O_EAGAIN) return 0;", C),
    ("l-event-lost", CLI, "if (r != C2O_EAGAIN || waiting == WIN_LOST) return WIN_LOST;", "if (r != C2O_EAGAIN) return WIN_LOST;", C),
    ("l-room-bytes", CLI, "bytes <= o->cap - o->len && ", "", C),
    ("l-room-records", CLI, "bytes <= o->cap - o->len && records <= WIN_PACKET_RECORDS - o->records) return 0;", "bytes <= o->cap - o->len) return 0;", C),
    ("l-room-one", CLI, "records <= WIN_PACKET_RECORDS - o->records) return 0;", "records < WIN_PACKET_RECORDS - o->records) return 0;", C),
    ("l-room-lost", CLI, "return s > 0 ? WIN_C_FULL : s;", "return s ? WIN_C_FULL : s;", C),
    ("l-pic-room", CLI, "    if (room) return room;\n", "", C),
    ("l-pic-format", CLI, "    if (format != WIN_XRGB8888 && format != WIN_ARGB8888) return WIN_E_FORMAT;\n", "", C),
    ("l-event-room", CLI, "if (waiting == 1 && !c->no_memory) w.want |= C2O_WAIT_WRITE;", "", C),
    ("l-event-spin", CLI, "if (waiting == 1 && !c->no_memory) w.want |= C2O_WAIT_WRITE;", "if (waiting == 1) w.want |= C2O_WAIT_WRITE;", C),
    ("l-event-pause", CLI, "deadline && now() + PAUSE_NS < deadline) until = now() + PAUSE_NS;", "0) until = 0;", C),
    ("l-event-late", CLI, "deadline && now() + PAUSE_NS < deadline) until", "deadline) until", C),
    ("l-event-early", CLI, "if (!r && until == deadline) return 0;", "if (!r) return 0;", C),
    ("l-pic-max", CLI, "|| h > WIN_MAX_DIM) return", ") return", C),
    ("l-pic-map", CLI, "    if (a < 0) {\n        sys_close(fd);", "    if (a < 0) {", C),
    ("l-pic-fd", CLI, "    if (r) sys_close(fd);\n    else r =", "    if (!r) r =", C),
    ("l-pic-free", CLI, "    if (r) win_picture_free(p);\n", "", C),
    ("l-pic-gone", CLI, "    *p = (struct win_picture){ 0 };\n}", "}", C),
    ("l-show-damage", CLI, ".all = 1 };\n    struct win_commit", ".all = 0 };\n    struct win_commit", C),
    ("l-show-commit", CLI, "    if (!r) r = win_add(c, WIN_COMMIT, &m, 0, 0, 0, 0);\n", "", C),
    ("l-show-serial", CLI, ".configure = configure };", ".configure = 0 };", C),
    # ---- what the random test alone has to catch ----
    ("r-no-release", SES, "    out_put(w, c, WIN_BUFFER_RELEASE, &e, 0, 0, -1);\n", "    (void)e;\n", R),
    ("r-release-twice", SES, "    b->owed = 0;\n", "", R),
    ("r-release-early", SES, "if (!b || --b->uses || !b->owed) return;", "if (!b || (--b->uses, !b->owed)) return;", R),
    ("r-release-unasked", SES, "if (!b || --b->uses || !b->owed) return;", "if (!b || --b->uses) return;", R),
    ("r-no-fatal", SES, "    out_put(w, c, WIN_FATAL, &f, why, length(why), -1);\n", "    (void)f, (void)why;\n", R),
    ("r-fatal-code", SES, "struct win_fatal f = { .code = code, .op = op, .id = id };", "struct win_fatal f = { .code = WIN_E_ID, .op = op, .id = id };", R),
    ("r-owned-kept", SES, "        unlink(s);\n        s->owner_flags = 0;", "        s->owner_flags = 0;", R),
    ("r-mask-owed", SES, "        if (u->glass.mask) u->glass.mask->owed = 1;\n", "", R),
    ("r-under", SES, "        s->under = t->under;\n", "", R),
    # ---- what is at a point ----
    ("a-margin", SCN, "*part = box_empty(box_and(f->at, p)) ? WS_ON_NOTHING : WS_ON_CONTENT;", "*part = WS_ON_CONTENT;", S),
    ("a-hook", SCN, "if (s->frame.hit) *part", "if (0) *part", S),
    ("a-outside", SCN, "        if (box_empty(box_and(f->whole, p))) continue;\n", "", S),
    ("a-through", SCN, "        if (*part) return f;\n", "        return f;\n", S),
    ("a-order", SCN, "f = s->top; f; f = f->below) {\n        if (box_empty", "f = s->bottom; f; f = f->above) {\n        if (box_empty", S),
    ("a-none", SCN, "    *part = WS_ON_NOTHING;\n    return 0;", "    return 0;", S),
    # ---- heap.c ----
    ("h-huge", HEAP, "    if (n > h->size) return 0; ", "    ", H),
    ("h-head", HEAP, "n + sizeof(struct head)) c++;", "n + 8) c++;", H),
    ("h-end", HEAP, "if (sz > h->size - h->used) return 0;", "if (sz > h->size - h->used + 32) return 0;", H),
    ("h-list", HEAP, "        h->free[c] = b->next;\n", "", H),
    ("h-class", HEAP, "    b->class = c;\n", "    b->class = 5;\n", H),
]


def main():
    root = os.path.abspath(sys.argv[1])
    only = re.compile(sys.argv[2]) if len(sys.argv) > 2 else None
    if os.path.exists(os.path.join(root, ".git")):
        sys.exit("refusing to mutate a git checkout: give a scratch copy (rsync without .git)")
    work = tempfile.mkdtemp(prefix="g9mut.", dir=root)

    def cc(d):
        return [os.environ.get("HOSTCC", "clang"), "-std=c11", "-D_DEFAULT_SOURCE", "-O1", "-g", "-w",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I" + d, "-Itests/host/g9", "-Itests/host",
                "-Ikernel/include", "-Iuser/lib/win", "-Iuser/winserver", "-Iuser", "-Iuser/lib"]

    # One that never stops taking memory would take the Mac's (and one that never
    # stops printing ours, so what it says is thrown away).
    limits = dict(os.environ, ASAN_OPTIONS="hard_rss_limit_mb=2000")
    # What a mutant doesn't change is built once.
    built = {}
    for f in SRC + ["tests/host/g9/%s.c" % t for t in S + C + H]:
        built[f] = os.path.join(work, os.path.basename(f) + ".o")
        subprocess.run(cc(work) + ["-c", f, "-o", built[f]], cwd=root, check=True)

    def one(m):
        name, path, old, new, test = m
        src = open(os.path.join(root, path)).read()
        if src.count(old) != 1:
            return name, "SKIP: the text is there %d times" % src.count(old)
        # The changed file lives in a folder of its own, found before the rest.
        d = os.path.join(work, name)
        os.makedirs(d)
        changed = os.path.join(d, os.path.basename(path))
        open(changed, "w").write(src.replace(old, new))
        for t in test:
            what = run(d, changed, path, t)
            if what != "SURVIVED":
                break
        return name, what

    def run(d, changed, path, test):
        test, *args = test.split()
        files = ["tests/host/g9/%s.c" % test] + ([HEAP] if test == H[0] else SRC)
        if path.endswith(".h"):
            for f in files:                     # #include "ws.h" looks beside the file first
                open(os.path.join(d, os.path.basename(f)), "w").write(open(os.path.join(root, f)).read())
            files = [os.path.join(d, os.path.basename(f)) for f in files]
        else:
            files = [changed if f == path else built[f] for f in files]
        exe = os.path.join(d, test)
        b = subprocess.run(cc(d) + files + ["-o", exe], cwd=root, capture_output=True, text=True)
        if b.returncode:
            return "NOBUILD " + b.stderr.strip().split("\n")[0]
        try:
            r = subprocess.run([exe] + args, cwd=root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=90, env=limits)
            what = "caught" if r.returncode else "SURVIVED"
        except subprocess.TimeoutExpired:
            what = "caught (it never ended)"
        shutil.rmtree(exe + ".dSYM", ignore_errors=True)       # or 300 of them fill the disk
        os.remove(exe)
        return what

    todo = [m for m in MUTANTS if not only or only.search(m[0])]
    count = {}
    with ThreadPoolExecutor(3) as pool:
        for name, what in pool.map(one, todo):
            count[what.split()[0]] = count.get(what.split()[0], 0) + 1
            if not what.startswith("caught") or only:
                print("%-18s %s" % (name, what), flush=True)
    print("mutants: %d, %s" % (len(todo), ", ".join("%s %d" % kv for kv in sorted(count.items()))))


if __name__ == "__main__":
    main()
