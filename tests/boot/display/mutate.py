#!/usr/bin/env python3
"""Mutation checks for G1-G3, on a scratch copy (never the live checkout).

  mutate.py SCRATCH_COPY [NAME-REGEX]

Each mutant changes one line of the display, virtio or input code; the
check that should catch it is rebuilt and run (a host test, or a few boot
cases through tests/boot/cases.d/display.sh). A mutant that doesn't build
proves nothing and is reported as such. Run with `nice -n 15`.
Our own code; standard library only.
"""
import os
import re
import subprocess
import sys

H = "host"
B = "boot"
# name, file, old, new, kind, what to run (host test binary, or ONLY= regex)
MUTANTS = [
    ("ring-ahead", "kernel/drivers/virtio_ring.cpp", "if (ahead > q->inflight)", "if (ahead > q->size)", H, "test_virtq"),
    ("ring-len", "kernel/drivers/virtio_ring.cpp", "(q->wlen[id] && l > q->wlen[id])", "(0)", H, "test_virtq"),
    ("ring-rolen", "kernel/drivers/virtio_ring.cpp", "if (!q->wlen[id]) l = 0;", "", H, "test_virtq"),
    ("ring-order", "kernel/drivers/virtio_ring.cpp", "            return -1;                         // readable buffers come first", "", H, "test_virtq"),
    ("ring-free", "kernel/drivers/virtio_ring.cpp", "for (uint16_t i = 1; i < n; i++)", "for (uint16_t i = 2; i < n; i++)", H, "test_virtq"),
    ("ring-head", "kernel/drivers/virtio_ring.cpp", "id >= q->size ||", "id > q->size ||", H, "test_virtq"),
    ("fw-nul", "kernel/drivers/fwcfg_dir.cpp", " || len == FWCFG_NAME_MAX) return -1;", ") return -1;", H, "test_fwcfg"),
    ("fw-count", "kernel/drivers/fwcfg_dir.cpp", "if (count > fit) count = fit;", "", H, "test_fwcfg"),
    ("fw-key", "kernel/drivers/fwcfg_dir.cpp", "if (k < FWCFG_FILE_FIRST ||", "if (k < 0x10 ||", H, "test_fwcfg"),
    ("ramfb-stride", "kernel/drivers/ramfb_cfg.cpp", "if (stride % 4 ||", "if (", H, "test_fwcfg"),
    ("gpu-offset", "kernel/drivers/virtio_gpu_proto.cpp", "put64(out + 40, offset);", "put64(out + 44, offset);", H, "test_virtio_gpu"),
    ("gpu-min", "kernel/drivers/virtio_gpu_proto.cpp", "m.r.w >= DISPLAY_MIN_SIDE &&", "", H, "test_virtio_gpu"),
    ("gpu-fence", "kernel/drivers/virtio_gpu_proto.cpp", "|| get64(resp + 8) != fence) return -1;", ") return -1;", H, "test_virtio_gpu"),
    ("gpu-short", "kernel/drivers/virtio_gpu_proto.cpp", "len < GPU_DISPLAY_INFO_BYTES ||", "len < GPU_HDR ||", H, "test_virtio_gpu"),
    ("in-scale", "kernel/drivers/input_core.cpp", "* INPUT_ABS_MAX / (static_cast", "* (INPUT_ABS_MAX - 1) / (static_cast", H, "test_input"),
    ("in-dropflag", "kernel/drivers/input_core.cpp", "if (r->lost) slot.flags", "if (0) slot.flags", H, "test_input"),
    ("in-lock", "kernel/drivers/input_core.cpp", "if (value != 1) return leds;", "if (value == 2) return leds;", H, "test_input"),
    ("in-kbd", "kernel/drivers/input_core.cpp", "bit(keys, keys_len, KEY_A)", "bit(keys, keys_len, 0)", H, "test_input"),
    ("draw-clip", "kernel/drivers/display_draw.cpp", "uint32_t maxw = s->w - r->x,", "uint32_t maxw = s->w - r->x + 1,", H, "test_display"),
    ("draw-edge", "kernel/drivers/display_draw.cpp", "if (y2 > y1 ? lhs < rhs : lhs > rhs) in = !in;", "if (y2 > y1 ? lhs <= rhs : lhs > rhs) in = !in;", H, "test_display"),
    ("draw-paint", "kernel/drivers/display_draw.cpp", "for (int r = nreg - 1; r >= 0 && hit == 8; r--)", "for (int r = 0; r < nreg && hit == 8; r++)", H, "test_display"),
    ("draw-small", "kernel/drivers/display_draw.cpp", "mark_full.w / mark_full.h < 96) m = &mark_small;", "mark_full.w / mark_full.h < 80) m = &mark_small;", H, "test_display"),
    ("run-lowest", "kernel/drivers/display_draw.cpp", "if (ok && (!found || start < best))", "if (ok && (!found || start > best))", H, "test_display"),
    ("mmio-align", "kernel/drivers/virtio_mmio.cpp", "wr(d, QUEUE_ALIGN, VQ_ALIGN);", "wr(d, QUEUE_ALIGN, 2048);", B, "^gpu-1280x800$"),
    ("mmio-featok", "kernel/drivers/virtio_mmio.cpp", "        wr(d, STATUS, ACKNOWLEDGE | DRIVER | FEATURES_OK);\n        if (!(rd(d, STATUS) & FEATURES_OK)) {", "        if (!(rd(d, STATUS) & FEATURES_OK)) {", B, "^gpu-modern-1280x800$"),
    ("mmio-devhigh", "kernel/drivers/virtio_mmio.cpp", "wr(d, QUEUE_DEVICE_LOW, static_cast<uint32_t>(used));", "wr(d, QUEUE_DEVICE_LOW, static_cast<uint32_t>(avail));", B, "^gpu-modern-1280x800$"),
    ("gpu-flushx", "kernel/drivers/virtio_gpu.cpp", "+ static_cast<uint64_t>(c.x) * 4;", ";", B, "^gpu-damage$"),
    ("gpu-order", "kernel/drivers/virtio_gpu.cpp", "rl[2 * i] = gpu_req_transfer(req(2 * i), g.res, gr, off, 0, 0);\n            rl[2 * i + 1] = gpu_req_flush(req(2 * i + 1), g.res, gr);",
     "rl[2 * i + 1] = gpu_req_transfer(req(2 * i + 1), g.res, gr, off, 0, 0);\n            rl[2 * i] = gpu_req_flush(req(2 * i), g.res, gr);", B, "^gpu-damage$"),
    ("gpu-panic", "kernel/drivers/virtio_gpu.cpp", "panic_one(gpu_req_set_scanout(g.pcmd, 0, PANIC_ID, all)) &&", "", B, "^gpu-panic$"),
    ("gpu-follow", "kernel/drivers/display.cpp", "if (w != ow || h != oh) {", "if (0) {", B, "^gpu-resize$"),
    ("gpu-event", "kernel/drivers/virtio_gpu.cpp", "        g.events = g.events + 1;          // the worker picks it up", "", B, "^gpu-resize$"),
    ("in-absmax", "kernel/drivers/virtio_input.cpp", "info.abs_max[axis] = le32(ai + 4);", "info.abs_max[axis] = le32(ai + 8);", B, "^input-tablet$"),
    ("in-leds", "kernel/drivers/input.cpp", "if (devs[i].set_leds) devs[i].set_leds(devs[i].ctx, after);", "if (devs[i].set_leds) {}", B, "^input-keys$"),
    ("in-requeue", "kernel/drivers/virtio_input.cpp", "if (requeued) virtio_kick(v, 0);", "", B, "^input-keys$"),
    ("ramfb-stride-k", "kernel/drivers/ramfb.cpp", "uint32_t stride = w * 4;", "uint32_t stride = w * 4 + 64;", B, "^ramfb-1280x800$"),
    ("fw-halves", "kernel/drivers/fwcfg.cpp", "mmio_write32(base + FWCFG_DMA, __builtin_bswap32(static_cast<uint32_t>(a >> 32)));", "mmio_write32(base + FWCFG_DMA, __builtin_bswap32(static_cast<uint32_t>(a)));", B, "^ramfb-1280x800$"),
    ("irq-loop", "kernel/drivers/virtio_mmio.cpp", "for (int round = 0; round < 64; round++) {", "for (int round = 0; round < 1; round++) {", B, "^(gpu-resize|input-keys|desktop-devices)$"),
    # G4: the console core, the keymap, the panic screen, the kernel wiring.
    ("con-scroll", "kernel/drivers/display_console_core.cpp", "(c->y0 + (r + 1) * ch + y)) + x;", "(c->y0 + r * ch + y)) + x;", H, "test_console"),
    ("con-wrap", "kernel/drivers/display_console_core.cpp", "    default:\n        if (c->wrap) newline(c, s);", "    default:", H, "test_console"),
    ("con-csi", "kernel/drivers/display_console_core.cpp", "if (b >= 0x20 && b <= 0x3f) return;", "if (b >= 0x20 && b <= 0x7e) return;", H, "test_console"),
    ("con-cursor", "kernel/drivers/display_console_core.cpp", "    cursor(c, s, false);\n    switch (b) {", "    switch (b) {", H, "test_console"),
    ("con-dirty", "kernel/drivers/display_console_core.cpp", "    glyph(s, x, y, glyph_of(c->cell[row][col]), CON_FG, CON_BG, c->scale);\n    add_dirty(c, x, y, cell_w(c), cell_h(c));", "    glyph(s, x, y, glyph_of(c->cell[row][col]), CON_FG, CON_BG, c->scale);", H, "test_console"),
    ("con-keep", "kernel/drivers/display_console_core.cpp", "int shift = keep_to - (c->rows - 1);", "int shift = keep_to - c->rows;", H, "test_console"),
    ("panic-quiet", "kernel/drivers/display_console_core.cpp", "int side_mod = q->size + 8;", "int side_mod = q->size + 4;", H, "test_console"),
    ("key-shift", "kernel/drivers/input_core.cpp", "0, 0x1b, '!', '@',", "0, 0x1b, '1', '@',", H, "test_input"),
    ("key-caps", "kernel/drivers/input_core.cpp", "if (letter && (leds & INPUT_LED_CAPS)) shift = !shift;", "", H, "test_input"),
    ("key-ctrl", "kernel/drivers/input_core.cpp", "return letter ? (c & 0x1f) : -1;", "return letter ? (c & 0x3f) : -1;", H, "test_input"),
    ("key-mods", "kernel/drivers/input_core.cpp", "return value ? mods | bit : mods & ~bit;", "return value == 1 ? mods | bit : mods & ~bit;", H, "test_input"),
    ("g4-sink", "kernel/drivers/display_console.cpp", "    console_set_screen(screen_putc);", "    (void)screen_putc;", B, "^console-ls$"),
    ("g4-flush", "kernel/drivers/display_console.cpp", "if (got) display_flush(&r, 1);", "(void)got;", B, "^console-ls$"),
    ("g4-client", "kernel/drivers/display_console.cpp", "    display_set_client(&client);", "    (void)client;", B, "^console-resize$"),
    ("g4-tty", "kernel/drivers/input.cpp", "if (typed >= 0) console_input(static_cast<char>(typed));", "(void)typed;", B, "^console-keys$"),
    ("g4-lazy", "kernel/drivers/display_console.cpp", "        repaint();\n", "        (void)repaint;\n", B, "^console-ls$"),
    ("con-repaint-row", "kernel/drivers/display_console_core.cpp", "            if (c->cell[r][k] != ' ') draw_cell(c, s, k, r);\n        return step + 1;", "        return step + 1;", H, "test_console"),
    ("g4-present", "kernel/drivers/display_console.cpp", "    display_panic_screen(&s, q, caption);\n    display_panic_present();", "    display_panic_screen(&s, q, caption);", B, "^panic-screen$"),
]


