/* The window server's events on their way out (outq.c): what is joined and what
 * isn't, against a model; the limits; and the pings. Our own code. */
#include "ws_prog.h"


static struct ws_client *C;            /* A's side of it in the server */
static void none(void) { fake.no_send = 1 << 30; }     /* the kernel takes nothing for now */
static void again(void) {
    fake.no_send = 0;
    C->out.retry = 0;
}
static void start(void) {
    up();
    in(&A, 100);
    C = ws.client[0];
}
static void stop(void) {
    fake.no_send = 0;
    end(&A);
    down();
}
#define EV(op, member, ...) out_put(&ws, C, op, &(union win_fixed){ .member = { __VA_ARGS__ } }, 0, 0, -1)

/* Everything p got, record by record. */
#define GOT 70000
static struct { uint16_t op; union win_fixed f; } got[GOT];
static int ngot, packets;
static void take(struct prog *p) {
    int32_t fds[WIN_PACKET_FDS];
    ngot = packets = 0;
    for (;;) {
        struct c2o_msg m = { (uint64_t)(uintptr_t)p->in, sizeof p->in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        if (sys_channel_read(p->ch, &m, 0)) return;
        packets++;
        struct win_reader rd;
        struct win_record rec;
        win_reader_init(&rd, WIN_DIR_EVENT, p->in, m.len, fds, m.nfds);
        CHECK(win_check_packet(&rd) == WIN_C_OK);
        while (win_next(&rd, &rec) == WIN_C_OK && ngot < GOT) {
            got[ngot].op = rec.op;
            got[ngot++].f = rec.f;
        }
        for (uint64_t i = 0; i < m.nfds; i++) sys_close(fds[i]);
    }
}
static const char *ops(void) {
    static char line[4096];
    size_t n = 0;
    line[0] = 0;
    for (int i = 0; i < ngot && n < 4000; i++)
        n += (size_t)snprintf(line + n, sizeof line - n, "%s%s", n ? " " : "", win_msg_find(&win_table, got[i].op)->name + 4);
    return line;
}
static void flushed(void) {
    again();
    out_send(&ws, C);
    take(&A);
}

static void test_joins(void) {
    start();
    none();
    /* Moves: the last one is what counts, but a button in between keeps them
     * apart. What isn't about input doesn't. */
    EV(WIN_POINTER, pointer, .surface = 1, .serial = 1, .what = WIN_PTR_ENTER, .x = 1);
    EV(WIN_POINTER, pointer, .surface = 1, .serial = 2, .time = 5, .what = WIN_PTR_MOVE, .x = 2, .y = 7);
    EV(WIN_DONE, token, .token = 1);
    EV(WIN_POINTER, pointer, .surface = 1, .serial = 3, .time = 6, .what = WIN_PTR_MOVE, .x = 3, .y = 8);
    EV(WIN_BUTTON, button, .surface = 1, .serial = 4, .button = 1, .down = 1, .clicks = 1);
    EV(WIN_POINTER, pointer, .surface = 1, .serial = 5, .what = WIN_PTR_MOVE, .x = 4);
    EV(WIN_POINTER, pointer, .surface = 2, .serial = 6, .what = WIN_PTR_MOVE, .x = 5);
    EV(WIN_POINTER, pointer, .surface = 2, .serial = 7, .what = WIN_PTR_LEAVE, .x = 6);
    flushed();
    CHECK_STR(ops(), "POINTER DONE POINTER BUTTON POINTER POINTER POINTER PING");
    CHECK(got[2].f.pointer.x == 3 && got[2].f.pointer.y == 8 && got[2].f.pointer.time == 6 && got[2].f.pointer.serial == 3);
    CHECK(got[4].f.pointer.x == 4 && got[5].f.pointer.x == 5 && packets == 1);

    /* Added up, and never past what the protocol can say. */
    none();
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 1, .time = 1, .phase = WIN_SCROLL_BEGIN);
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 2, .time = 2, .phase = WIN_SCROLL_MOVE, .dx = 5, .dy = -3, .steps_x = 1, .steps_y = 2);
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 3, .time = 3, .phase = WIN_SCROLL_MOVE, .dx = 7, .dy = -WIN_FX_MAX, .steps_x = 3,
       .steps_y = INT32_MAX);
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 4, .phase = WIN_SCROLL_MOVE, .dx = 1, .mods = WIN_MOD_CTRL);
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 5, .phase = WIN_SCROLL_MOVE, .dx = 2, .mods = WIN_MOD_CTRL, .inverted = 1);
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 6, .phase = WIN_SCROLL_WHEEL, .dx = 1);
    EV(WIN_SCROLL, scroll, .surface = 1, .serial = 7, .phase = WIN_SCROLL_WHEEL, .dx = 1);
    EV(WIN_RELATIVE, relative, .surface = 1, .time = 1, .dx = WIN_FX_MAX - 1, .dy = 1, .raw_dx = 2, .raw_dy = 3);
    EV(WIN_RELATIVE, relative, .surface = 1, .time = 2, .dx = 5, .dy = 1, .raw_dx = -WIN_FX_MAX, .raw_dy = 4);
    EV(WIN_RELATIVE, relative, .surface = 1, .time = 3, .dx = -2, .dy = 1, .raw_dx = -WIN_FX_MAX, .raw_dy = 4);
    EV(WIN_RELATIVE, relative, .surface = 2, .time = 4, .dx = 9);
    flushed();
    CHECK_STR(ops(), "SCROLL SCROLL SCROLL SCROLL SCROLL SCROLL RELATIVE RELATIVE");
    const struct win_scroll *s = &got[1].f.scroll;
    CHECK(s->dx == 12 && s->dy == -WIN_FX_MAX && s->steps_x == 4 && s->steps_y == WIN_FX_MAX && s->time == 3 && s->serial == 3);
    CHECK(got[2].f.scroll.dx == 1 && got[3].f.scroll.dx == 2);
    const struct win_relative *r = &got[6].f.relative;
    CHECK(r->dx == WIN_FX_MAX - 2 && r->dy == 3 && r->raw_dx == -WIN_FX_MAX && r->raw_dy == 11 && r->time == 3);

    /* What says how things are now: the newest counts. The screen and the
     * settings stay where they were, so what comes after them still knows them. */
    none();
    EV(WIN_SETTINGS, settings, .text_scale = 256, .pointer_scale = 256, .repeat_ms = 1, .flags = WIN_PREF_DARK);
    out_put(&ws, C, WIN_OUTPUT, &(struct win_output){ .id = WS_OUTPUT_ID, .scale = 256, .px_w = 10 }, "ab", 2, -1);
    EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 1, .scale = 256, .output = WS_OUTPUT_ID);
    EV(WIN_CONFIGURE, configure, .surface = 2, .serial = 1, .scale = 256, .output = WS_OUTPUT_ID);
    EV(WIN_FRAME_DRAW, frame_event, .surface = 1, .token = 1);
    EV(WIN_FRAME_SHOWN, frame_event, .surface = 1, .token = 1);
    EV(WIN_FRAME_DRAW, frame_event, .surface = 1, .token = 2);
    EV(WIN_FRAME_SHOWN, frame_event, .surface = 1, .token = 2);
    EV(WIN_FRAME_DRAW, frame_event, .surface = 2, .token = 9);
    EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 2, .scale = 256, .output = WS_OUTPUT_ID);
    out_put(&ws, C, WIN_OUTPUT, &(struct win_output){ .id = WS_OUTPUT_ID, .scale = 256, .px_w = 20 }, "cd", 2, -1);
    out_put(&ws, C, WIN_OUTPUT, &(struct win_output){ .id = WS_OUTPUT_ID + 1, .scale = 256, .px_w = 30 }, "ef", 2, -1);
    out_put(&ws, C, WIN_OUTPUT, &(struct win_output){ .id = WS_OUTPUT_ID + 1, .scale = 256, .px_w = 40 }, "a longer name", 13, -1);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .flags = WIN_OUT_GONE);
    EV(WIN_SETTINGS, settings, .text_scale = 256, .pointer_scale = 256, .repeat_ms = 2);
    flushed();
    CHECK_STR(ops(), "SETTINGS OUTPUT CONFIGURE FRAME_SHOWN FRAME_DRAW FRAME_SHOWN FRAME_DRAW CONFIGURE OUTPUT OUTPUT OUTPUT");
    CHECK(got[0].f.settings.repeat_ms == 2 && got[1].f.output.px_w == 20 && got[2].f.configure.surface == 2);
    CHECK(got[4].f.frame_event.token == 2 && got[6].f.frame_event.token == 9 && got[7].f.configure.serial == 2);
    CHECK(got[8].f.output.px_w == 30 && got[9].f.output.px_w == 40 && got[10].f.output.flags == WIN_OUT_GONE);
    /* A screen that goes doesn't take the place of the word that it is there. */
    none();
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .scale = 256, .px_w = 1);
    EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 1, .scale = 256, .output = WS_OUTPUT_ID + 1);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .flags = WIN_OUT_GONE);
    flushed();
    CHECK_STR(ops(), "OUTPUT CONFIGURE OUTPUT");
    CHECK(got[0].f.output.px_w == 1);
    /* Nor does one that comes back take the place of what was before it went;
     * another screen's going is no matter. */
    none();
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID, .scale = 256, .px_w = 1);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .scale = 256, .px_w = 2);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .flags = WIN_OUT_GONE);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .scale = 256, .px_w = 3);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID + 1, .scale = 256, .px_w = 4);
    EV(WIN_OUTPUT, output, .id = WS_OUTPUT_ID, .scale = 256, .px_w = 5);
    flushed();
    CHECK_STR(ops(), "OUTPUT OUTPUT OUTPUT OUTPUT");
    CHECK(got[0].f.output.px_w == 5 && got[1].f.output.px_w == 2 && got[2].f.output.flags == WIN_OUT_GONE &&
          got[3].f.output.px_w == 4);
    /* What is on its way isn't changed any more. */
    EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 3, .scale = 256);
    out_send(&ws, C);
    EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 4, .scale = 256);
    out_send(&ws, C);
    take(&A);
    CHECK_STR(ops(), "CONFIGURE CONFIGURE");
    CHECK(packets == 2);
    stop();
}

