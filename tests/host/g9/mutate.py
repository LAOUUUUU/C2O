#!/usr/bin/env python3
"""Mutation checks for the window server's pure parts, the program library and
the heap (G9.1), many windows and the pace of frames (G9.3).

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
DMG = "user/winserver/damage.c"
PACE = "user/winserver/pace.c"
HDR = "user/winserver/ws.h"
CLI = "user/lib/win/win_client.c"
HEAP = "user/lib/heap.c"
G = ("test_ws_scene 20000", "test_ws_scene")    # fewer scenes first
P = ("test_ws_pace",)
W, C, H = ("test_ws",), ("test_win_client",), ("test_heap",)
S = ("test_ws_session", "test_ws")             # the second only if the first misses it
O = ("test_ws_out", "test_ws")
B = ("test_ws_bad", "test_ws_out")
R = ("test_ws_session random",)                # its random test alone has to catch it
SRC = ["tests/host/g9/fake.c", MAIN, SES, OUT, SCN, DMG, CMP, PACE, SEAT, "user/lib/win/win_codec.c", CLI, HEAP, "user/winhello_core.c"]    # a new part: here too

# name, file, old, new, test. Three can't be caught and say why.
MUTANTS = [
    # ---- outq.c ----
    ("o-dropfds", OUT, "for (uint32_t i = 0; i < o->nfds; i++) w->sys->close(w->sys->u, o->fds[i]);", "", W),
    ("o-pack-dead", OUT, "        if (!o->key[i]) continue;\n", "", O),
    ("o-pack-from", OUT, "    for (uint32_t i = o->from; i < o->n; i++) {\n        uint32_t at", "    for (uint32_t i = 0; i < o->n; i++) {\n        uint32_t at", O),
    ("o-pack-bytes", OUT, "        if (to != at) move_down(o->q + to, o->q + at, size);\n", "", O),
    ("o-pack-key", OUT, "        o->key[n] = o->key[i];\n", "", O),
    ("o-pack-counts", OUT, "    o->n = n;\n    o->from = o->gone = 0;", "    o->n = n;\n    o->from = 0;", O),
    ("o-pack-first", OUT, "    o->n = n;\n    o->from = o->gone = 0;", "    o->n = n;\n    o->gone = 0;", O),
    ("o-pack-end", OUT, "    o->at[n] = to;\n    o->n", "    o->n", O),
    ("o-pack-skip", OUT, "    if (!o->from && !o->gone) return;", "    if (!o->from || !o->gone) return;", O),
    ("o-retry-early", OUT, "    if (w->now < o->retry) return;\n", "", O),
    ("o-retry-stays", OUT, "    o->retry = 0;\n", "", O),
    ("o-send-holes", OUT, "    if (o->gone) pack(o);\n", "", O),
    ("o-packet-large", OUT, "o->at[end + 1] - start <= WIN_PACKET_BYTES", "o->at[end + 1] - start <= WS_OUT_BYTES", O),
    ("o-packet-small", OUT, "o->at[end + 1] - start <= WIN_PACKET_BYTES", "o->at[end + 1] - start <= WIN_PACKET_BYTES / 2", O),
    ("o-packet-fds", OUT, "nfds += (o->key[end] & HAS_FD) != 0;", "nfds = o->nfds;", O),
    ("o-sent-twice", OUT, "        o->from = end;\n", "", O),
    ("o-fds-left", OUT, "        o->nfds -= nfds;\n", "", O),
    ("o-fds-move", OUT, "for (uint32_t i = 0; i < o->nfds; i++) o->fds[i] = o->fds[i + nfds];", "", O),
    ("o-no-retry", OUT, "case WS_NOMEM: o->retry = w->now + WS_RETRY_NS; return;", "case WS_NOMEM: return;", W),
    ("o-gone-kept", OUT, "        default: c->over = 1; return;\n", "        default: return;\n", W),
    ("o-sum-top", OUT, "return v > WIN_FX_MAX ? WIN_FX_MAX : v < ", "return v < ", O),
    ("o-sum-low", OUT, "v < -WIN_FX_MAX ? -WIN_FX_MAX : (int32_t)v", "(int32_t)v", O),
    ("o-key-settings", OUT, "case WIN_SETTINGS: return JOINS | KEY(op, 0);", "case WIN_SETTINGS: return JOINS | KEY(op, f->id.id);", O),
    ("o-key-gone", OUT, "(f->output.flags & WIN_OUT_GONE ? 0 : JOINS)", "JOINS", O),
    ("o-join-back", OUT, "        if ((o->key[i] | JOINS) == k) return;   /* that screen went in between */\n", "", O),
    ("o-key-output", OUT, "JOINS) | KEY(op, f->output.id)", "JOINS) | KEY(op, 0)", O),
    ("o-key-surface", OUT, "case WIN_RELATIVE: return JOINS | KEY(op, f->id.id);", "case WIN_RELATIVE: return JOINS | KEY(op, 0);", O),
    ("o-key-enter", OUT, "return f->pointer.what == WIN_PTR_MOVE ? JOINS", "return 1 ? JOINS", O),
    ("o-key-wheel", OUT, "return f->scroll.phase == WIN_SCROLL_MOVE ? JOINS", "return 1 ? JOINS", O),
    ("o-join-never", OUT, "    if (!(k & JOINS)) return;", "    return;", O),
    ("o-join-all", OUT, "    if (!(k & JOINS)) return;\n", "", O),
    ("o-join-across", OUT, "        if (only_last && KEY_OP(o->key[i]) >= WIN_FOCUS) return;\n", "", O),
    ("o-join-adjacent", OUT, "        if (only_last && KEY_OP(o->key[i]) >= WIN_FOCUS) return;\n", "        if (only_last) return;\n", O),
    ("o-join-state", OUT, "    int only_last = KEY_OP(k) >= WIN_FOCUS;", "    int only_last = 1;", O),
    ("o-join-sent", OUT, "        if (i-- == o->from) return;", "        if (i-- == 0) return;", O),
    ("o-join-size", OUT, "        if (size != o->at[i + 1] - o->at[i]) return;\n", "", O),
    ("o-join-place", OUT, "        __builtin_memcpy(old, new, size);\n        o->n--;\n        return;", "        break;", O),
    ("o-join-mods", OUT, "if (a.scroll.mods != b.scroll.mods || a.scroll.inverted != b.scroll.inverted) return;", "if (a.scroll.inverted != b.scroll.inverted) return;", O),
    ("o-join-inverted", OUT, "if (a.scroll.mods != b.scroll.mods || a.scroll.inverted != b.scroll.inverted) return;", "if (a.scroll.mods != b.scroll.mods) return;", O),
    ("o-join-steps", OUT, "        b.scroll.steps_y = sum(a.scroll.steps_y, b.scroll.steps_y);\n", "", O),
    ("o-join-raw", OUT, "        b.relative.raw_dx = sum(a.relative.raw_dx, b.relative.raw_dx);\n", "", O),
    ("o-join-keeps", OUT, "    o->key[i] = 0;\n    o->gone++;", "", O),
    # Then nothing is packed, and the packet holds the old one as well.
    ("o-join-count", OUT, "    o->key[i] = 0;\n    o->gone++;", "    o->key[i] = 0;", O),
    ("o-add-fds", OUT, "|| o->nfds + nfds > WIN_PACKET_FDS) return 0;", ") return 0;", O),
    ("o-add-slots", OUT, "if (o->n == WS_OUT_EVENTS + 1 || ", "if (", O),
    ("o-add-limit", OUT, "if (o->n - o->from - o->gone > WS_OUT_EVENTS) {", "if (0) {", O),
    ("o-add-limit-1", OUT, "if (o->n - o->from - o->gone > WS_OUT_EVENTS) {", "if (o->n - o->from - o->gone >= WS_OUT_EVENTS) {", O),
    ("o-add-undo", OUT, "        o->n--;                                 /* the last one, as nothing was joined */\n", "", O),
    ("o-add-bytes", OUT, "win_writer_init(&p, o->q + at, WS_OUT_BYTES - at, WIN_DIR_EVENT);", "win_writer_init(&p, o->q + at, WS_OUT_BYTES, WIN_DIR_EVENT);", O),
    ("o-add-hasfd", OUT, "key_of(op, fixed) | (nfds ? HAS_FD : 0);", "key_of(op, fixed);", O),
    ("o-full-first", OUT, "        deliver(w, c);\n        pack(o);\n", "", O),
    ("o-full-stays", OUT, "        c->over = 1;                            /* a full queue", "                                                /* a full queue", O),
    ("o-fd-leak", OUT, "    if (fd >= 0) w->sys->close(w->sys->u, fd);\n", "", O),
    ("o-over-told", OUT, "    if (!c->over) {\n        if (is_input", "    if (1) {\n        if (is_input", O),
    ("o-look-always", OUT, "    if (w->now - o->looked >= SECOND) {", "    if (1) {", O),
    ("o-look-never", OUT, "    if (w->now - o->looked >= SECOND) {", "    if (0) {", O),
    ("o-look-late", OUT, "    if (w->now - o->looked >= SECOND) {", "    if (w->now - o->looked > SECOND) {", O),
    ("o-look-stays", OUT, "        o->looked = w->now;\n", "", O),
    ("o-pong-any", OUT, "        if (c->pong == o->ping) o->waiting", "        if (c->pong) o->waiting", O),
    ("o-pong-silent", OUT, "o->waiting = c->silent = 0;", "o->waiting = 0;", O),
    ("o-silent-early", OUT, "w->now - o->pinged >= ANSWER_NS", "w->now - o->pinged >= ANSWER_NS - 1", O),
    ("o-silent-late", OUT, "w->now - o->pinged >= ANSWER_NS", "w->now - o->pinged > ANSWER_NS", O),
    ("o-silent-never", OUT, "else if (w->now - o->pinged >= ANSWER_NS) c->silent = 1;", "", O),
    ("o-ping-unasked", OUT, "    if (!o->input || o->waiting || ", "    if (o->waiting || ", O),
    ("o-ping-two", OUT, "    if (!o->input || o->waiting || ", "    if (!o->input || ", O),
    ("o-ping-often", OUT, " || (o->ping && w->now - o->pinged < SECOND)) return;", ") return;", O),
    ("o-ping-first", OUT, "(o->ping && w->now - o->pinged < SECOND)", "(w->now - o->pinged < SECOND)", O),
    ("o-ping-again", OUT, "    o->waiting = 1;\n    o->input = 0;", "    o->waiting = 1;", O),
    ("o-ping-configure", OUT, "return op >= WIN_CLOSE;", "return op >= WIN_CONFIGURE;", O),
    ("o-ping-close", OUT, "return op >= WIN_CLOSE;", "return op > WIN_CLOSE;", O),
    ("o-waits", OUT, "return c->out.from < c->out.n && !c->out.retry;", "return c->out.from < c->out.n;", W),
    ("o-waits-never", OUT, "return c->out.from < c->out.n && !c->out.retry;", "return 0;", W),
    ("o-deadline", OUT, "uint64_t t = o->retry ? o->retry : WS_NEVER, p", "uint64_t t = WS_NEVER, p", W),
    ("o-deadline-pong", OUT, "    if (o->waiting && !c->silent) p = o->pinged + ANSWER_NS;\n", "", O),
    ("o-deadline-silent", OUT, "    if (o->waiting && !c->silent) p", "    if (o->waiting) p", O),
    ("o-deadline-ping", OUT, "    if (o->input && !o->waiting) p = o->pinged + SECOND;\n", "", O),
    ("o-deadline-both", OUT, "    if (o->input && !o->waiting) p", "    if (o->input) p", O),
    ("o-deadline-later", OUT, "return p < t ? p : t;", "return p < t ? t : p;", O),
    # ---- session.c: all programs together ----
    ("a-sure", SES, "    if (ids_held(t) < s->sure) return 0;\n", "", B),
    ("a-sure-one", SES, "    if (ids_held(t) < s->sure) return 0;\n", "    if (ids_held(t) <= s->sure) return 0;\n", B),
    ("a-more", SES, "    return n >= s->shared;", "    return n > s->shared;", B),
    ("a-beyond", SES, "return n > sure ? (uint32_t)n - sure : 0;", "return (uint32_t)n;", B),
    ("a-one", SES, "    for (int i = 0; i < w->nclients; i++)\n        n += beyond(ids_held(", "    for (int i = 0; i < 1; i++)\n        n += beyond(ids_held(", B),
    ("a-kinds", SES, "    if (all_taken(w, c, t) || (!t->nfree && memory_taken(w, c))) {", "    if (!t->nfree && memory_taken(w, c)) {", B),
    ("a-memory-slots", SES, "    if (all_taken(w, c, t) || (!t->nfree && memory_taken(w, c))) {", "    if (all_taken(w, c, t)) {", B),
    ("a-memory-room", SES, "    if (c->room.used != used && memory_taken(w, c)) {", "    if (0) {", B),
    ("a-memory-sure", SES, "    if (bytes_of(c) < SURE_BYTES) return 0;\n", "", B),
    ("a-memory-room-counts", SES, "c->surfaces.made * sizeof c->surface[0] + c->room.used;", "c->surfaces.made * sizeof c->surface[0];", B),
    # ---- main.c: turns and places ----
    ("t-time", MAIN, "!(any && spent(w, WS_TURN_NS)); i++) {", "1; i++) {", B),
    ("t-time-idle", MAIN, "!(any && spent(w, WS_TURN_NS)); i++) {", "!(i && spent(w, WS_TURN_NS)); i++) {", B),
    ("t-time-first", MAIN, "!(any && spent(w, WS_TURN_NS)); i++) {", "!spent(w, WS_TURN_NS); i++) {", B),
    ("t-time-own", MAIN, " && !(k && spent(w, WS_TURN_NS)); k++)", "; k++)", B),
    ("t-time-own-first", MAIN, " && !(k && spent(w, WS_TURN_NS)); k++)", " && !spent(w, WS_TURN_NS); k++)", B),
    ("t-connect-time", MAIN, " && !(i && spent(w, WS_TURN_NS / 2)); i++)", "; i++)", B),
    ("t-connect-half", MAIN, " && !(i && spent(w, WS_TURN_NS / 2)); i++)", " && !(i && spent(w, WS_TURN_NS)); i++)", B),
    ("t-connect-first", MAIN, " && !(i && spent(w, WS_TURN_NS / 2)); i++)", " && !spent(w, WS_TURN_NS / 2); i++)", B),
    ("t-bytes", MAIN, "k < WS_TURN_PACKETS && bytes < WS_TURN_BYTES && ", "k < WS_TURN_PACKETS && ", B),
    ("t-packets", MAIN, "k < WS_TURN_PACKETS && bytes < WS_TURN_BYTES && ", "bytes < WS_TURN_BYTES && ", B),
    ("t-order", MAIN, "    if (!rest) return;\n", "    return;\n", B),
    ("t-order-back", MAIN, "    for (int k = 0; k < i; k++) w->client[rest + k] = had[k];\n", "", B),
    ("p-hello", MAIN, "        else if (!c->hello) session_fail(", "        else if (0) session_fail(", B),
    ("p-hello-all", MAIN, "        else if (!c->hello) session_fail(", "        else session_fail(", B),
    ("p-first-look", MAIN, "                take_packet(w, c);              /* w->msg is another message now */\n", "", B),
    ("p-of-one", MAIN, "w->nclients == WS_MAX_CLIENTS || its >= WS_PROCESS_CLIENTS;", "w->nclients == WS_MAX_CLIENTS;", B),
    ("p-of-one-more", MAIN, "its >= WS_PROCESS_CLIENTS;", "its > WS_PROCESS_CLIENTS;", B),
    ("p-of-all", MAIN, "its += w->client[i]->pid == pid;", "its++;", B),
    ("p-dead", MAIN, "            if (is_full(w, m->pid)) make_room(w, !looked++);\n", "", B),
    ("p-dead-each", MAIN, "make_room(w, !looked++);", "make_room(w, 1);", B),
    ("p-dead-never", MAIN, "make_room(w, !looked++);", "make_room(w, 0);", B),
    ("p-hup", MAIN, "(it[i].got & WS_HUP) || ", "", B),
    ("p-hup-any", MAIN, "(it[i].got & WS_HUP)", "1", B),
    ("p-dead-end", MAIN, "w->client[i]->over = 1;\n    end_programs(w);", "w->client[i]->over = 1;", B),
    ("t-any", MAIN, "            any = 1;\n", "            any = k;\n", B),
    ("p-dead-all", MAIN, "(dead && !w->sys->alive(w->sys->u, w->client[i]->pid))", "dead", B),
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
    ("c-unclipped", SCN, "damage_add(&s->damage, box_and(b, (struct ws_box){ 0, 0, s->w, s->h }));", "damage_add(&s->damage, b);", W),
    ("c-resize-old", SCN, "    s->damage.n = 0; ", "    ", W),
    ("c-resize-none", SCN, "    scene_damage(s, (struct ws_box){ 0, 0, w, h });\n", "", W),
    ("c-units", SCN, "(int32_t)(px_fx * WIN_FX / scale)", "(int32_t)(px_fx)", W),
    ("c-units-32", SCN, "static int32_t units(int64_t px_fx,", "static int32_t units(int32_t px_fx,", W),
    ("c-nobuffer", SCN, "    if (!c->buffer) return;\n", "", W),
    ("c-dst", SCN, "    if (!uw) {", "    if (1) {", W),
    ("c-src", SCN, "uw = units(c->src.w ? c->src.w : ", "uw = units(0 ? c->src.w : ", W),
    ("c-out-above", SCN, "if (f->above) f->above->below = f->below;", "if (f->above) ;", W),
    ("c-out-below", SCN, "if (f->below) f->below->above = f->above;", "if (f->below) ;", W),
    ("c-old-place", SCN, "    scene_damage(s, f->whole);                  /* where it was */\n", "", W),
    ("c-new-place", SCN, "f->at.y1 + m->bottom };\n    scene_damage(s, f->whole);\n", "f->at.y1 + m->bottom };\n", W),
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
    ("p-cursor", CMP, "    if (s->cursor.draw) s->cursor.draw(s->cursor.u, 0, 1, to, b);\n", "", S),
    ("p-and-y1", HDR, "if (a.y1 > b.y1) a.y1 = b.y1;", "", G),
    ("p-and-x0", HDR, "if (a.x0 < b.x0) a.x0 = b.x0;", "", G),
    # ---- main.c ----
    ("m-stale", MAIN, "if (take_screen(w) != WS_OK) w->stop = WS_BAD;", "take_screen(w);", W),
    ("m-bad", MAIN, "    default: w->stop = WS_BAD;\n    }", "    default: break;\n    }", W),
    ("m-shown", MAIN, "        d->n = 0;\n", "", W),
    ("m-connect-gone", MAIN, "if (r == WS_GONE) w->stop = 1; ", "", W),
    ("m-connect-bytes", MAIN, "if (m->nfds == 1 && !m->len) {", "if (m->nfds == 1) {", W),
    ("m-connect-two", MAIN, "if (m->nfds == 1 && !m->len) {", "if (m->nfds && !m->len) {", W),
    ("m-connect-max", MAIN, "return w->nclients == WS_MAX_CLIENTS || ", "return ", W),
    ("m-connect-nofd", MAIN, "                continue;\n", "", W),
    ("m-fds", MAIN, "route(w, &ch);\n    close_fds(w);\n    return", "route(w, &ch);\n    return", W),
    ("m-gone", MAIN, "        else if (r != WS_AGAIN) c->over = 1;\n", "        else if (r != WS_AGAIN) {}\n", W),
    # Nothing can follow a FATAL in a packet (win_codec.c), so what comes later says nothing.
    ("m-turn", MAIN, "bytes < WS_TURN_BYTES && !c->over && ", "bytes < WS_TURN_BYTES && ", W),
    ("m-last-words", MAIN, "    out_send(w, c);                             /* the FATAL, if it can still be told */\n", "", W),
    ("m-hole", MAIN, "    w->client[i] = w->client[--w->nclients];", "    --w->nclients;", W),
    ("m-end-order", MAIN, "for (int i = w->nclients - 1; i >= 0; i--)", "for (int i = 0; i < w->nclients; i++)", W),
    ("m-deadline-retry", MAIN, "        t = sooner(t, out_deadline(c));\n", "", W),
    ("m-deadline-over", MAIN, "        if (c->over) return 0; ", "        ", W),
    ("m-deadline-read", MAIN, "        if (c->read_after) t = sooner(t, c->read_after);\n", "", W),
    ("m-deadline-connect", MAIN, "    if (w->connect_after) t = sooner(t, w->connect_after);\n", "", W),
    ("m-room-never", MAIN, "(out_waits(c) ? WS_WRITE : 0)", "0", W),
    ("m-read-awake", MAIN, "        if (!c->read_after) it[n++]", "        it[n++]", W),
    ("m-read-early", MAIN, "        if (w->now < c->read_after) continue;\n", "", W),
    ("m-read-stays", MAIN, "        c->read_after = 0;\n", "", W),
    ("m-read-ends", MAIN, "        if (r == WS_NOMEM) c->read_after", "        if (0) c->read_after", W),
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
    # ---- damage.c ----
    ("d-empty", DMG, "    if (box_empty(b)) return;\n", "", G),
    ("d-x0", DMG, "    if (b.x0 < a.x0) a.x0 = b.x0;\n", "", G),
    ("d-y1", DMG, "    if (b.y1 > a.y1) a.y1 = b.y1;\n", "", G),
    ("d-area-32", DMG, "return (int64_t)(b.x1 - b.x0) * (b.y1 - b.y0);", "return (b.x1 - b.x0) * (b.y1 - b.y0);", G),
    ("d-free", DMG, "growth(d->box[i], b) > 0) i++;", "growth(d->box[i], b) >= 0) i++;", G),
    ("d-never", DMG, "growth(d->box[i], b) > 0) i++;", "1) i++;", G),
    ("d-full", DMG, "if (d->n < WS_DAMAGE_MAX) {", "if (d->n <= WS_DAMAGE_MAX) {", G),
    ("d-few", DMG, "if (d->n < WS_DAMAGE_MAX) {", "if (d->n < WS_DAMAGE_MAX - 1) {", G),
    ("d-least", DMG, "if (g < least) least = g, i = k, j = m;", "if (g < least) i = k, j = m;", G),
    ("d-not-b", DMG, "m <= d->n; m++) {", "m < d->n; m++) {", G),
    ("d-pair-lost", DMG, "                d->box[j] = b;\n", "", G),
    ("d-join-kept", DMG, "        b = both(b, d->box[i]);\n        d->box[i] = d->box[--d->n];", "        b = both(b, d->box[i]);", G),
    ("d-join-lost", DMG, "        b = both(b, d->box[i]);\n        d->box[i]", "        d->box[i]", G),
    # ---- scene.c: order, what changed ----
    ("e-in-above", SCN, "    if (f->below) f->below->above = f;\n", "    if (f->below) ;\n", G),
    ("e-in-below", SCN, "    f->below = g ? g->below : s->top;\n", "    f->below = g ? g->below : 0;\n", G),
    ("e-in-top", SCN, "    else s->top = f;\n    if (f->below)", "    if (f->below)", G),
    ("e-above-other", SCN, "o ? below ? o : o->above :", "o ? o :", G),
    ("e-below-other", SCN, "o ? below ? o : o->above :", "o ? o->above :", G),
    ("e-top", SCN, ": below ? s->bottom : 0);", ": s->bottom);", G),
    ("e-bottom", SCN, ": below ? s->bottom : 0);", ": 0);", G),
    ("e-place-size", SCN, " && (ch->rec->f.window_place.what & WIN_PLACE_POS)) {", ") {", G),
    ("e-place-early", SCN, "        f->placed = 1;\n        f->px = win_px(", "        f->px = win_px(", G),
    ("e-place-y", SCN, "win_px(ch->rec->f.window_place.r.y,", "win_px(ch->rec->f.window_place.r.x,", G),
    ("e-same-opaque", SCN, "!(c->what & WS_HAS_OPAQUE) && ", "", G),
    ("e-same-format", SCN, "o->format == now.format &&", "", G),
    ("e-same-w", SCN, "o->w == now.w && ", "", G),
    ("e-same-scale", SCN, "o->scale == now.scale && ", "", G),
    ("e-same-h", SCN, "o->h == now.h && ", "", G),
    ("e-same-dst", SCN, "o->dst_h == now.dst_h &&", "1 &&", G),
    ("e-same-dst-w", SCN, "o->dst_w == now.dst_w && ", "", G),
    ("e-same-src-h", SCN, "&& o->src.h == now.src.h;", ";", G),
    ("e-same-src", SCN, "o->src.x == now.src.x && ", "", G),
    ("e-quiet", SCN, "    if (!d->all && !d->n && !(c->what & WS_HAS_BUFFER)) return;\n", "", P),
    ("e-new-quiet", SCN, "    if (!d->all && !d->n && !(c->what & WS_HAS_BUFFER)) return;\n", "    if (!d->all && !d->n) return;\n", G),
    ("e-damage-all", SCN, "    if (!d->n) damage_add(&s->damage, in);\n", "", G),
    ("e-damage-in", SCN, "damage_add(&s->damage, box_and(b, in));", "damage_add(&s->damage, b);", G),
    # The scenes with a layout of their own say `all`, and one to one the edges are whole pixels: only the test
    # of the exact box sees it.
    ("e-damage-out", SCN, "{ b.x0 - 1, b.y0 - 1, b.x1 + 1, b.y1 + 1 }", "{ b.x0, b.y0, b.x1, b.y1 }", G),
    ("e-hidden-never", SCN, "    if (hidden(s, f, in)) return;\n", "", G),
    ("e-hidden-part", SCN, "b.x0 >= o[i].x0 && b.y0 >= o[i].y0 && b.x1 <= o[i].x1", "b.y0 >= o[i].y0 && b.x1 <= o[i].x1", G),
    ("e-hidden-below", SCN, "g = f->above; g && left--; g = g->above", "g = f; g && left--; g = g->above", G),
    ("e-pixels-in", SCN, "first = whole ? 65535 : 0,", "first = 0,", G),
    ("e-pixels-out", SCN, "last = whole ? 0 : 65535;", "last = 65535;", G),
    ("e-pixels-32", SCN, "((r->x + (int64_t)r->w) * k + last)", "(int32_t)((uint32_t)(r->x + r->w) * (uint32_t)k + (uint32_t)last)", G),
    ("e-opaque-corner", SCN, "        in = box_and(in, (struct ws_box){ f->at.x0 + c, f->at.y0 + c, f->at.x1 - c, f->at.y1 - c });\n", "        (void)c;\n", G),
    ("e-opaque-argb", SCN, "f->cur.buffer->format == WIN_XRGB8888 || o->all) return 1;", "1) return 1;", G),
    ("e-opaque-all", SCN, "f->cur.buffer->format == WIN_XRGB8888 || o->all) return 1;", "f->cur.buffer->format == WIN_XRGB8888) return 1;", G),
    ("e-opaque-many", SCN, "i < o->n && i < WS_OPAQUE_MAX; i++", "i < o->n; i++", G),
    ("e-opaque-clip", SCN, "b[n] = box_and(in, pixels(s, f, &o->r[i], 1));", "b[n] = pixels(s, f, &o->r[i], 1);", G),
    ("e-picture-mask", SCN, "|| p->format == WIN_A8 ||", "||", G),
    ("e-picture-none", SCN, "        if (left[i] <= 0) return (struct ws_box){ 0 };\n", "", W),
    ("e-picture-end", SCN, "+ from[i] - 1) / from[i] / 2;", ") / from[i] / 2;", G),
    ("e-picture-max", SCN, "        if (n[i] > to[i]) n[i] = to[i];\n", "", G),
    ("e-picture-src", SCN, "(int64_t)p->h * WIN_FX - c->src.y }", "(int64_t)p->h * WIN_FX }", G),
    ("e-input-all", SCN, "    return a->all;\n}", "    return 0;\n}", G),
    ("e-input-place", SCN, "    y -= f->at.y0;\n", "", G),
    ("e-input-edge", SCN, "x < win_px(r->x + r->w, s->scale)", "x <= win_px(r->x + r->w, s->scale)", G),
    # ---- compose.c ----
    ("p-alpha", CMP, "to[k] = from[k] & 0xffffff;", "to[k] = from[k];", G),
    ("p-colour-kept", CMP, "to[k] = (rb & 0xff00ff) | (g & 0xff) << 8;", "to[k] = rb | (g & 0xff) << 8;", G),
    ("p-over-rb", CMP, "        rb |= 0x1000100 - (rb >> 8 & 0x10001);", "       ", G),
    ("p-over-g", CMP, "        g |= 0x100 - (g >> 8);\n", "", G),
    ("p-round-rb", CMP, "* left + 0x800080,", "* left,", G),
    ("p-round-g", CMP, "* left + 0x80;", "* left;", G),
    ("p-255", CMP, "g = ((g + (g >> 8)) >> 8)", "g = (g >> 8)", G),
    ("p-half", CMP, "(int64_t)src * 2 * to + from,", "(int64_t)src * 2 * to,", G),
    ("p-rest", CMP, "        if (rest >= a.den) x++, rest -= a.den;\n", "", G),
    ("p-rest-late", CMP, "if (rest >= a.den)", "if (rest > a.den)", G),
    ("p-piece", CMP, "fetch(own, row, ax, x - f->at.x0, n);", "fetch(own, row, ax, b.x0 - f->at.x0, n);", W),
    ("p-row", CMP, "(p->at + sy * p->stride);", "(p->at + sy * p->w * 4);", G),
    ("p-stride", CMP, "uint32_t *out = to->px + (int64_t)y * to->stride;", "uint32_t *out = to->px + (int64_t)y * to->w;", W),
    ("p-frame-area", CMP, "s->frame.draw ? f->whole : scene_picture(f)", "scene_picture(f)", G),
    # ---- compose.c: bands, layers ----
    ("p-edge-top", CMP, "        if (k->b.y0 > y && k->b.y0 < end) end = k->b.y0;\n", "", G),
    ("p-edge-end", CMP, "        if (k->b.y1 > y && k->b.y1 < end) end = k->b.y1;\n", "", G),
    ("p-list-out", CMP, "        if (scene_left_out(f)) continue;\n", "", G),
    # ---- scene.c: which windows are drawn ----
    ("w-out-at", SCN, "        if (box_empty(box_and(f->whole, p)) || scene_left_out(f)) continue;\n", "        if (box_empty(box_and(f->whole, p))) continue;\n", G),
    ("a-outside", SCN, "        if (box_empty(box_and(f->whole, p)) || scene_left_out(f)) continue;\n", "        if (scene_left_out(f)) continue;\n", S),
    ("w-pid", SCN, "while (i < *n && p[i].pid != pid) i++;", "", G),
    ("w-cost-seen", SCN, "    if (box_empty(in)) return (struct cost){ 0, 0 };\n", "", G),
    ("w-flip", SCN, "        f->pace_own->left_out = out;\n        scene_damage(s, f->whole);\n", "        f->pace_own->left_out = out;\n", G),
    ("m-choose", MAIN, "    scene_choose(&w->scene);\n", "", P),
    # ---- compose.c: layers, the open pixels of a row, pieces ----
    ("p-direct-x", CMP, "(const void *)row + (b.x0 + l->dx)", "(const void *)row + b.x0", G),
    ("p-direct-y", CMP, "(uint32_t)(y + l->dy) * p->stride;", "(uint32_t)y * p->stride;", G),
    ("p-direct-blend", CMP, "    if (opaque && l->plain) {", "    if (l->plain) {", G),
    ("p-hides", CMP, "int opaque = l->hides || p->format == WIN_XRGB8888;", "int opaque = p->format == WIN_XRGB8888;", G),
    ("p-xrgb", CMP, "int opaque = l->hides || p->format == WIN_XRGB8888;", "int opaque = l->hides;", G),
    ("p-outside", CMP, "    if (!l->plain) b = box_and(b, scene_picture(f));\n", "", G),
    ("p-plain-scaled", CMP, "k.plain = ax.step == ax.den && ay.step == ay.den;", "k.plain = 1;", G),
    ("p-plain-y", CMP, "k.plain = ax.step == ax.den && ay.step == ay.den;", "k.plain = ax.step == ax.den;", G),
    ("p-plain-rest", CMP, "        k.plain = k.plain && area(box_and(all, scene_picture(f))) == area(all);\n", "", G),
    ("p-bits-high", CMP, "(hi >= 64 ? ~0ull : ~(~0ull << hi))", "~0ull", G),
    ("p-stretch-end", CMP, "    *e = x < b ? x : b;\n", "    *e = x;\n", G),
    # Survives: an empty stretch draws nothing.
    ("p-stretch-start", CMP, "(x += __builtin_ctzll(v)) >= b) return 0;", "(x += __builtin_ctzll(v)) > b) return 0;", G),
    ("p-stretch-word", CMP, "& ~0ull >> x % 64)) x", ")) x", G),
    ("p-seen-first", CMP, "    for (a = x; stretch(open, &x, b, &e); x = e) {}\n", "    a = x;\n", G),
    ("p-seen-never", CMP, "    if (!stretch(open, &x, b, &e)) return 0;\n", "    if (!stretch(open, &x, b, &e)) x = a, e = b;\n", G),
    ("p-closed", CMP, "open[w] &= ~bits(w, x0, x1);", ";", G),
    ("p-closed-word", CMP, "for (int w = x0 / 64; w * 64 < x1; w++)", "for (int w = x0 / 64; w < x1 / 64; w++)", G),
    ("p-left", CMP, "            left -= e - x;\n", "            left -= e - x + 1;\n", G),
    ("p-cut-rows", CMP, "if (y < k->top || y >= k->end) n += seen", "if (0) n += seen", G),
    ("p-cut-left", CMP, "                n += seen(&p[n], open, k, x0, c0 < x1 ? c0 : x1);\n", "", G),
    ("p-cut-right", CMP, "                n += seen(&p[n], open, k, c1 > x0 ? c1 : x0, x1);\n", "", G),
    ("p-row-end", CMP, "if (y < k->b.y0 || y >= k->b.y1) continue;", "if (y < k->b.y0) continue;", G),
    ("p-end-black", CMP, "    for (x = 0; stretch(open, &x, b.x1 - b.x0, &e); x = e) p[n++] = (struct piece){ x, e, 0 };\n", "", G),
    ("p-black-x", CMP, "x < part.x1; x++) row[x] = 0;", "x <= part.x1; x++) row[x] = 0;", G),
    ("p-black-y", CMP, "for (; part.y0 < end; part.y0++) {", "for (part.y0++; part.y0 < end; part.y0++) {", G),
    ("p-frame-under", CMP, "        if (s->frame.draw) s->frame.draw(s->frame.u, k->f, 0, to, part);\n", "", G),
    ("p-frame-over", CMP, "        if (s->frame.draw) s->frame.draw(s->frame.u, k->f, 1, to, part);\n", "", G),
    ("p-order", CMP, "    while (n--) {\n", "    for (int all = n, q = 0; q < all; q++) {\n        n = q;\n", G),
    ("p-largest", CMP, "if (area(hide[i]) > area(most)) most = hide[i];", "most = hide[i];", G),
    # Survives: an empty box has no pixel to hide.
    ("p-list-hide", CMP, "            if (box_empty(hide[i])) continue;\n            if (area", "            if (area", G),
    ("p-list-full", CMP, "            if (l->n == WS_LOOK) return; ", "            if (l->n >= WS_LOOK - 1) return; ", G),
    ("p-list-end", CMP, "        if (l->n == WS_LOOK) return;\n        k.b = all;", "        if (l->n >= WS_LOOK - 1) return;\n        k.b = all;", G),
    ("p-list-rest", CMP, "        if (area(most) == area(all)) continue;\n", "        if (n) continue;\n", G),
    ("p-wide", CMP, "x < b.x1; x += WIDE) {", "x < b.x0 + 1; x += WIDE) {", G),
    # ---- scene.c: order, what is shown, which windows are drawn ----
    ("w-order-self", SCN, "    if (under == f || under == f->above) return; ", "    if (under == f->above) return; ", G),
    ("w-order-there", SCN, "    if (under == f || under == f->above) return; ", "    if (under == f) return; ", G),
    ("w-order-damage", SCN, "    scene_damage(s, f->whole);\n    take_out(s, f);\n    put_in", "    take_out(s, f);\n    put_in", G),
    ("e-input", SCN, "(!takes_input(s, f, x, y) || box_empty(scene_picture(f)))", "(box_empty(scene_picture(f)))", G),
    ("e-input-shown", SCN, "(!takes_input(s, f, x, y) || box_empty(scene_picture(f)))", "(!takes_input(s, f, x, y))", P),
    ("w-out-picture", SCN, "{ return scene_left_out(f) ? (struct ws_box){ 0 } : picture(f); }", "{ return picture(f); }", P),
    ("w-out-opaque", SCN, "    return scene_left_out(f) ? 0 : opaque(s, f, b);", "    return opaque(s, f, b);", G),
    ("w-out-kept", SCN, ", now.left_out = o->left_out;", ";", G),
    ("e-keep-list", SCN, "now.next = o->next, now.prev = o->prev, now.waits = o->waits, ", "", P),
    ("w-shown-screen", SCN, "    return !box_empty(box_and(scene_picture(f), (struct ws_box){ 0, 0, s->w, s->h }));", "    (void)s;\n    return !box_empty(scene_picture(f));", P),
    ("w-cost-most", SCN, "if (!box_empty(b[i]) && area(b[i]) > most) most = area(b[i]);", "most += area(b[i]);", G),
    ("w-cost-empty", SCN, "if (!box_empty(b[i]) && area(b[i]) > most)", "if (area(b[i]) > most)", G),
    ("w-cost-screen", SCN, "        b[i] = box_and(b[i], screen);\n", "", G),
    ("w-cost-rest", SCN, "{ n + (rest > 0), plain", "{ n + 1, plain", G),
    ("w-cost-twice", SCN, "plain ? rest : 2 * rest }", "rest }", G),
    ("w-cost-src", SCN, "&& !c->src.w && !c->dst_w;", "&& !c->dst_w;", G),
    ("w-share", SCN, "if (has[i] || a > one) continue;", "if (has[i]) continue;", G),
    ("w-share-room", SCN, "            room -= a;\n", "", G),
    ("w-share-most", SCN, "one = room / left < most ? room / left : most;", "one = room / left;", G),
    ("w-share-area", SCN, "share(p, n, 1, room.through, room.through)", "share(p, n, 1, room.through, screen * 100)", G),
    ("w-first", SCN, "((o->first = c.through <= room.through))", "((o->first = 1))", G),
    ("w-first-room", SCN, "            room.through -= c.through;\n", "", G),
    ("w-first-boxes", SCN, "            room.boxes -= c.boxes;\n", "", G),
    ("w-top", SCN, "if (!o->windows++) out = !o->first;\n            else {", "{", G),
    ("w-opaque-area", SCN, "(c.through && o->used.through > one.through)", "(o->used.through > one.through)", G),
    ("w-no-area", SCN, " || (c.through && o->used.through > one.through)", "", G),
    ("w-damage", SCN, "    if (sum > screen) scene_damage", "    if (0) scene_damage", G),
    # ---- pace.c, session.c ----
    ("f-shown", PACE, "t.commit == s->commits && scene_shown(&w->scene, s);", "t.commit == s->commits;", P),
    ("f-prev", PACE, "        o->prev = w->pace->last;\n", "        o->prev = 0;\n", P),
    ("f-tail", PACE, "        w->pace->last = s;\n", "        if (!w->pace->last) w->pace->last = s;\n", P),
    ("f-out-last", PACE, "    else p->last = o->prev;\n", "", P),
    ("f-out-waits", PACE, "    else p->last = o->prev;\n    o->waits = 0;", "    else p->last = o->prev;", P),
    ("f-room", PACE, "session_room(w, ch->c, sizeof *o, ch->op, s->id)", "heap_alloc(sizeof *o, &ch->c->room)", B),
    ("k-no-room", SES, "    if (!p) {\n        session_fail(w, c, WIN_E_MEMORY, op, id, \"too much for one program\");\n        return 0;\n    }\n", "", S),
    # ---- pace.c ----
    ("f-window", PACE, "    p->window = PACE_WINDOW_NS;\n", "", P),
    ("f-next-now", PACE, "uint64_t k = now / p->every + 1;", "uint64_t k = now / p->every;", P),
    ("f-next-twice", PACE, "    return k > p->made ? k : p->made + 1;", "    return k;", P),
    ("f-chosen", PACE, "if (p->every && !p->next) p->next", "if (p->every) p->next", P),
    ("f-forgotten", PACE, "        p->next = 0;\n        return WS_NEVER;", "        return WS_NEVER;", P),
    ("f-never", PACE, "    if (!w->scene.damage.n && !p->waiting) {", "    if (!w->scene.damage.n) {", P),
    ("f-busy", PACE, "    return t > w->show_after ? t : w->show_after;", "    return t;", P),
    ("f-early", PACE, "p->next * p->every - p->window : 0;", "p->next * p->every : 0;", P),
    ("f-made", PACE, "    if (p->next) p->made = p->next;\n", "", P),
    # Survives: the wait before the next frame finds nothing to do and forgets it too.
    ("f-made-next", PACE, "    if (p->next) p->made = p->next;\n    p->next = 0;\n", "    if (p->next) p->made = p->next;\n", P),
    ("f-last", PACE, "int shown = t.commit == s->commits && ", "int shown = ", P),
    ("f-want-shown", PACE, "if (t.want & WIN_WANT_SHOWN) {", "if (1) {", P),
    ("f-want-draw", PACE, "if (t.want & WIN_WANT_DRAW) {", "if (1) {", P),
    ("f-time", PACE, "            e.time = time;\n            out_put", "            out_put", P),
    ("f-time-never", PACE, "e.time = shown ? time : 0;", "e.time = time;", P),
    ("f-flags", PACE, "            e.flags = 0;\n", "", P),
    ("f-first", PACE, "        session_answered(s, 0);\n", "        session_answered(s, s->nframes - 1);\n", P),
    ("f-asked-again", PACE, "    if (!s->nframes || o->waits) return;", "    if (!s->nframes) return;", P) ,
    ("f-out-prev", PACE, "    if (o->next) o->next->pace_own->prev = o->prev;\n", "    if (o->next) ;\n", P),
    ("f-out-first", PACE, "    else p->waiting = o->next;\n", "", P),
    ("f-out-next", PACE, "    if (o->prev) o->prev->pace_own->next = o->next;\n    else p->waiting", "    if (!o->prev) p->waiting", P),
    ("f-gone-waits", PACE, "        done_waiting(w->pace, o);\n        heap_free", "        heap_free", P),
    ("f-gone-kept", PACE, "        heap_free(o, &ch->c->room);\n", "", P),
    ("f-cleared", PACE, "            *o = (struct pace_surface){ 0 };\n", "", P),
    ("f-few", PACE, "if (p->n >= PACE_RECENT) set_window(p);", "set_window(p);", P),
    ("f-top", PACE, "p->window = top[3] + PACE_SLACK_NS;", "p->window = top[2] + PACE_SLACK_NS;", P),
    ("f-top-order", PACE, "                v = t;\n", "", P),
    ("f-slack", PACE, "p->window = top[3] + PACE_SLACK_NS;", "p->window = top[3];", P),
    ("f-most", PACE, "    if (p->window > p->every * 3 / 4) p->window = p->every * 3 / 4;\n", "", P),
    ("f-recent", PACE, "p->recent[p->n++ % PACE_RECENT] = t2 - t0;", "p->recent[p->n++ % PACE_RECENT] = t1 - t0;", P),
    ("f-drawn", PACE, "    if (drawn) {", "    if (1) {", P),
    ("f-kinds", PACE, "{ t1 - t0, t2 - t1, t2 - t0 }", "{ t2 - t1, t2 - t1, t2 - t0 }", P),
    ("f-step-top", PACE, "    if (us >> 20) return PACE_STEPS - 1; ", "    ", P),
    ("f-step", PACE, "    return (e - 4) * 16 + (uint32_t)(us >> (e - 4));", "    return (e - 4) * 16 + (uint32_t)(us >> (e - 4)) - 1;", P),
    ("f-step-end", PACE, "((i % 16 + 17) << e) - 1", "((i % 16 + 16) << e)", P),
    ("f-share", PACE, "* percent + 99) / 100;", "* percent) / 100;", P),
    # ---- main.c: frames ----
    ("m-early", MAIN, "    if (due == WS_NEVER || w->now < due) return;", "    if (due == WS_NEVER) return;", P),
    ("m-nobody", MAIN, "        pace_made(w, 0, t0, t0, t0);\n", "", P),
    ("m-made", MAIN, "        pace_made(w, 1, t0, t1, t2);\n", "", P),
    ("m-pace-route", MAIN, "    pace_change(w, ch);\n", "", P),
    ("m-deadline-show", MAIN, "    uint64_t t = pace_due(w); ", "    uint64_t t = WS_NEVER; ", P),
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
    for f in SRC + ["tests/host/g9/%s.c" % t for t in sorted(set(S + C + H + G[1:] + P + O + B))]:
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