def run(cmd, cwd, env=None):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run(cmd, cwd=cwd, shell=True, env=e, capture_output=True, text=True)


def main():
    root = sys.argv[1]
    only = re.compile(sys.argv[2]) if len(sys.argv) > 2 else None
    if os.path.exists(os.path.join(root, ".git")):
        sys.exit("refusing to mutate a git checkout: give a scratch copy (rsync without .git)")
    env = {"PATH": os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin"}
    caught = survived = nobuild = 0
    for name, path, old, new, kind, check in MUTANTS:
        if only and not only.search(name):
            continue
        f = os.path.join(root, path)
        src = open(f).read()
        if src.count(old) != 1:
            print("SKIP %-14s the line is not there once" % name)
            continue
        open(f, "w").write(src.replace(old, new))
        # make 3.81 (macOS) compares mtimes in whole seconds: drop the
        # objects built from this file so the mutant is really compiled.
        stem = os.path.splitext(os.path.basename(path))[0]
        # The binaries too: one linked in the same second looks up to date.
        for o in ("build/host/display/%s.o" % stem, "build/kernel/drivers/%s.o" % stem,
                  "build/host/%s" % check, "build/c2o.elf", "build/c2o.img"):
            if os.path.exists(os.path.join(root, o)):
                os.unlink(os.path.join(root, o))
        try:
            if kind == H:
                b = run("make -j3 build/host/%s" % check, root, env)
                if b.returncode:
                    print("NOBUILD %s" % name)
                    nobuild += 1
                    continue
                r = run("build/host/%s" % check, root, env)
            else:
                b = run("make -j3 build/c2o.img", root, env)
                if b.returncode:
                    print("NOBUILD %s" % name)
                    nobuild += 1
                    continue
                r = run("sh tests/boot/cases.d/display.sh build/c2o.img", root, dict(env, ONLY=check))
            if r.returncode:
                print("caught   %s" % name, flush=True)
                caught += 1
            else:
                print("SURVIVED %s" % name, flush=True)
                survived += 1
        finally:
            open(f, "w").write(src)
            for o in ("build/host/display/%s.o" % stem, "build/kernel/drivers/%s.o" % stem):
                if os.path.exists(os.path.join(root, o)):
                    os.unlink(os.path.join(root, o))
    sys.stdout.flush()
    print("mutants: %d caught, %d survived, %d didn't build" % (caught, survived, nobuild))


if __name__ == "__main__":
    main()