/* ---- the limits ---- */
static void test_full(void) {
    start();
    none();
    /* 1,024 events wait; the next one is one too many. */
    for (int i = 0; i < 1024; i++) EV(WIN_DONE, token, .token = (uint64_t)i);
    CHECK(!C->over && fake.no_send == 1 << 30);         /* nobody was asked to take any yet */
    /* What is joined takes no room. */
    again();
    out_send(&ws, C);
    take(&A);
    CHECK(ngot == 1024 && packets == 1 && got[1023].f.token.token == 1023);
    none();
    for (int i = 0; i < 1023; i++) EV(WIN_DONE, token, .token = (uint64_t)i);
    for (int i = 1; i < 5000; i++) EV(WIN_CONFIGURE, configure, .surface = 1, .serial = (uint32_t)i, .scale = 256);
    CHECK(!C->over);
    EV(WIN_DONE, token, .token = 1);
    CHECK(C->over);
    turn();
    CHECK(ws.nclients == 0);
    end(&A);
    fake.no_send = 0;
    /* The same when there is room in the channel: nothing is lost, in order. */
    in(&A, 100);
    C = ws.client[0];
    for (int i = 0; i < 60000; i++) EV(WIN_DONE, token, .token = (uint64_t)i);
    out_send(&ws, C);
    take(&A);
    int same = 1;
    for (int i = 0; i < ngot; i++) same &= got[i].op == WIN_DONE && got[i].f.token.token == (uint64_t)i;
    CHECK(ngot == 60000 && same && !C->over);
    /* Bytes: 128 KiB of keys with long texts, in packets of at most 64 KiB. */
    static char text[WIN_MAX_TEXT];
    memset(text, 'x', sizeof text);
    size_t each = sizeof(struct win_text_commit) + sizeof text;
    int fit = (int)((128u << 10) / each);
    none();
#define TEXT() out_put(&ws, C, WIN_TEXT_COMMIT, &(struct win_text_commit){ .surface = 1 }, text, sizeof text, -1)
    for (int i = 0; i < fit; i++) TEXT();
    CHECK(!C->over);
    flushed();
    CHECK(ngot == fit + 1 && packets == 2);             /* and the PING */
    none();
    for (int i = 0; i < fit; i++) TEXT();
    CHECK(!C->over);
    TEXT();
    CHECK(C->over);
    out_drop(&ws, C);
    again();
    turn();
    end(&A);
    /* A packet that is taken makes room for as much again, wherever the rest is. */
    in(&A, 100);
    C = ws.client[0];
    int left = 0, lost = 0;
    for (int i = 0; i < 400; i++) {
        none();
        for (int k = 0; k < 7; k++) TEXT();
        EV(WIN_DONE, token, .token = 1);
        left += 8;
        if (i % 3 == 0) {
            C->pong = C->out.ping;
            flushed();
            for (int k = 0; k < ngot; k++) left -= got[k].op != WIN_PING;
            lost |= left;
        }
    }
    CHECK(!lost && !C->over);
    stop();
    /* Descriptors: 16, then one more ends it, and all are closed. */
    start();
    int32_t pipe = fake_pipe();
    int before = fake_left();
    none();
    for (int i = 0; i < 16; i++) out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, fake_dup(pipe));
    CHECK(!C->over && fake_left() == before + 16);
    flushed();
    CHECK(ngot == 17 && packets == 1 && fake_left() == before);
    none();
    for (int i = 0; i < 17; i++) out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, fake_dup(pipe));
    CHECK(C->over && fake_left() == before + 16);
    /* One that is over is told nothing more. */
    out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, fake_dup(pipe));
    CHECK(fake_left() == before + 16);
    sys_close(pipe);
    stop();
    /* The descriptor goes with its own packet, also when two are needed. */
    start();
    pipe = fake_pipe();
    none();
    for (int i = 0; i < 20; i++) TEXT();
    out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, fake_dup(pipe));
    flushed();
    CHECK(ngot == 22 && packets == 2 && got[20].op == WIN_OFFER_SEND);
    sys_close(pipe);
    stop();
}

