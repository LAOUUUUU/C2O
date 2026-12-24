#!/usr/bin/env python3
"""Mutation checks for G5, on a scratch copy (never the live checkout).

  mutate.py SCRATCH_COPY [NAME-REGEX]

Each mutant changes one place in the devctl core, the VFS hooks, devfs or
the kernel side of /dev/display0 and /dev/input/N; the check that should
catch it is rebuilt and run (a host test, or G5 boot cases through
tests/boot/cases.d/g5.sh). A mutant that doesn't build proves nothing and
is reported as such. Run with `nice -n 15`.
Our own code; standard library only.
"""
import os
import re
import subprocess
import sys

H = "host"
B = "boot"
CORE = "kernel/drivers/devctl_core.cpp"
VFS = "kernel/fs/vfs.c"
DEVFS = "kernel/fs/devfs.c"
KDEV = "kernel/drivers/devdisplay.cpp"
# name, file, old, new, kind, what to run (host test binary, or ONLY= regex)
MUTANTS = [
    ("core-count", CORE, "if (h.count > C2O_DISPLAY_FLUSH_MAX ||", "if (h.count > C2O_DISPLAY_FLUSH_MAX + 1 ||", H, "test_devctl"),
    ("core-len", CORE, "len != sizeof h + static_cast<size_t>(h.count) * sizeof(c2o_rect))",
     "len < sizeof h + static_cast<size_t>(h.count) * sizeof(c2o_rect))", H, "test_devctl"),
    ("core-gen", CORE, "    if (h.generation != d->gen) return C2O_ESTALE;\n", "", H, "test_devctl"),
    ("core-nobuf", CORE, "    if (!d->buf) return C2O_EINVAL;               // nothing mapped yet\n", "", H, "test_devctl"),
    ("core-clip", CORE, "r->w = min32(r->w, w - r->x);", "r->w = min32(r->w, w);", H, "test_devctl"),
    ("core-clipmin", CORE, "uint32_t cw = min32(d->bw, s.w), ch = min32(d->bh, s.h);", "uint32_t cw = d->bw, ch = d->bh;", H, "test_devctl"),
    ("core-reuse", CORE, "if (!d->buf || d->gen != i.generation) {", "if (!d->buf) {", H, "test_devctl"),
    ("core-oldput", CORE, "        if (d->buf) e->buf_put(e->ctx, d->buf);\n        *d = {", "        *d = {", H, "test_devctl"),
    ("core-closeput", CORE, "    if (d->buf) e->buf_put(e->ctx, d->buf);\n    *d = { nullptr", "    if (0) e->buf_put(e->ctx, d->buf);\n    *d = { nullptr", H, "test_devctl"),
    ("core-page", CORE, "uint64_t k = left < in_page ? left : in_page;", "uint64_t k = left < in_page + 8 ? left : in_page;", H, "test_devctl"),
    ("core-pageend", CORE, "        if (left > end - off) left = end - off;\n", "", H, "test_devctl"),
    ("core-surf", CORE, "if (r.x >= s->w || r.y >= s->h || r.w > s->w - r.x || r.h > s->h - r.y) return;",
     "if (r.x >= s->w || r.y >= s->h) return;", H, "test_devctl"),
    ("core-infolen", CORE, "if (len != sizeof(c2o_display_info)) return C2O_EINVAL;", "if (len < sizeof(c2o_display_info)) return C2O_EINVAL;", H, "test_devctl"),
    ("core-flagbits", CORE, "        if (f & ~C2O_INPUT_NONBLOCK) return C2O_EINVAL;\n", "", H, "test_devctl"),
    ("core-readcount", CORE, "    if (!n) return C2O_EINVAL;\n", "", H, "test_devctl"),
    ("core-writes", CORE, "op == C2O_DEVCTL_DISPLAY_INFO || op == C2O_DEVCTL_DISPLAY_MAP ||", "op == C2O_DEVCTL_DISPLAY_INFO ||", H, "test_devctl"),
    ("core-panic-len", CORE, "        if (len) return C2O_EINVAL;\n        e->test_panic", "        e->test_panic", H, "test_devctl"),
    ("core-namenul", CORE, "copy(o.name, info->name, sizeof o.name - 1);", "copy(o.name, info->name, sizeof o.name);", H, "test_devctl"),
    ("core-layout", CORE, "*npages = (static_cast<uint64_t>(*stride) * h + DEVCTL_PAGE - 1) / DEVCTL_PAGE;",
     "*npages = static_cast<uint64_t>(*stride) * h / DEVCTL_PAGE;", H, "test_devctl"),
    # K3: whole words. Undefined behaviour (an address not a multiple of 8) counts as caught too.
    ("k3-tail", CORE, "        while (n >= 4) one();\n    }\n    copy(d, s, n);", "        while (n >= 4) one();\n    }", H, "test_devctl"),
    ("k3-pixel", CORE, "        while (n >= 4) one();\n    }\n    copy(d, s, n);", "    }", H, "test_devctl"),
    ("k3-head", CORE, "            if (reinterpret_cast<uintptr_t>(d) % 8 && n >= 4) one();\n", "", H, "test_devctl"),
    # Survives: rows and pages end on whole pixels, so n is never 1 to 3 there.
    ("k3-short", CORE, "% 8 && n >= 4) one();", "% 8) one();", H, "test_devctl"),
    ("k3-over", CORE, "for (; n >= 64; d += 64", "for (; n >= 60; d += 64", H, "test_devctl"),
    ("k3-over8", CORE, "for (; n >= 8; d += 8", "for (; n >= 4; d += 8", H, "test_devctl"),
    ("k3-order", CORE, "o[6] = h, o[7] = j;", "o[6] = j, o[7] = h;", H, "test_devctl"),
    ("k3-alike", CORE, "if (off % 8 == 0) {", "if (off % 4 == 0) {", H, "test_devctl"),
    ("k3-four", CORE, "if (both % 4 == 0) {", "if (both % 2 == 0) {", H, "test_devctl"),
    ("vfs-open", VFS, "if (!r && v->ops->open && (r = v->ops->open(v, f->flags))) {", "if (0) {", H, "test_vfs_dev"),
    ("vfs-refuse", VFS, "    if (!r && v->ops->open && (r = v->ops->open(v, f->flags))) {\n        LOCK();\n        vnode_put(v);\n        UNLOCK();\n    }",
     "    if (!r && v->ops->open && (r = v->ops->open(v, f->flags))) {\n    }", H, "test_vfs_dev"),
    ("vfs-close", VFS, "int hook = last && v->ops->close;", "int hook = 0;", H, "test_vfs_dev"),
    ("vfs-closeall", VFS, "int hook = last && v->ops->close;", "int hook = v->ops->close != 0;", H, "test_vfs_dev"),
    ("vfs-devctl", VFS, "    if (!f->v->ops->devctl) return C2O_EINVAL;\n    return", "    if (!f->v->ops->devctl) return 0;\n    return", H, "test_vfs_dev"),
    ("devfs-dup", DEVFS, "    if (taken(d, name)) return C2O_EEXIST;\n", "", H, "test_vfs_dev"),
    ("devfs-sub", DEVFS, "if (nodes[i].dir == d && same(nodes[i].name, name, len)) v = nodes[i].v;",
     "if (same(nodes[i].name, name, len)) v = nodes[i].v;", H, "test_vfs_dev"),
    ("devfs-full", DEVFS, "    if (nnodes == DEVFS_NODES) return C2O_ENOSPC;\n    memcpy(nodes", "    if (nnodes == DEVFS_NODES + 1) return C2O_ENOSPC;\n    memcpy(nodes", H, "test_vfs_dev"),
    ("k-busy", KDEV, "if (busy || display_acquire() != 0) {", "if (display_acquire() != 0 && 0) {", B, "^g5-rules$"),
    ("k-release", KDEV, "    display_release();                       // the console comes back\n", "", B, "^g5-paint$"),
    ("k-inrelease", KDEV, "    input_release(d->st.device);             // keys type into the console again\n", "", B, "^g5-rules$"),
    # Equivalent: input_acquire refuses a second owner too.
    ("k-inbusy", KDEV, "    if (d->busy) {\n        r = C2O_EBUSY;", "    if (0) {\n        r = C2O_EBUSY;", B, "^g5-rules$"),
    # Equivalent since the review fix: a MAP whose answer can't be written
    # closes its fd again, so skipping the early check changes nothing seen.
    ("k-check", KDEV, "if (devctl_op_writes(op) && len && io_check(io, len, 1)) return C2O_EFAULT;\n    if (len && io_in(io, 0, arg, len)) return C2O_EFAULT;\n    size_t out = 0;\n    long r;",
     "if (len && io_in(io, 0, arg, len)) return C2O_EFAULT;\n    size_t out = 0;\n    long r;", B, "^g5-rules$"),
    ("k-flush", KDEV, "int ret = n ? display_flush_locked(r, n) : 0;", "int ret = (n && r) ? 0 : 0;", B, "^g5-paint$"),
    ("k-wait", KDEV, "uint64_t next = (counter_now() / per + 1) * per;", "uint64_t next = counter_now();", B, "^g5-rules$"),
    ("k-waitgen", KDEV, "    w->generation = display_generation();\n", "", B, "^g5-resize$"),
    ("k-nonblock", KDEV, "int nonblock = (d->st.flags & C2O_INPUT_NONBLOCK) != 0;", "int nonblock = 0;", B, "^g5-rules$"),
    ("k-route", "kernel/drivers/input.cpp", "input_ring_push(own ? own : &ring, &e);", "input_ring_push(&ring, &e);", B, "^g5-paint$"),
    ("k-tty", "kernel/drivers/input.cpp", "if (to_tty && e.value && !own) typed", "if (to_tty && e.value) typed", B, "^g5-mouse$"),
    ("k-gen", "kernel/drivers/display.cpp", "    generation = generation + 1;\n", "", B, "^g5-resize$"),
    # Survives: after a resize while owned the console would draw over the
    # program until its next flush; no case screendumps that moment.
    ("k-resume", "kernel/drivers/display.cpp", "    if (c && !owned) {                // G5: an owned screen keeps the client away",
     "    if (c) {                // G5: an owned screen keeps the client away", B, "^g5-resize$"),
    ("k-suspend", "kernel/drivers/display.cpp", "        owned = true;\n        if (client) client->suspend();", "        owned = true;", B, "^g5-paint$"),
    ("k-syscall", "kernel/core/syscall.c", "long r = vfs_devctl(fl, (uint32_t)f->x[1], &io, f->x[3]);",
     "long r = C2O_ENOSYS;\n    (void)io;", B, "^g5-rules$"),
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
            print("SKIP %-14s the text is not there once" % name)
            continue
        open(f, "w").write(src.replace(old, new))
        # make 3.81 compares mtimes in whole seconds: drop what was built
        # from this file, and the binaries, so the mutant is really compiled.
        stem = os.path.splitext(os.path.basename(path))[0]
        built = ["build/host/display/%s.o" % stem, "build/kernel/drivers/%s.o" % stem,
                 "build/kernel/fs/%s.o" % stem, "build/kernel/core/%s.o" % stem,
                 "build/host/%s" % check, "build/c2o.elf", "build/c2o.img"]
        for o in built:
            if os.path.exists(os.path.join(root, o)):
                os.unlink(os.path.join(root, o))
        try:
            if kind == H:
                b = run("make -j3 build/host/%s" % check, root, env)
                if b.returncode:
                    print("NOBUILD %s" % name, flush=True)
                    nobuild += 1
                    continue
                r = run("build/host/%s" % check, root, env)
            else:
                b = run("make -j3 build/c2o.img", root, env)
                if b.returncode:
                    print("NOBUILD %s" % name, flush=True)
                    nobuild += 1
                    continue
                r = run("sh tests/boot/cases.d/g5.sh build/c2o.img", root, dict(env, ONLY=check))
            if r.returncode:
                print("caught   %s" % name, flush=True)
                caught += 1
            else:
                print("SURVIVED %s" % name, flush=True)
                survived += 1
        finally:
            open(f, "w").write(src)
            for o in built[:4]:
                if os.path.exists(os.path.join(root, o)):
                    os.unlink(os.path.join(root, o))
    print("mutants: %d caught, %d survived, %d didn't build" % (caught, survived, nobuild))


if __name__ == "__main__":
    main()
