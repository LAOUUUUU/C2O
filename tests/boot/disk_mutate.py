#!/usr/bin/env python3
"""Disk lane D1 mutation checks (virtio-blk, block devices). Our own code.
Run in a scratch copy, never the worktree, at low priority:
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && nice -n 15 python3 -u tests/boot/disk_mutate.py SCRATCH [ids...]
Each mutant edits one spot from a pristine backup. Host mutants rebuild and
run test_vblk; boot mutants rebuild the kernel and run the disk boot cases.
Files are restored in finally, at exit and on signals. A mutant is caught
when its tests fail (or time out)."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
if os.path.isdir(os.path.join(ROOT, ".git")):
    sys.exit("refusing to mutate a git checkout: copy it to a scratch folder first")
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
H = "rm -f build/host/test_vblk && nice -n 15 make build/host/test_vblk >/dev/null 2>&1 && build/host/test_vblk"
BOOT = "ONLY='^disk' nice -n 15 sh tests/boot/run.sh build/c2o.img"
H9 = "rm -f build/host/test_p9 && nice -n 15 make build/host/test_p9 >/dev/null 2>&1 && build/host/test_p9"
BOOT9 = "ONLY='^disk-9p' nice -n 15 sh tests/boot/run.sh build/c2o.img"
P, C, D, V, F, M = ("kernel/blk/vblk_proto.c", "kernel/blk/blk_core.c", "kernel/blk/blkdev.c",
                    "kernel/drivers/virtio_blk.cpp", "kernel/fs/vfs.c", "kernel/core/vmcall.c")
MM = "kernel/drivers/virtio_mmio.cpp"
PM, PF, PT = "kernel/fs/p9_msg.c", "kernel/fs/p9fs.c", "kernel/drivers/virtio_9p.cpp"
MUT = [
    # ---- protocol (host) ----
    ("want-no-flush", P, " | VBLK_F_FLUSH | ", " | ", H),
    ("blk-size-ignored", P, "        bs = blk;\n", "", H),
    ("blk-size-pow2", P, " || (blk & (blk - 1))) return -1;", ") return -1;", H),
    ("cap-zero", P, "if (!sectors || sectors > (UINT64_MAX >> 9)", "if (sectors > (UINT64_MAX >> 9)", H),
    ("cap-whole-blocks", P, " || (sectors * 512) % bs) return -1;", ") return -1;", H),
    ("segmax-zero", P, "        if (!seg_max) return -1;\n", "", H),
    ("segmax-ignored", P, "        if (seg_max < segs) segs = seg_max;\n", "", H),
    ("queue-room", P, "    if (queue_size - 2 < segs) segs = queue_size - 2;\n", "", H),
    ("sizemax-ignored", P, " && size_max < segb) segb = size_max & ~511u;", " && 0) segb = size_max;", H),
    ("seg-under-block", P, "    if (segb < bs) return -1;\n", "", H),
    ("wce-ignored", P, "    if (features & VBLK_F_CONFIG_WCE) g->writeback = wb != 0;\n    else g->writeback = g->flush;",
     "    g->writeback = g->flush;", H),
    ("ro-ignored", P, "    g->ro = (features & VBLK_F_RO) != 0;", "    g->ro = 0;", H),
    ("flush-sector", P, "    if (type == VBLK_T_FLUSH) sector = 0;", "", H),
    ("status-any", P, "return status == VBLK_S_OK ? 0 : C2O_EIO;", "return status > VBLK_S_UNSUPP ? C2O_EIO : 0;", H),
    # ---- rules (host) ----
    ("seg-page-cross", C, "        uint64_t room = 4096 - (phys & 4095);      /* never cross a page */\n        uint64_t take = len < room ? len : room;",
     "        uint64_t take = len;", H),
    ("seg-cap", C, "        if (n == cap) return -1;\n", "", H),
    ("clamp-align", C, "    if (off % bs || len % bs) return C2O_EINVAL;", "    if (off % 512 || len % 512) return C2O_EINVAL;", H),
    ("clamp-ro", C, "    if (write && d->ro) return C2O_EROFS;\n", "", H),
    ("clamp-end", C, "    *n = len < size - off ? len : size - off;", "    *n = len;", H),
    ("clamp-enospc", C, "return write && len ? C2O_ENOSPC : 0;", "return 0;", H),
    ("info-flags", C, " | (d->writeback ? C2O_BLK_WRITEBACK : 0);", ";", H),
    ("info-len", C, "        if (len != sizeof *info) return C2O_EINVAL;", "        if (len < sizeof *info) return C2O_EINVAL;", H),
    ("flush-len", C, "        return len ? C2O_EINVAL : 0;", "        return 0;", H),
    ("chunk-segs", C, "    for (uint32_t i = 0; i < d->max_segs && bytes < cap; i++) {", "    for (uint32_t i = 0; i <= d->max_segs && bytes < cap; i++) {", H),
    ("chunk-block", C, "    bytes -= bytes % d->block_size;\n", "    bytes -= bytes % 512;\n", H),
    # ---- kernel (boot) ----
    ("io-bounds", D, "    if (sector >= d->sectors || nsect > d->sectors - sector) return C2O_EINVAL;\n", "", BOOT),
    ("io-no-chunk", D, "        uint64_t k = blk_chunk(d, phys, nsect);", "        uint64_t k = nsect;", BOOT),
    ("io-stop-error", D, "        if (r) return r;\n        sector += k;", "        (void)r;\n        sector += k;", BOOT),
    ("write-ro", D, "    if (d->ro) return C2O_EROFS;\n    return run_io(d, BLK_WRITE", "    return run_io(d, BLK_WRITE", BOOT),
    ("flush-never", D, "    return d->submit(d, BLK_FLUSH, 0, 0, 0);", "    return 0;", BOOT),
    ("dev-sector", D, "        r = blk_read(b->d, off / 512, k, n / 512);", "        r = blk_read(b->d, off / 512 + 1, k, n / 512);", BOOT),
    ("dev-short", D, "    return r ? r : (long)n;", "    return r ? r : (long)len;", BOOT),
    ("dev-copy-out", D, "        if (!r && io_out(io, 0, k, n)) r = C2O_EFAULT;", "        (void)io_out;", BOOT),
    ("dev-size", D, "    st->size = node_of(v)->d->sectors * 512;\n    st->ino = devfs_ino(v);\n}\n\nstatic void dev_statx",
     "    st->ino = devfs_ino(v);\n}\n\nstatic void dev_statx", BOOT),
    ("dev-flush-noop", D, "    if (op == C2O_DEVCTL_BLK_FLUSH) return blk_flush(b->d);", "    if (op == C2O_DEVCTL_BLK_FLUSH) return 0;", BOOT),
    ("drv-status", V, "        r = vblk_status(sl->status);", "        r = 0;", BOOT),
    ("drv-read-dir", V, "    for (int k = 0; k < nseg; k++) b[n++] = { s[k].phys, s[k].len, op == BLK_READ };",
     "    for (int k = 0; k < nseg; k++) b[n++] = { s[k].phys, s[k].len, 0 };", BOOT),
    ("drv-no-wait", V, "        if (__atomic_load_n(&d->done[i], __ATOMIC_ACQUIRE) || is_dead(d)) break;", "        break;", BOOT),
    ("drv-slot-leak", V, "    give_slot(d, i);\n    return r;", "    return r;", BOOT),
    ("drv-slot-shared", V, "                d->busy |= 1u << k;\n", "", BOOT),
    ("drv-unset", V, "    sl->status = VBLK_STATUS_UNSET;\n", "", BOOT),
    ("vfs-no-reserve", F, "    f->off = off + n;\n    UNLOCK();", "    UNLOCK();", BOOT),
    ("vfs-no-windback", F, "        if (f->off == off + n) f->off = off + moved;", "        (void)moved;", BOOT),
    ("vfs-seek", F, "    if ((v->type == C2O_T_DEV && !(v->ops->flags & VOPS_POSITIONED)) || v->type == C2O_T_PIPE)",
     "    if (v->type == C2O_T_DEV || v->type == C2O_T_PIPE)", BOOT),
    ("vfs-unpositioned", F, "    if (!(v->ops->flags & VOPS_POSITIONED)) return write", "    if (1) return write", BOOT),
    ("vm-pieces", M, "                     : (fl_flags & VOPS_POSITIONED) ? POSITIONED_PIECE : C2O_PIPE_ATOMIC;",
     "                     : C2O_PIPE_ATOMIC;", BOOT),
    ("bury-no-wake", V, "    kmutex_unlock(&d->lock);\n    waitq_wake_all(&d->wq);\n}\n\nint take_slot", "    kmutex_unlock(&d->lock);\n}\n\nint take_slot", BOOT),
    ("bury-no-abandon", V, "        int r = virtio_abandon(d->v);", "        int r = 0;", BOOT),
    ("dead-not-checked", V, "        if (is_dead(d)) return -1;\n        kmutex_lock(&d->lock);", "        kmutex_lock(&d->lock);", BOOT),
    ("drv-bad-seg", V, "        if (!b[k].len || !b[k].phys) {", "        if (0) {", BOOT),
    ("abandon-keeps-nq", MM, "    d->nq = 0;\n    spin_unlock_irqrestore(&d->lock, fl);\n    int r = reset(d);", "    spin_unlock_irqrestore(&d->lock, fl);\n    int r = reset(d);", BOOT),
    ("abandon-not-broken", MM, "        d->q[q].broken = 1;\n        mem[q]", "        mem[q]", BOOT),
    ("abandon-no-free", MM, "        if (mem[q]) pmm_free(mem[q], order[q]);", "        (void)order;", BOOT),
    ("add-after-abandon", MM, "    int h = qi < d->nq ? virtq_add(&d->q[qi], b, n, cookie) : -1;", "    int h = virtq_add(&d->q[qi], b, n, cookie);", BOOT),
    ("register-no-abandon", V, "        virtio_abandon(v);\n        pmm_free(d->dma_phys, 0);\n        *d = Disk{};", "        pmm_free(d->dma_phys, 0);\n        *d = Disk{};", BOOT),
    # ---- D7: the 9P codec (host) ----
    ("p9-size", PM, "    if (r->bad || size != len || t != tag) return C2O_EIO;", "    if (r->bad || t != tag) return C2O_EIO;", H9),
    ("p9-tag", PM, "    if (r->bad || size != len || t != tag) return C2O_EIO;", "    if (r->bad || size != len) return C2O_EIO;", H9),
    ("p9-type", PM, "    if (type != (uint8_t)(ttype + 1)) return C2O_EIO;\n", "", H9),
    ("p9-leftover", PM, "return r->bad || r->pos != r->len ? C2O_EIO : 0;", "return r->bad ? C2O_EIO : 0;", H9),
    ("p9-walk-max", PM, "    if (n > P9_MAXWELEM) return C2O_EIO;\n", "", H9),
    ("p9-rdata-asked", PM, "    if (r.bad || n > asked || r.len - r.pos != n) return C2O_EIO;", "    if (r.bad || r.len - r.pos != n) return C2O_EIO;", H9),
    ("p9-str-bounds", PM, "    if (r->bad || r->len - r->pos < n) {\n        r->bad = 1;\n        *len = 0;", "    if (r->bad) {\n        r->bad = 1;\n        *len = 0;", H9),
    ("p9-get-bounds", PM, "    if (r->bad || r->len - r->pos < (uint32_t)bytes) {", "    if (r->bad) {", H9),
    ("p9-put-bounds", PM, "    if (w->bad || w->cap - w->n < (uint32_t)bytes) {", "    if (w->bad) {", H9),
    ("p9-twrite-size", PM, "    return finish(&w, count);", "    return finish(&w, 0);", H9),
    ("p9-errno", PM, "    case 2: return C2O_ENOENT;", "    case 2: return C2O_EIO;", H9),
    ("p9-version-len", PM, "    if ((e = done(&r)) || n >= vcap) return C2O_EIO;", "    if ((e = done(&r))) return C2O_EIO;", H9),
    # ---- D7: the file system and transport (boot) ----
    ("fs-dots", PF, "        if ((en.name_len == 1 && en.name[0] == '.') || (en.name_len == 2 && en.name[0] == '.' && en.name[1] == '.'))\n            continue;\n", "", BOOT9),
    ("fs-read-eof", PF, "        if (cnt < ask) break;                       /* the end of the file */", "        if (!cnt) break;", BOOT9),
    ("fs-read-off", PF, "p9_tread(s->t, s->cap, s->tag, fid, off + done, ask)", "p9_tread(s->t, s->cap, s->tag, fid, off, ask)", BOOT9),
    ("fs-write-off", PF, "p9_twrite(s->t, s->cap, s->tag, fid, off + done, ask)", "p9_twrite(s->t, s->cap, s->tag, fid, off, ask)", BOOT9),
    ("fs-write-data", PF, "if (t && io_in(io, done, s->t + P9_TWRITE_HDR, ask))", "if (t && io_in(io, 0, s->t + P9_TWRITE_HDR, ask))", BOOT9),
    ("fs-rmdir-flag", PF, "    uint32_t flags = type_of(&q) == C2O_T_DIR ? P9_AT_REMOVEDIR : 0;", "    uint32_t flags = 0;", BOOT9),
    ("fs-noreplace", PF, "    if (flags & C2O_RENAME_NOREPLACE) {\n        /* 9P", "    if (0) {\n        /* 9P", BOOT9),
    ("fs-mode", PF, "    if (a->mask & C2O_SET_MODE) p.valid |= P9_SETATTR_MODE, p.mode = a->mode & 07777;\n", "", BOOT9),
    ("fs-flags", PF, "    if ((a->mask & C2O_SET_FLAGS) && a->flags) return C2O_EINVAL;\n", "", BOOT9),
    ("fs-statfs-kind", PF, "    st->kind = C2O_FSK_9P;", "    st->kind = C2O_FSK_RAM;", BOOT9),
    ("fs-open-mode", PF, "    int e = opened(n, P9_O_RDONLY, &n->rfid, &fid);", "    int e = opened(n, P9_O_WRONLY, &n->rfid, &fid);", BOOT9),
    ("fs-chunk", PF, "    uint32_t m = n->fs->msize - hdr;", "    uint32_t m = n->fs->msize - hdr + 64;", BOOT9),
    ("fs-type-link", PF, " : q->type & P9_QTSYMLINK ? C2O_T_LINK : C2O_T_FILE;", " : C2O_T_FILE;", BOOT9),
    ("fs-readdir-reset", PF, "    if (index == 0 || index != d->rd_index) {", "    if (index == 0) {", BOOT9),
    ("fs-partial-walk", PF, "    if (n != (len ? 1 : 0)) return C2O_ENOENT;   /* a partial walk makes no fid */\n", "", BOOT9),
    ("vfs-append", F, "        int e = v->ops->size ? v->ops->size(v, &size) : (size = size_of(v), 0);", "        int e = 0;", BOOT9),
    ("vfs-append-racy", F, "        long r = e ? e : v->ops->write(v, size, io, n);\n        if (r > 0) f->off = size + (uint64_t)r;\n        UNLOCK();\n        return r;",
     "        UNLOCK();\n        long r = e ? e : v->ops->write(v, size, io, n);\n        if (r > 0) f->off = size + (uint64_t)r;\n        return r;", BOOT9),
    ("fs-fifo", PF, "    if (!e && (a.mode & P9_S_IFMT) != P9_S_IFREG) e = C2O_EINVAL;\n    return e;", "    return e;", BOOT9),
    ("fs-zero-write", PF, "        if (!e && !cnt) e = C2O_EIO;                /* the host took nothing: don't let callers spin */\n", "", BOOT9),
    ("fs-dir-progress", PF, "            if (d->rd_any && d->rd_cookie == d->rd_asked) {", "            if (0) {", BOOT9),
    ("fs-mount-by-tag", PT, "            if (is_host != (pass == 0) || l->dead) continue;", "            if (pass || l->dead) continue;", BOOT9),
    ("fs-size-op", PF, "    if (!e) *out = a.size;\n    return e;", "    *out = 0;\n    return e;", BOOT9),
    ("drv-rlen", PT, "    if (n < P9_HDR || n > CAP || n > l->used_len[i]) return C2O_EIO;", "    if (n > CAP || n > l->used_len[i]) return C2O_EIO;", BOOT9),
    ("drv-used-len", PT, "    if (n < P9_HDR || n > CAP || n > l->used_len[i]) return C2O_EIO;", "    if (n < P9_HDR || n > CAP) return C2O_EIO;", BOOT9),
    ("drv-slot-shared9", PT, "                l->busy |= 1u << k;\n", "", BOOT9),
    ("drv-no-wait9", PT, "        if (__atomic_load_n(&l->done[i], __ATOMIC_ACQUIRE) || is_dead(l)) break;", "        break;", BOOT9),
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
            if test in (BOOT, BOOT9) and subprocess.run("nice -n 15 make -j3 build/c2o.img", shell=True, capture_output=True,
                                               env=env, timeout=900).returncode:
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