/* Of two packets only the first is taken for now: what is in the second waits,
 * and what comes later joins that alone. */
static void test_half(void) {
    static char text[WIN_MAX_TEXT];
    memset(text, 'y', sizeof text);
    for (int more = 0; more < 2; more++) {
        start();
        int32_t pipe = fake_pipe(), shm = fake_shm(4096);
        none();
        EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 1, .scale = 256);
        EV(WIN_SETTINGS, settings, .text_scale = 256, .pointer_scale = 256, .repeat_ms = 1);
        out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 1 }, 0, 0, fake_dup(pipe));
        for (int i = 0; i < 17; i++) TEXT();
        out_put(&ws, C, WIN_OFFER_SEND, &(struct win_offer_io){ .id = 1, .transfer = 2 }, 0, 0, fake_dup(shm));
        EV(WIN_CONFIGURE, configure, .surface = 2, .serial = 1, .scale = 256);
        EV(WIN_DONE, token, .token = 1);
        again();
        fake.skip_send = fake.no_send = 1;
        out_send(&ws, C);
        CHECK(C->out.from && C->out.retry && C->out.nfds == 1);
        EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 2, .scale = 256);
        EV(WIN_SETTINGS, settings, .text_scale = 256, .pointer_scale = 256, .repeat_ms = 2);
        if (more) EV(WIN_CONFIGURE, configure, .surface = 2, .serial = 2, .scale = 256);
        else {                         /* so many that the rest has to move to the front, but isn't joined */
            for (int i = 0; i < 1010; i++) EV(WIN_DONE, token, .token = 3);
            CHECK(!C->out.from && !C->over);
        }
        int32_t fds[WIN_PACKET_FDS];
        struct c2o_msg m = { (uint64_t)(uintptr_t)A.in, sizeof A.in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        CHECK(!sys_channel_read(A.ch, &m, 0) && m.nfds == 1);
        CHECK(((struct win_configure *)(void *)A.in)->serial == 1);     /* as it was when it was sent */
        sys_close(fds[0]);
        again();
        out_send(&ws, C);
        m = (struct c2o_msg){ (uint64_t)(uintptr_t)A.in, sizeof A.in, (uint64_t)(uintptr_t)fds, WIN_PACKET_FDS, 0, 0 };
        CHECK(!sys_channel_read(A.ch, &m, 0) && m.nfds == 1);
        long at = sys_mmap(0, 4096, C2O_PROT_READ, C2O_MAP_SHARED, fds[0], 0);      /* the second one's */
        CHECK(at > 0);
        if (at > 0) sys_munmap((uint64_t)at, 4096);
        sys_close(fds[0]);
        struct win_reader rd;
        struct win_record rec;
        win_reader_init(&rd, WIN_DIR_EVENT, A.in, m.len, fds, m.nfds);
        CHECK(win_check_packet(&rd) == WIN_C_OK);
        ngot = 0;
        while (win_next(&rd, &rec) == WIN_C_OK) {
            got[ngot].op = rec.op;
            got[ngot++].f = rec.f;
        }
        if (more) {
            CHECK_STR(ops(), "TEXT_COMMIT OFFER_SEND DONE PING CONFIGURE SETTINGS CONFIGURE");
            CHECK(got[4].f.configure.surface == 1 && got[6].f.configure.surface == 2 && got[6].f.configure.serial == 2);
        } else {
            CHECK(ngot == 7 + 1010 && got[1].op == WIN_OFFER_SEND && got[2].f.configure.surface == 2 && got[ngot - 1].f.token.token == 3);
        }
        sys_close(pipe);
        sys_close(shm);
        stop();
    }
}
/* The last word is the last. */
static void test_last(void) {
    start();
    session_fail(&ws, C, WIN_E_LIMIT, 0, 0, "enough");
    EV(WIN_KEY, key, .surface = 1);
    out_send(&ws, C);
    take(&A);
    CHECK_STR(ops(), "FATAL");
    stop();
}

