#!/usr/bin/env python3
"""K10 mutation checks (VFS limits, links, rename, metadata, folding,
overlays, clock, random numbers). Our own code. Run in a scratch copy,
never the worktree, at low priority:
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && nice -n 15 python3 -u tests/boot/k10_mutate.py SCRATCH [ids...]
Each mutant edits one spot from a pristine backup. Host mutants rebuild and
run the host test that covers the file; boot mutants rebuild the kernel and
run the K10 boot cases (plus K6's file cases). Files are restored in
finally, at exit and on signals. A mutant is caught when its tests fail (or
time out)."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
def host(*ts):
    return " && ".join(f"rm -f build/host/{t} && nice -n 15 make build/host/{t} >/dev/null 2>&1 && build/host/{t}" for t in ts)
H_PATH, H_FOLD, H_RNG, H_CLK = host("test_path"), host("test_fold"), host("test_rng"), host("test_clock")
H_VFS = host("test_vfs_k10", "test_vfs")
BOOT = ("ONLY='^(k10-all|k10-rndr|k10-jitter|k10-virtio-rng-only|k10-unseeded|user-fs|user-badptr|shell)$' "
        "nice -n 15 sh tests/boot/run.sh build/c2o.img")
PA, FO, RA, V = "kernel/fs/path.c", "kernel/lib/fold.c", "kernel/fs/ramfs.c", "kernel/fs/vfs.c"
RN, CL, CC, SY = "kernel/core/random.c", "kernel/core/clock.c", "kernel/lib/crypto/chacha20.c", "kernel/core/syscall.c"
EX, VM = "kernel/core/exec.c", "kernel/core/vmcall.c"
MUT = [
    # ---- paths and folding (host) ----
    ("path-name-max", PA, "        if (l > C2O_NAME_MAX) return C2O_ENAMETOOLONG;", "        if (l > C2O_NAME_MAX + 1) return C2O_ENAMETOOLONG;", H_PATH),
    ("path-len-max", PA, "    if (len >= C2O_PATH_MAX) return C2O_ENAMETOOLONG;", "    if (len > C2O_PATH_MAX) return C2O_ENAMETOOLONG;", H_PATH),
    ("fold-ascii", FO, "    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;", "    if (c < 0x80) return c;", H_FOLD),
    ("fold-bmp-only", FO, "    if (c > 0xffff) return c;", "    if (c > 0x10ffff) return c;", H_FOLD),
    ("fold-search", FO, "        if (fold_pairs[mid][0] < c) lo = mid + 1;", "        if (fold_pairs[mid][0] <= c) lo = mid + 1;", H_FOLD),
    ("wtf8-overlong", FO, "    if (c < min || c > 0x10ffff) return -1;", "    if (c > 0x10ffff) return -1;", H_FOLD),
    ("wtf8-max", FO, "    if (c < min || c > 0x10ffff) return -1;", "    if (c < min) return -1;", H_FOLD),
    ("wtf8-pair", FO, "    if (c >= 0xdc00 && c <= 0xdfff && prev >= 0xd800 && prev <= 0xdbff) return -1;\n", "", H_FOLD),
    ("wtf8-cont", FO, "        if ((s[k + j] & 0xc0) != 0x80) return -1;", "        (void)0;", H_FOLD),
    ("wtf8-short", FO, "    if (len > n - k) return -1;", "    (void)0;", H_FOLD),
    ("fold-cap", FO, "        if (l > cap - k) return C2O_ENAMETOOLONG;", "        (void)cap;", H_FOLD),
    ("fold-equal-len", FO, "        if (ca == -2 || cb == -2 || fold_unit((uint32_t)ca) != fold_unit((uint32_t)cb)) differ = 1;",
     "        if (ca != -2 && cb != -2 && fold_unit((uint32_t)ca) != fold_unit((uint32_t)cb)) differ = 1;", H_FOLD),
    # ---- ramfs (host) ----
    ("rfs-fold-off", RA, "    if (!folds(dir)) {\n        *key = name;", "    if (1) {\n        *key = name;", H_VFS),
    ("rfs-create-excl", RA, "    if (find(d, key, (size_t)kl, &link)) return C2O_EEXIST;", "    find(d, key, (size_t)kl, &link);", H_VFS),
    ("rfs-rename-loop", RA, "            if (d == n) return C2O_EINVAL;         /* under itself */", "            (void)0;", H_VFS),
    ("rfs-rename-noreplace", RA, "    if (t && (flags & C2O_RENAME_NOREPLACE)) return C2O_EEXIST;", "    (void)flags;", H_VFS),
    ("rfs-rename-notempty", RA, "        if (t->v.type == C2O_T_DIR && t->child) return C2O_ENOTEMPTY;", "        (void)0;", H_VFS),
    ("rfs-rename-isdir", RA, "        if (n->v.type != C2O_T_DIR && t->v.type == C2O_T_DIR) return C2O_EISDIR;", "        (void)0;", H_VFS),
    ("rfs-rename-case", RA, "        if (n->nlen == nlen && !memcmp(n->name, nname, nlen)) return 0;", "        return 0;", H_VFS),
    ("rfs-rename-parent", RA, "    if (n->v.type == C2O_T_DIR) n->parent = nd;", "    (void)0;", H_VFS),
    ("rfs-direct-free", RA, "            put_page(f->direct[i], &data_pages);\n            f->direct[i] = 0;", "            f->direct[i] = 0;", H_VFS),
    ("fd-grow", V, "    for (int i = 0; i < FD_MORE; i++)\n        if (!t->more[i]) return FD_INLINE + i;", "    (void)0;", H_VFS),
    ("cwd-ref", "kernel/core/process.c", "    if (c) __atomic_add_fetch(&c->refs, 1, __ATOMIC_RELAXED);", "    (void)c;", BOOT),
    ("rfs-radix-grow", RA, "        if (f->root) pg_va(top)[0] = f->root;", "        (void)0;", H_VFS),
    ("rfs-radix-free-partial", RA, "            if (b < from) continue;             /* partly kept */", "            (void)0;", H_VFS),
    ("rfs-trunc-zero", RA, "            memset((uint8_t *)pmm_va(*s) + size % PAGE, 0, PAGE - size % PAGE);", "            (void)s;", H_VFS),
    ("rfs-quota", RA, "    if (used_pages() >= quota_pages()) return 0;", "    if (data_pages >= quota_pages()) return 0;", H_VFS),
    ("rfs-heap-quota", RA, "    if (used_pages() + (n + PAGE - 1) / PAGE > quota_pages()) return 0;", "    (void)0;", H_VFS),
    ("rfs-heap-give", RA, "    heap_give(node_bytes(n->target ? (n->size ? n->size : 1) : 0) + name_bytes(n));", "    (void)0;", H_VFS),
    ("rfs-write-size", RA, "    if (done && off + done > f->size) f->size = off + done;", "    if (off + done > f->size) f->size = off + done;", H_VFS),
    ("walk-trailing-slash", V, "    if (r->want_dir && !is_dir(winner(r)->v)) {", "    if (0) {", H_VFS),
    ("make-trailing-slash", V, "    if (r->want_dir && nw->type != C2O_T_DIR) return C2O_EISDIR;", "    (void)0;", H_VFS),
    ("rfs-mtime", RA, "    if (done) touch(f, T_CHANGED);", "    (void)0;", H_VFS),
    ("rfs-dir-mtime", RA, "    touch(d, T_CHANGED);\n    *link = n;", "    *link = n;", H_VFS),
    ("rfs-atime", RA, "    if (done && (f->t[TA] <= f->t[TM] || t - f->t[TA] > DAY_NS)) f->t[TA] = t;", "    if (done) f->t[TA] = t;", H_VFS),
    ("rfs-setattr-ctime", RA, "    if (a->mask) n->t[TC] = t;", "    (void)0;", H_VFS),
    ("rfs-mode-mask", RA, "    if (a->mask & C2O_SET_MODE) n->mode = a->mode & 07777;", "    if (a->mask & C2O_SET_MODE) n->mode = a->mode;", H_VFS),
    ("rfs-readlink-cap", RA, "    memcpy(buf, n->target, n->size < cap ? n->size : cap);", "    memcpy(buf, n->target, n->size);", H_VFS),
    # ---- the walker (host) ----
    ("walk-loop-max", V, "            e = ++links > C2O_SYMLOOP_MAX ? C2O_ELOOP : splice(r->abs, start, end, w);",
     "            e = ++links > C2O_SYMLOOP_MAX + 1 ? C2O_ELOOP : splice(r->abs, start, end, w);", H_VFS),
    ("walk-follow-last", V, "        if (w->type == C2O_T_LINK && (!last || (how & R_FOLLOW))) {", "        if (w->type == C2O_T_LINK && !last) {", H_VFS),
    ("walk-mount-step", V, "        int m = mount_at(r->abs, end);", "        int m = last ? mount_at(r->abs, end) : -1;", H_VFS),
    ("walk-ovl-hides", V, "        if (no.v && nr.v && !(is_dir(no.v) && is_dir(nr.v))) side_put(&nr);   /* the overlay's entry hides it */", "        (void)0;", H_VFS),
    ("walk-notdir", V, "        if (!last && w->type != C2O_T_DIR) {", "        if (0) {", H_VFS),
    ("splice-base", V, "    size_t bl = start > 1 ? start - 1 : 1;       /* the directory holding the link */", "    size_t bl = start;", H_VFS),
    ("splice-long", V, "    else if ((size_t)n + rest >= C2O_PATH_MAX) e = C2O_ENAMETOOLONG;", "    else if ((size_t)n + rest > C2O_PATH_MAX + 100) e = C2O_ENAMETOOLONG;", H_VFS),
    ("open-ovl-ro", V, "            else if (ovl && (flags & (C2O_O_WRITE | C2O_O_TRUNC))) e = C2O_EROFS;", "            else if (0) e = C2O_EROFS;", H_VFS),
    ("open-nofollow", V, "            else if (w->v->type == C2O_T_LINK) e = C2O_ELOOP;      /* NOFOLLOW met a link */", "            else if (0) e = C2O_ELOOP;", H_VFS),
    ("open-excl-follows", V, "(flags & (C2O_O_EXCL | C2O_O_NOFOLLOW) ? 0 : R_FOLLOW)", "(flags & C2O_O_NOFOLLOW ? 0 : R_FOLLOW)", H_VFS),
    ("make-ovl-only-dir", V, "    if (!r->preal.v) return r->povl.v ? C2O_EROFS : C2O_ENOENT;", "    if (!r->preal.v) return C2O_ENOENT;", H_VFS),
    ("unlink-ovl", V, "        else if (from_overlay(&r) || !r.preal.v->ops->remove) e = C2O_EROFS;", "        else if (!r.preal.v->ops->remove) e = C2O_EROFS;", H_VFS),
    ("rename-xdev", V, "            else if (a.preal.dev != b.preal.dev) e = C2O_EXDEV;", "            else if (0) e = C2O_EXDEV;", H_VFS),
    ("rename-busy", V, "            if (!a.name || !b.name || busy(a.abs) || busy(b.abs)) e = C2O_EBUSY;", "            if (!a.name || !b.name || busy(a.abs)) e = C2O_EBUSY;", H_VFS),
    ("setattr-ovl", V, "        e = from_overlay(&r) || !v->ops->setattr ? C2O_EROFS : v->ops->setattr(v, a);", "        e = !v->ops->setattr ? C2O_EROFS : v->ops->setattr(v, a);", H_VFS),
    ("setattr-mask", V, "    if ((a->mask & ~(uint32_t)C2O_SET_ALL) || ", "    if (", H_VFS),
    ("readdir-hidden", V, "        if (hidden_by(f->v, ent->name, ent->name_len)) r = 0;   /* the overlay's entry was listed */", "        (void)0;", H_VFS),
    ("overlay-per-key", V, "    if (!r && (!p || !t || slot < 0 || mine >= OVL_PER_KEY)) r = C2O_ENOMEM;", "    if (!r && (!p || !t || slot < 0)) r = C2O_ENOMEM;", H_VFS),
    ("overlay-target-under", V, "            r = r ? r : C2O_EINVAL;", "            (void)0;", H_VFS),
    ("ftrunc-mode", V, "    if (!(f->flags & C2O_O_WRITE)) return C2O_EBADF;\n    if (f->v->type == C2O_T_DIR) return C2O_EISDIR;\n    if (f->v->type != C2O_T_FILE)",
     "    if (f->v->type == C2O_T_DIR) return C2O_EISDIR;\n    if (f->v->type != C2O_T_FILE)", H_VFS),
    # ---- random numbers and the clock (host) ----
    ("chacha-rounds", CC, "    for (int r = 0; r < 10; r++) {", "    for (int r = 0; r < 9; r++) {", H_RNG),
    ("chacha-feed", CC, "        uint32_t v = x[i] + s[i];", "        uint32_t v = x[i];", H_RNG),
    ("erase-key", RN, "    memcpy(key, next, 32);\n    wipe(block", "    wipe(block", H_RNG),
    ("erase-order", RN, "    memcpy(o, block + 32, k);", "    memcpy(o, block, k);", H_RNG),
    ("reseed-threshold", RN, "    if (pending < RNG_SEED_BITS) return 0;\n    reseed();", "    if (pending < 1) return 0;\n    reseed();", H_RNG),
    ("credit-source", RN, "    if (credit) {\n        pending += credit;\n        srcs |= source;\n    }", "    pending += credit;\n    srcs |= source;", H_RNG),
    ("random-chunks", RN, "    do {\n        size_t k = n < 256 ? n : 256;\n        rng_generate(drbg_key, o, k);", "    do {\n        size_t k = n;\n        rng_generate(drbg_key, o, k);", H_RNG),
    ("mcv-bound", RN, "    uint64_t pu = p + (sd * 2638 + 1023) / 1024;", "    uint64_t pu = p;", H_RNG),
    ("rct", RN, "        if (run >= 21) return 0;", "        if (run >= 22) return 0;", H_RNG),
    ("apt", RN, "        if (same >= 311) return 0;", "        if (same >= 312) return 0;", H_RNG),
    ("credit-eighth", RN, "    return (unsigned)((uint64_t)n * h / 8);", "    return (unsigned)((uint64_t)n * h / 4);", H_RNG),
    ("clock-rem", CL, "    return q * 1000000000u + r * 1000000000u / freq;", "    return q * 1000000000u;", H_CLK),
    ("clock-sat", CL, "    if (hi >= freq) return UINT64_MAX;", "    (void)0;", H_CLK),
    ("clock-longdiv", CL, "        if (rem >= freq) {", "        if (rem > freq) {", H_CLK),
    ("clock-back", CL, "since = now > wall_counter ? now - wall_counter : 0;", "since = now - wall_counter;", H_CLK),
    # ---- kernel (boot) ----
    ("sys-getentropy-max", SY, "    if (n > C2O_ENTROPY_MAX || (f->x[2] & ~(uint64_t)C2O_GRND_NONBLOCK)) return C2O_EINVAL;",
     "    if (n > C2O_ENTROPY_MAX + 1 || (f->x[2] & ~(uint64_t)C2O_GRND_NONBLOCK)) return C2O_EINVAL;", BOOT),
    ("sys-getentropy-check", SY, "    if (uaccess_check(&p->vm.pt, f->x[0], n, 1)) return C2O_EFAULT;\n    int r = random_wait", "    int r = random_wait", BOOT),
    ("sys-statx-check", SY, "    if (uaccess_check(&p->vm.pt, f->x[3], sizeof st, 1)) return C2O_EFAULT;\n    if (f->x[2] > 0xffff)", "    if (f->x[2] > 0xffff)", BOOT),
    ("sys-clock-bad", SY, "    if (f->x[0] != C2O_CLOCK_REALTIME) return C2O_EINVAL;", "    (void)0;", BOOT),
    ("sys-open-mode", SY, "    if (f->x[2] > 0xffff || mode > 07777) return C2O_EINVAL;", "    if (f->x[2] > 0xffff) return C2O_EINVAL;", BOOT),
    ("early-carry", RN, "    pending = seeded ? 0 : bits;", "    pending = 0;", BOOT),
    ("wait-seeded", RN, "        if (nonblock) return C2O_EAGAIN;", "        if (nonblock) return 0;", BOOT),
    ("early-jitter", RN, "    if (bits < RNG_SEED_BITS && !jitter_off) {", "    if (0) {", BOOT),
    ("dtb-credit", RN, "        if (i == 0 && nonzero) bits += len >= 64 ? 512 : len * 8;", "        (void)nonzero;", BOOT),
    ("place-top", EX, "    if (!r) b->vm.top = USER_IMAGE_TOP - random_below(UVM_TOP_STEPS) * UVM_TOP_STEP;   /* K10 */", "", BOOT),
    ("place-mmap", VM, "        if (uvm_find_free(&p->vm, size, VM_ALIGN, USER_MIN, uvm_top(&p->vm), &at) &&",
     "        if (uvm_find_free(&p->vm, size, VM_ALIGN, USER_MIN, USER_IMAGE_TOP, &at) &&", BOOT),
]
backups = {}
def restore():
    for p, d in backups.items():
        open(p, "w").write(d)
atexit.register(restore)
for sg in (signal.SIGINT, signal.SIGTERM):
    signal.signal(sg, lambda *_: (restore(), sys.exit(1)))
counts = {}
for mid, path, old, new, test in MUT:
    if ONLY and mid not in ONLY: continue
    backups.setdefault(path, open(path).read())
    src = backups[path]
    if src.count(old) != 1:
        res = "BADMUT"
    else:
        try:
            open(path, "w").write(src.replace(old, new))
            if test is BOOT and subprocess.run("nice -n 15 make -j3 all", shell=True, capture_output=True, env=env,
                                               timeout=900).returncode:
                res = "NOBUILD"
            else:
                r = subprocess.run(test, shell=True, capture_output=True, env=env, timeout=1800)
                out = r.stdout.decode(errors="replace") + r.stderr.decode(errors="replace")
                failed = r.returncode != 0 or "FAIL" in out or "failed" in out.replace(", 0 failed", "")
                res = "CAUGHT" if failed else "SURVIVED"
        except subprocess.TimeoutExpired:
            res = "CAUGHT(timeout)"
        finally:
            open(path, "w").write(src)
    counts[res] = counts.get(res, 0) + 1
    print(f"{res:16} {mid}", flush=True)
print("summary:", counts)