/* ---- any events at all, against a model that joins by the words of
 * win_proto.h ---- */
static uint32_t seed = 77;
static uint32_t any(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}
static struct { uint16_t op; union win_fixed f; } model[4096];
static int nmodel;
static void model_drop(int i) {
    memmove(&model[i], &model[i + 1], (size_t)(--nmodel - i) * sizeof model[0]);
}
static int32_t most(int64_t v) { return v > WIN_FX_MAX ? WIN_FX_MAX : v < -WIN_FX_MAX ? -WIN_FX_MAX : (int32_t)v; }
static void model_put(uint16_t op, union win_fixed *f) {
    int last = nmodel - 1;             /* the last event that has to do with input */
    while (last >= 0 && model[last].op < WIN_FOCUS) last--;
    const union win_fixed *l = last >= 0 && model[last].op == op ? &model[last].f : 0;
    if (op == WIN_SETTINGS)
        for (int i = 0; i < nmodel; i++)
            if (model[i].op == op) {
                model[i].f = *f;
                return;
            }
    if (op == WIN_CONFIGURE || op == WIN_FRAME_DRAW)
        for (int i = 0; i < nmodel; i++)
            if (model[i].op == op && model[i].f.id.id == f->id.id) model_drop(i--);
    if (op == WIN_POINTER && l && l->pointer.what == WIN_PTR_MOVE && f->pointer.what == WIN_PTR_MOVE &&
        l->pointer.surface == f->pointer.surface)
        model_drop(last);
    if (op == WIN_SCROLL && l && l->scroll.phase == WIN_SCROLL_MOVE && f->scroll.phase == WIN_SCROLL_MOVE &&
        l->scroll.surface == f->scroll.surface && l->scroll.mods == f->scroll.mods && l->scroll.inverted == f->scroll.inverted) {
        f->scroll.dx = most((int64_t)f->scroll.dx + l->scroll.dx);
        f->scroll.dy = most((int64_t)f->scroll.dy + l->scroll.dy);
        f->scroll.steps_x = most((int64_t)f->scroll.steps_x + l->scroll.steps_x);
        f->scroll.steps_y = most((int64_t)f->scroll.steps_y + l->scroll.steps_y);
        model_drop(last);
    }
    if (op == WIN_RELATIVE && l && l->relative.surface == f->relative.surface) {
        f->relative.dx = most((int64_t)f->relative.dx + l->relative.dx);
        f->relative.dy = most((int64_t)f->relative.dy + l->relative.dy);
        f->relative.raw_dx = most((int64_t)f->relative.raw_dx + l->relative.raw_dx);
        f->relative.raw_dy = most((int64_t)f->relative.raw_dy + l->relative.raw_dy);
        model_drop(last);
    }
    model[nmodel].op = op;
    model[nmodel++].f = *f;
}
static void test_model(void) {
    int wrong = 0, joined = 0, rounds = 0;
    start();
    none();
    for (int i = 0; i < 300000 && !wrong; i++) {
        union win_fixed f = { .h = { 0 } };
        uint16_t op;
        uint32_t s = 1 + any(3);
        int32_t big = any(9) ? (int32_t)any(2000) - 1000 : any(2) ? WIN_FX_MAX - (int32_t)any(9) : -WIN_FX_MAX;
        uint64_t t = (uint64_t)i + 1;
        switch (any(12)) {
        case 0: case 1:
            op = WIN_POINTER;
            f.pointer = (struct win_pointer){ .surface = s, .serial = (uint32_t)i, .time = t, .what = any(5) ? 2 : 1 + 2 * any(2), .x = big, .y = i };
            break;
        case 2: case 3:
            op = WIN_SCROLL;
            f.scroll = (struct win_scroll){ .surface = s, .serial = (uint32_t)i, .time = t, .phase = any(5) ? WIN_SCROLL_MOVE : 1 + any(5),
                                            .mods = any(4) == 0, .dx = big, .dy = -big, .steps_x = i, .steps_y = big, .inverted = any(6) == 0 };
            break;
        case 4: case 5:
            op = WIN_RELATIVE;
            f.relative = (struct win_relative){ .surface = s, .time = t, .dx = big, .dy = 1, .raw_dx = -big, .raw_dy = big };
            break;
        case 6: op = WIN_CONFIGURE; f.configure = (struct win_configure){ .surface = s, .serial = 1 + (uint32_t)i, .scale = 256 }; break;
        case 7: op = WIN_FRAME_DRAW; f.frame_event = (struct win_frame_event){ .surface = s, .token = t }; break;
        case 8: op = WIN_FRAME_SHOWN; f.frame_event = (struct win_frame_event){ .surface = s, .token = t }; break;
        case 9:
            if (any(4)) continue;
            op = WIN_BUTTON;
            f.button = (struct win_button){ .surface = s, .serial = (uint32_t)i, .button = 1, .clicks = 1 };
            break;
        case 10: op = WIN_DONE; f.token.token = t; break;
        default: op = WIN_SETTINGS; f.settings = (struct win_settings){ .text_scale = 256, .pointer_scale = 256, .repeat_ms = (uint32_t)i };
        }
        int n = nmodel;
        out_put(&ws, C, op, &f, 0, 0, -1);
        model_put(op, &f);
        joined += nmodel <= n;
        if (nmodel < 900 && any(400)) continue;
        flushed();
        rounds++;
        int k = 0;
        for (int g = 0; g < ngot && !wrong; g++) {
            if (got[g].op == WIN_PING) {
                C->pong = got[g].f.token.token;
                continue;
            }
            union win_fixed *want = &model[k].f;
            const struct win_msg *m = win_msg_find(&win_table, got[g].op);
            want->h = got[g].f.h;
            wrong |= k >= nmodel || got[g].op != model[k].op || memcmp(want, &got[g].f, m->now) != 0;
            k++;
        }
        wrong |= k != nmodel || C->over;
        nmodel = 0;
        fake.now += 100000000;
        ws.now = fake.now;
        none();
    }
    CHECK(!wrong && joined > 50000 && rounds > 300);
    printf("queue: 300000 events, %d joined, %d rounds\n", joined, rounds);
    stop();
}

/* ---- pings ---- */
#define S 1000000000ull
static void pass(uint64_t ns) {        /* time goes by, and the server has its turn */
    fake.now += ns;
    CHECK(turn());
}
static void test_ping(void) {
    start();
    uint64_t t0 = fake.now;
    /* Nobody asks a program that got nothing to react to, however long. */
    pass(S);
    pass(10 * S);
    EV(WIN_DONE, token, .token = 1);
    EV(WIN_CONFIGURE, configure, .surface = 1, .serial = 1, .scale = 256);
    pass(S);
    take(&A);
    CHECK_STR(ops(), "DONE CONFIGURE");
    CHECK(turn() && fake.deadline == WS_NEVER);
    /* Input: a ping goes with it. */
    EV(WIN_KEY, key, .surface = 1, .serial = 1);
    pass(0);
    take(&A);
    CHECK_STR(ops(), "KEY PING");
    uint64_t first = got[1].f.token.token, sent = ws.now;
    CHECK(turn() && fake.deadline == sent + 5 * S);
    /* One at a time. */
    EV(WIN_CLOSE, id, .id = 1);
    pass(2 * S);
    take(&A);
    CHECK_STR(ops(), "CLOSE");
    /* A wrong answer is none. */
    PUT(&A, WIN_PONG, token, .token = first + 1);
    go(&A);
    pass(3 * S - 1);
    CHECK(!C->silent && fake.deadline == sent + 5 * S);
    pass(1);
    CHECK(C->silent && ws.nclients == 1);
    CHECK(turn() && fake.deadline == WS_NEVER);         /* it is known by now: nothing to wake up for */
    /* It answers after all. What it got meanwhile asks again. */
    PUT(&A, WIN_PONG, token, .token = first);
    go(&A);
    pass(S);
    CHECK(!C->silent);
    take(&A);
    CHECK_STR(ops(), "PING");
    CHECK(got[0].f.token.token != first);
    sent = ws.now;
    PUT(&A, WIN_PONG, token, .token = got[0].f.token.token);
    go(&A);
    pass(1);
    CHECK(turn() && fake.deadline == WS_NEVER);
    /* At most one a second, and the last input isn't forgotten. */
    EV(WIN_KEY, key, .surface = 1, .serial = 2);
    pass(S / 2);
    take(&A);
    CHECK_STR(ops(), "KEY");
    CHECK(turn() && fake.deadline == sent + S);
    fake.now = sent + S;
    CHECK(turn());
    take(&A);
    CHECK_STR(ops(), "PING");
    PUT(&A, WIN_PONG, token, .token = got[0].f.token.token);
    go(&A);
    pass(1);
    CHECK(turn() && fake.deadline == WS_NEVER && !C->silent && ws.nclients == 1);
    CHECK(fake.now > t0);
    /* One that doesn't read isn't answering either: its PING waits here. */
    none();
    pass(S);
    EV(WIN_KEY, key, .surface = 1, .serial = 3);
    pass(0);
    for (int i = 0; i < 6; i++) pass(S);
    CHECK(C->silent && ws.nclients == 1);
    stop();
}

/* The process that connected is gone, but another one holds its end of the
 * channel open: found out with the next thing there is to tell it, and not before: who
 * holds the channel would see when the server woke up for something else. */
static void test_held(void) {
    start();
    window(&A, 1);
    picture(&A, 1, 100, 60);
    attach(&A, 1, 1);
    commit(&A, 1);
    go(&A);
    pass(2 * S);
    SHOWS({ 1, 110, 70, 100, 60 });
    fake.dead = 100;
    CHECK(turn() && fake.deadline == WS_NEVER);         /* nobody is woken up to look */
    CHECK(ws.nclients == 1);
    for (int i = 0; i < 5; i++) pass(S);
    CHECK(ws.nclients == 1);
    fake.dead = 0;
    EV(WIN_KEY, key, .surface = 1, .serial = 3);
    pass(0);
    unsigned alives = fake.alives;
    fake.dead = 100;
    fake.now += S - 1;
    EV(WIN_KEY, key, .surface = 1, .serial = 4);
    CHECK(turn() && fake.alives == alives && ws.nclients == 1);    /* once a second is often enough */
    fake.now++;
    EV(WIN_KEY, key, .surface = 1, .serial = 5);
    pass(0);
    pass(0);
    CHECK(fake.alives == alives + 1 && ws.nclients == 0);
    BLACK();
    end(&A);
    /* The same while its queue waits for a channel that is full: that it still waits is nothing new. */
    fake.dead = 0;
    in(&A, 100);
    C = ws.client[0];
    for (int i = 0; i < 1000 && !out_waits(C); i++) {
        EV(WIN_DONE, token, .token = 1);
        pass(S);
    }
    CHECK(out_waits(C));
    alives = fake.alives;
    fake.dead = 100;
    for (int i = 0; i < 5; i++) pass(S);
    CHECK(fake.alives == alives && ws.nclients == 1);
    EV(WIN_DONE, token, .token = 2);
    fake.now = C->out.looked + S - 1;
    CHECK(turn() && fake.alives == alives);             /* too early; and then that is not new any more either */
    for (int i = 0; i < 3; i++) pass(S);
    CHECK(fake.alives == alives && ws.nclients == 1);
    EV(WIN_DONE, token, .token = 3);
    pass(0);
    pass(0);
    CHECK(fake.alives == alives + 1 && ws.nclients == 0);
    end(&A);
    /* The other end of the way: it is there, just not talking. */
    fake.dead = 0;
    in(&A, 100);
    C = ws.client[0];
    for (int i = 0; i < 9; i++) pass(S);
    CHECK(ws.nclients == 1 && !C->silent);
    stop();
}

/* There was no memory to read its next packet, so that is tried again later. That its channel has room for its
 * events is told at once all the same: else they would come whenever the server wakes up, for a key say. */
static void test_slow(void) {
    start();
    for (int i = 0; i < 1000 && !out_waits(C); i++) {
        PUT(&A, WIN_SYNC, token, .token = 1);
        go(&A);
        CHECK(turn());
    }
    PUT(&A, WIN_SYNC, token, .token = 2);
    go(&A);
    fake.no_recv = 1;
    CHECK(turn());
    CHECK(C->read_after && out_waits(C));
    CHECK(turn());
    CHECK(fake.waited_write == 1 && fake.deadline == C->read_after);
    uint32_t left = C->out.n - C->out.from;
    take(&A);
    fake.now += 1000;                           /* long before read_after */
    CHECK(turn());
    CHECK(C->read_after && C->out.n - C->out.from < left);
    /* Nothing for it to wait for: it isn't in the list, or a packet that is there would keep us awake. */
    CHECK(turn() && !out_waits(C));
    CHECK(fake.waited == 2);
    fake.now = C->read_after;
    CHECK(turn() && !C->read_after);
    CHECK(turn() && fake.waited == 3);
    /* It goes meanwhile. */
    for (int i = 0; i < 1000 && !out_waits(C); i++) {
        EV(WIN_DONE, token, .token = 1);
        CHECK(turn());
    }
    PUT(&A, WIN_SYNC, token, .token = 3);
    go(&A);
    fake.no_recv = 1;
    CHECK(turn() && C->read_after);
    end(&A);
    CHECK(turn() && turn());
    CHECK(ws.nclients == 0);
    down();
}

int main(void) {
    test_slow();
    test_joins();
    test_full();
    test_half();
    test_last();
    test_model();
    test_ping();
    test_held();
    CHECK_DONE("test_ws_out");
}
