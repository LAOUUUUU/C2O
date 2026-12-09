#!/usr/bin/env python3
"""Disk lane mutation checks (D1 virtio-blk and block devices, D2-D4, D5 c2fs
writing, D6 mounts and packs on the disk). Our own code.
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
HG = "rm -f build/host/test_gpt && nice -n 15 make build/host/test_gpt >/dev/null 2>&1 && build/host/test_gpt"
BOOTG = "ONLY='^disk-(gpt|rw$|persist)' nice -n 15 sh tests/boot/run.sh build/c2o.img"
HC = "rm -f build/host/test_crashdisk && nice -n 15 make build/host/test_crashdisk >/dev/null 2>&1 && build/host/test_crashdisk"
HB = "rm -f build/host/test_bcache && nice -n 15 make build/host/test_bcache >/dev/null 2>&1 && build/host/test_bcache"
BOOT3 = "ONLY='^disk-(cache|crash|timeout)' nice -n 15 sh tests/boot/run.sh build/c2o.img"
HF = "rm -f build/host/test_c2fs && nice -n 15 make build/host/test_c2fs >/dev/null 2>&1 && build/host/test_c2fs"
BOOT4 = "ONLY='^disk-c2fs' nice -n 15 sh tests/boot/run.sh build/c2o.img"
HW = "rm -f build/host/test_c2fs_rw.bin && nice -n 15 make build/host/test_c2fs_rw >/dev/null 2>&1 && build/host/test_c2fs_rw quick"
HWT = HW + " && rm -f build/host/test_c2fs_tool && nice -n 15 make build/host/test_c2fs_tool >/dev/null 2>&1 && build/host/test_c2fs_tool"
BOOT5 = "ONLY='^disk-c2fs-(persist|replay|stress|full|crash)' nice -n 15 sh tests/boot/run.sh build/c2o.img"
BOOT6 = "ONLY='^disk-(mnt|packs|boot-data)' nice -n 15 sh tests/boot/run.sh build/c2o.img"
HD = "rm -f build/host/test_vfs_dev && nice -n 15 make build/host/test_vfs_dev >/dev/null 2>&1 && build/host/test_vfs_dev"
BLD, DB, PK, RF = "kernel/blk/blkdev.c", "kernel/core/disk_boot.c", "kernel/module/pack.c", "kernel/fs/ramfs.c"
CJ, CW, CK, VF, SC, MN = ("kernel/fs/c2fs_journal.c", "kernel/fs/c2fs_write.c", "kernel/fs/c2fs_fsck.c",
                          "kernel/fs/vfs.c", "kernel/core/syscall.c", "kernel/core/main.c")
P, C, D, V, F, M = ("kernel/blk/vblk_proto.c", "kernel/blk/blk_core.c", "kernel/blk/blkdev.c",
                    "kernel/drivers/virtio_blk.cpp", "kernel/fs/vfs.c", "kernel/core/vmcall.c")
MM = "kernel/drivers/virtio_mmio.cpp"
PM, PF, PT = "kernel/fs/p9_msg.c", "kernel/fs/p9fs.c", "kernel/drivers/virtio_9p.cpp"
G, CR = "kernel/blk/gpt.c", "kernel/lib/crc32.c"
CDK, BC, BCK, CDV = "kernel/blk/crashdisk.c", "kernel/blk/bcache.c", "kernel/blk/bcache_k.c", "kernel/blk/crashdev.c"
CR4, CV4 = "kernel/fs/c2fs_read.c", "kernel/fs/c2fs_vfs.c"
MUT = [
    # ---- D6: /data at boot, mount/umount, claims, /dev/mounts, packs on the disk ----
    ("d6-taken", BLD, "        if (overlap(nodes[i].d, d) && (nodes[i].claimed || (opened && nodes[i].opens))) return 1;", "        if (overlap(nodes[i].d, d) && (nodes[i].claimed || (opened && nodes[i].opens))) return 0;", BOOT6),
    ("d6-overlap", BLD, "    return a == b || a->parent == b || b->parent == a;", "    return a == b;", BOOT6),
    ("d6-write-claimed", BLD, "    if ((flags & C2O_O_WRITE) && taken(b->d, 0)) {", "    if ((flags & C2O_O_WRITE) && 0 && taken(b->d, 0)) {", BOOT6),
    ("d6-claim-open", BLD, "    int r = taken(d, 1) ? C2O_EBUSY : 0;", "    int r = taken(d, 0) ? C2O_EBUSY : 0;", BOOT6),
    ("d6-unclaim", CV4, "    blk_unclaim(m->dev);\n    kprintf(", "    kprintf(", BOOT6),
    ("d6-below", VF, " || mount_below(res.abs)) r = C2O_EBUSY;", ") r = C2O_EBUSY;", BOOT6),
    ("d6-root-refs", VF, "        else if (root->refs != 1) r = C2O_EBUSY;", "        else if (0) r = C2O_EBUSY;", BOOT6),
    ("d6-not-mount", VF, "    if (m < 0) r = C2O_EINVAL;                               /* not a mount point */", "    if (m < 0) m = 0;", BOOT6),
    ("d6-c2fs-nodes", CV4, "    if (__atomic_load_n(&m->nodes, __ATOMIC_RELAXED) != 1) return C2O_EBUSY;", "    if (__atomic_load_n(&m->nodes, __ATOMIC_RELAXED) < 1) return C2O_EBUSY;", BOOT6),
    ("d6-ramfs-busy", RF, "    if (r->child || r->fs->nodes != 1 || r->v.refs != 1) return C2O_EBUSY;", "    if (r->fs->nodes != 1 || r->v.refs != 1) return C2O_EBUSY;", BOOT6),
    ("d6-free-slot", VF, "        if (!m->root) continue;", "", BOOT6),
    ("d6-slot-reuse", VF, "    for (int i = 1; i < nmounts && slot == nmounts; i++)", "    for (int i = 1; 0; i++)", BOOT6),
    ("d6-escape", VF, "        if (c == ' ' || c == '\\t' || c == '\\n' || c == '\\\\') {", "        if (c == '\\t') {", BOOT6),
    ("d6-ro", VF, "        m->ro = !!(st.flags & C2O_FS_RDONLY);", "        m->ro = 0;", BOOT6),
    ("d6-mounts-size", VF, "    st->size = mounts_text(0, 0);", "    st->size = 0;", HD),
    ("d6-ebusy-map", CV4, "        if (r == C2O_EBUSY) r = C2O_EIO;", "", BOOT6),
    ("d6-join", CV4, "        thread_join(m->commit, 0);\n        m->commit = 0;", "        m->commit = 0;", BOOT6),
    ("d6-data-type", DB, "b->parent && !memcmp(b->type, want, 16)) return b;", "b->parent && (!memcmp(b->type, want, 16) || 1)) return b;", BOOT6),
    ("d6-pin", DB, "    if (vfs_vnode(\"/\", \"/data/packs\", 11, &pin)) pin = 0;", "    pin = 0;", BOOT6),
    ("d6-mount-ro", DB, "flags & C2O_MOUNT_RDONLY ? C2FS_MOUNT_RO : 0", "0", BOOT6),
    ("d6-sys-mount", SC, ": disk_mount(cwd_str(cw), a, (size_t)la, b, (size_t)lb, (unsigned)f->x[4], (unsigned)f->x[5]);", ": 0;", BOOT6),
    ("d6-sys-umount", SC, "    int r = vfs_umount(cwd_str(cw), a, (size_t)la, 0);", "    int r = 0;", BOOT6),
    ("d6-persist", PK, "    if (!want && (r = persist(rec->name, buf, len)))", "    if (0 && (r = persist(rec->name, buf, len)))", BOOT6),
    ("d6-remove-persist", PK, "        int k = persist(name, 0, 0);", "        int k = 0;", BOOT6),
    ("d6-want-name", PK, "    if (want && strcmp(want, p.name)) r = C2O_EBADPACK;", "    if (0) r = C2O_EBADPACK;", BOOT6),
    ("d6-stray", PK, "            if (!kept) memcpy(stray", "            if (0) memcpy(stray", BOOT6),
    ("d6-passes", PK, "            if (r == C2O_ENOENT) continue;                  /* needs a pack not back yet: next pass */", "", BOOT6),
    ("d6-serials-load", PK, "        if (ok) {", "        if (0) {", BOOT6),
    ("d6-serial-digit", PK, "            if (*d < '0' || *d > '9' || serial > (~0ull - 9) / 10) ok = 0;", "            if (serial > (~0ull - 9) / 10) ok = 0;", BOOT6),
    ("d6-save-rename", PK, "    if (!r) r = vfs_rename(\"/\", tmp, strlen(tmp), path, n, 0);", "", BOOT6),
    ("d6-save-sync", PK, "    r2 = vfs_sync();", "    r2 = 0;", BOOT6),
    ("d6-quarantine", PK, "                if (!k) k = vfs_rename(\"/\", path, strlen(path), bad, strlen(bad), 0);", "", BOOT6),
    # ---- D5: the c2fs journal, writer and glue ----
    ("c5-no-pin", CJ, "    bc_pin(w->c, b);\n    w->tx[w->ntx++] = b;", "    w->tx[w->ntx++] = b;", HW),
    ("c5-no-ordered", CJ, "    /* 1. Ordered data (and metadata committed before): home, flushed. */\n    if (bc_sync(c)) goto fail;", "    /* 1. */", HW),
    ("c5-no-copy-flush", CJ, "        int r = bc_write_list(c, batch, nb, 1);", "        int r = bc_write_list(c, batch, nb, 0);", HW),
    ("c5-no-commit-flush", CJ, "        int r = bc_write_list(c, &cb, 1, 1);", "        int r = bc_write_list(c, &cb, 1, 0);", HW),
    ("c5-body-crc", CJ, " && le32(d->data + 16) == at - off && le32(d->data + 20) == body;", " && le32(d->data + 16) == at - off;", HW),
    ("c5-commit-count", CJ, " && le32(d->data + 16) == at - off && le32(d->data + 20) == body;", " && le32(d->data + 20) == body;", HW),
    ("c5-home-ok", CJ, "    return b >= 1 && b < s->blocks - 1 && !(b >= s->jstart && b < s->jstart + s->jlen);", "    return b >= 1 && b < s->blocks;", HW),
    ("c5-checkpoint-sync", CJ, "    /* Everything committed goes home and is flushed; then the log is empty. */\n    if (bc_sync(w->c)) {", "    if (0) {", HW),
    ("c5-replay-sync", CJ, "    if (bc_sync(w->c)) return C2O_EIO;\n    /* A replayed superblock", "    /* A replayed superblock", HW),
    ("c5-replay-sb", CJ, "    if (c2fs_i_check_sb(&t, b->data, 1) == 0) {", "    if (0) {", HW),
    ("c5-room", CJ, "    if (w->fs.sb.jlen - w->head < w->max_log) return c2j_checkpoint(w);", "", HW),
    ("c5-busy-off", CW, "    return w->busy[g] && (w->busy[g][i / 8] >> (i % 8) & 1);", "    return 0 && w->busy[g];", HW),
    ("c5-orphan-add", CW, "    if (!ip->in.nlink) return orphan_add(w, ip);", "    if (!ip->in.nlink) return inode_store(w, ip);", HW),
    ("c5-recover-bit", CW, "    s->incompat |= INCOMPAT_RECOVER;\n", "", HW),
    ("c5-reserve", CW, "    return avail(w) >= n ? 0 : C2O_ENOSPC;\n}", "    return 0;\n}", HW),
    ("c5-fsck-gd-free", CK, "        if (cfb != fb || cfi != fi) problem(", "        if (0) problem(", HWT),
    ("c5-fsck-dirs", CK, "        if (seen != dirs[g]) problem(", "        if (0) problem(", HWT),
    ("c5-fsync", CV4, "    int r = c2w_fsync(m->w);", "    int r = 0;", BOOT5),
    ("c5-power-off", MN, "    c2fs_power_off();", "", BOOT5),
    ("c5-link-call", SC, "    int r = lb < 0 ? lb : vfs_link(cwd_str(cw), a, (size_t)la, b, (size_t)lb);", "    int r = lb < 0 ? lb : 0;", BOOT5),
    ("c5-link-dir", VF, "            else if (t->type == C2O_T_DIR) e = C2O_EISDIR;\n", "", BOOT5),
    ("c5-vfs-sync", VF, "        int e = roots[i]->ops->fsync(roots[i], 0);", "        int e = 0;", BOOT5),
    ("c5-release-iput", CV4, "        c2w_iput(n->m->w, n->ip);                              /* the last one frees a file with no names */", "", BOOT5),
    ("c5-leaf-bytes", CR4, "        if ((bytes += 24 + nl) > C2FS_BS - start) return 0;", "        bytes += 24 + nl;", HW),
    ("c5-settle", CW, "    if (r < 0 && w->changes != c0 && !w->ro) c2j_fail(w);", "    (void)c0;", HW),
    ("c5-zero-tail-write", CW, "    if (off + n > ip->in.size && (r = zero_tail(w, ip, ip->in.size))) return r;\n", "", HW),
    ("c5-zero-tail-trunc", CW, "    if (size != old && (r = zero_tail(w, ip, size < old ? size : old))) return r;", "", HW),
    ("c5-grow-drops", CW, "        if (e->lblk + e->len > (old + C2FS_BS - 1) / C2FS_BS && (r = shrink(w, ip, 0))) return r;", "        (void)e;", HW),
    ("c5-trunc-orphan", CW, "    if ((r = size < old ? orphan_add(w, ip) : inode_store(w, ip))) return r;", "    if ((r = inode_store(w, ip))) return r;", HW),
    ("c5-replay-ioerr", CJ, "    if (w->jio) return C2O_EIO;", "    (void)w->jio;", HW),
    ("c5-fsync-failed", CW, "    if (w->ro) return w->shut ? 0 : C2O_EIO;", "    if (w->ro) return 0;", HW),
    ("c5-rw-flag", CV4, "    st->flags = !m->w || c2w_readonly(m->w) ? C2O_FS_RDONLY : 0;", "    st->flags = C2O_FS_RDONLY;", BOOT5),
    # ---- D4: the c2fs reader (host) ----
    ("c4-sb-crc", CR4, "    if (c2fs_crc(seed, at, d, 512, 508) != le32(d + 508)) return SB_BAD;\n", "", HF),
    ("c4-sb-layout", CR4, "        s->jlen != l.jlen || s->group0 != l.group0 || s->inodes != l.groups * l.ipg || s->root != C2FS_ROOT)\n        return SB_BAD;", "        s->root != C2FS_ROOT)\n        return SB_BAD;", HF),
    ("c4-sb-jstart", CR4, " || s->jstart != 2 + l.G ||", " ||", HF),
    ("c4-sb-fills", CR4, "    if (s->blocks != fs->nblocks || c2fs_layout(s->blocks, &l)) return SB_BAD;", "    if (s->blocks > fs->nblocks || c2fs_layout(s->blocks, &l)) return SB_BAD;", HF),
    ("c4-sb-backup", CR4, "        r = try_sb(fs, nblocks - 1);", "        r = SB_BAD;", HF),
    ("c4-sb-busy", CR4, "    if (fs->sb.jtail != fs->sb.jhead || (fs->sb.incompat & INCOMPAT_RECOVER))\n        return C2O_EBUSY;", "    if (0)\n        return C2O_EBUSY;", HF),
    ("c4-sb-incompat", CR4, "    if ((s->incompat & ~(INCOMPAT_JOURNAL | INCOMPAT_RECOVER)) || s->fold_version != 1) return C2O_ENOSYS;", "    if (s->fold_version != 1) return C2O_ENOSYS;", HF),
    ("c4-sb-nosys-backup", CR4, "    if (r == C2O_ENOSYS) return r;             /* valid but asks for more than we have: never an older backup */\n", "", HF),
    ("c4-sb-nosys-is-bad", CR4, "#define SB_BAD 1 ", "#define SB_BAD C2O_ENOSYS ", HF),
    ("c4-gd-crc", CR4, "    int ok = c2fs_crc(fs->seed, g, d, 64, 60) == le32(d + 60) && le64(d) == gs", "    int ok = le64(d) == gs", HF),
    ("c4-gd-place", CR4, " && le64(d + 8) == gs + 1 &&\n             le64(d + 16) == gs + 2 &&", " && le64(d + 8) == gs + 1 &&", HF),
    ("c4-in-crc", CR4, " || c2fs_crc(fs->seed, ino, p, 256, 4) != le32(p + 4) || le64(p + 8) != ino) {", " || le64(p + 8) != ino) {", HF),
    ("c4-in-free", CR4, "        r = C2O_ENOENT;                                          /* a free slot */", "        r = 0;", HF),
    ("c4-node-crc", CR4, "        ok = c2fs_crc(fs->seed, blk, d, C2FS_BS, 4) == le32(d + 4);\n", "        ok = 1;\n", HF),
    ("c4-node-owner", CR4, "    ok = ok && le64(d + 16) == owner && le16(d + 24) == depth && count >= 1;", "    ok = ok && le16(d + 24) == depth && count >= 1;", HF),
    ("c4-node-depth", CR4, "    ok = ok && le64(d + 16) == owner && le16(d + 24) == depth && count >= 1;", "    ok = ok && le64(d + 16) == owner && count >= 1;", HF),
    ("c4-node-max", CR4, " && count <= le16(d + 28);\n    if (ok && magic == DIRN_MAGIC && depth)", ";\n    if (ok && magic == DIRN_MAGIC && depth)", HF),
    ("c4-data-block", CR4, "    return g < fs->sb.groups && off >= 2 + fs->sb.itable && off < group_blocks(fs, g);", "    return g < fs->sb.groups && off < group_blocks(fs, g);", HF),
    ("c4-data-run-group", CR4, "    return (blk - fs->sb.group0) / fs->sb.bpg == (blk + len - 1 - fs->sb.group0) / fs->sb.bpg;", "    return 1;", HF),
    ("c4-ext-wrap", CR4, "        if (!len || len > (1u << 31) || first + len < first ||", "        if (!len || len > (1u << 31) ||", HF),
    ("c4-ext-order", CR4, " || (k && first < prev_end) || !data_run(fs, phys, len))", " || !data_run(fs, phys, len))", HF),
    ("c4-index-order", CR4, "        if (k && first <= le64(e + 16 * (k - 1))) return -2;\n", "", HF),
    ("c4-read-holes", CR4, "            r = copy(cctx, done, zeros, take);", "            r = 0;", HF),
    ("c4-leaf-keys", CR4, "        if (k && !key_lt(prev, kk)) return 0;\n        prev = kk;", "        prev = kk;", HF),
    ("c4-leaf-bounds", CR4, "        if (o < start || o + 24 > C2FS_BS) return 0;", "        if (o + 24 > C2FS_BS) return 0;", HF),
    ("c4-leaf-namelen", CR4, "        if (!nl || nl > C2FS_NAME_MAX || o + 24 + nl > C2FS_BS) return 0;", "        if (!nl || o + 24 + nl > C2FS_BS) return 0;", HF),
    ("c4-leaf-type", CR4, "        if (t != C2O_T_FILE && t != C2O_T_DIR && t != C2O_T_LINK) return 0;\n        struct key kk", "        struct key kk", HF),
    ("c4-leaf-count", CR4, "    if (40 + 2 * count > start || start > C2FS_BS) return 0;", "    if (start > C2FS_BS) return 0;", HF),
    ("c4-fold-compare", CR4, "                same = fold_equal(rn, nl, name, len) == 1;", "                same = nl == len;\n                for (size_t b = 0; same && b < len; b++) same = rn[b] == name[b];", HF),
    ("c4-fold-hash", CR4, "    if (fold) {\n        int f = fold_name(name, len, keybuf, sizeof keybuf);", "    if (0) {\n        int f = fold_name(name, len, keybuf, sizeof keybuf);", HF),
    ("c4-next-leaf", CR4, "        if (past) return C2O_ENOENT;\n        leaf = next;", "        (void)next;\n        return C2O_ENOENT;", HF),
    ("c4-loop-guard", CR4, "        if (next && ++c->seen > leaf_bound(fs, dir)) return C2O_EIO;   /* more leaves than the directory holds */\n", "", HF),
    ("c4-lookup-chain-keys", CR4, "        if (have_last && !key_lt(last, fk)) {\n            put(fs, &h);\n            return C2O_EIO;\n        }", "        (void)fk;", HF),
    ("c4-next-chain-keys", CR4, "            if (!key_lt(lk, fk)) return C2O_EIO;\n        }\n        if (next && ++c->seen", "            (void)lk, (void)fk;\n        }\n        if (next && ++c->seen", HF),
    ("c4-next-ino", CR4, "            if (n < 2 || n > fs->sb.inodes) {", "            if (0) {", HF),
    ("c4-index-child0", CR4, "        if (at >= 0 && !blk) return C2O_EIO;                    /* an index entry pointing nowhere */\n", "", HF),
    ("c4-leftmost-child0", CR4, "        blk = le64(h.d + 40 + 16);\n        put(fs, &h);\n        if (!blk) return C2O_EIO;", "        blk = le64(h.d + 40 + 16);\n        put(fs, &h);", HF),
    ("c4-dir-keys", CR4, "            if (i && !key_lt(prev, ek)) r = C2O_EIO;", "            (void)prev;", HF),
    ("c4-mark-ignored", CR4, "    if (__atomic_load_n(h->mark, __ATOMIC_ACQUIRE) & MARK_LEAF) return 0;\n", "    if (1) return 0;\n", HF),
    ("c4-readlink-cap", CR4, "        mcopy(buf, n->area, n->size < cap ? n->size : cap);", "        mcopy(buf, n->area, n->size);", HF),
    # ---- D4: the VFS glue and the cache's mark (boot / host) ----
    ("c4-vfs-ro", CV4, "    st->flags = !m->w || c2w_readonly(m->w) ? C2O_FS_RDONLY : 0;", "    st->flags = 0;", BOOT4),
    ("c4-vfs-fold", CV4, " && (root.flags & C2FS_F_FOLD)) st->flags |= C2O_FS_FOLD;", ") st->flags |= 0;", BOOT4),
    ("c4-vfs-kind", CV4, "    st->kind = C2O_FSK_C2FS;", "    st->kind = C2O_FSK_RAM;", BOOT4),
    ("c4-vfs-readdir", CV4, "    if (index == 0 || index != d->next_index) {", "    if (index == 0) {", BOOT4),
    ("c4-vfs-mode", CV4, "    st->mode = in->mode;", "    st->mode = 0644;", BOOT4),
    ("c4-mark-dirty", BC, "    b->mark = 0;                                          /* changed: what was checked no longer holds */\n", "", HB),
    ("c4-mark-load", BC, "        v->mark = 0;                                      /* new bytes: nothing about them is known */\n", "", HB),
    # ---- D3: the crash disk (host) ----
    ("cd-flush", CDK, "    for (uint32_t i = 0; i < d->nlog; i++) copy(d->durable + d->log[i].blk * d->bs, d->log[i].data, d->bs);\n    drop_log(d);\n    d->flushes++;", "    drop_log(d);\n    d->flushes++;", HC),
    ("cd-fate", CDK, "        if (!fate || fate[i] == CD_LOST) continue;", "        if (!fate) continue;", HC),
    ("cd-torn", CDK, "                if (torn[i] >> s & 1) copy(dst + s * 512, src + s * 512, 512);", "                copy(dst + s * 512, src + s * 512, 512);", HC),
    ("cd-order", CDK, "    for (uint32_t i = 0; i < d->nlog && i < 64; i++)\n        if (which >> i & 1)", "    for (uint32_t i = d->nlog; i-- > 0;)\n        if (i < 64 && which >> i & 1)", HC),
    ("cd-restart", CDK, "    drop_log(d);\n    copy(d->durable, image, bytes);", "    copy(d->durable, image, bytes);", HC),
    ("cd-current", CDK, "    copy(d->current + blk * d->bs, data, d->bs);\n    d->writes++;", "    d->writes++;", HC),
    # ---- D3: the cache (host) ----
    ("bc-hit-io", BC, "            if (b->flags & BB_IO) {                       /* being read or written: wait */\n                wait_locked(c);\n                continue;\n            }\n", "", HB),
    ("bc-victim-pins", BC, "        if (!b->pins) return b;", "        return b;", HB),
    ("bc-victim-io", BC, "        if (b->flags & BB_IO) {\n            *busy = 1;\n            continue;\n        }\n        if (!b->pins)", "        if (!b->pins)", HB),
    ("bc-dirty-victim", BC, "        if (v->flags & BB_DIRTY) {\n            /* Write the victim out first;", "        if (0) {\n            /* Write the victim out first;", HB),
    ("bc-fill0-reads", BC, "        if (!fill) {\n            v->flags = BB_VALID;", "        if (0) {\n            v->flags = BB_VALID;", HB),
    ("bc-read-err-cached", BC, "            hash_out(c, v);                               /* nothing cached */\n", "", HB),
    ("bc-sync-pins", BC, "        if (!(b->flags & BB_DIRTY) || b->pins || b->refs) continue;", "        if (!(b->flags & BB_DIRTY) || b->refs) continue;", HB),
    ("bc-sync-flush", BC, "    c->ops.unlock(c->ops.env);\n    int r = do_flush(c);\n    return first ? first : r;", "    c->ops.unlock(c->ops.env);\n    int r = 0;\n    return first ? first : r;", HB),
    ("bc-list-flush", BC, "    return flush ? do_flush(c) : 0;", "    return 0;", HB),
    ("bc-list-order", BC, "    for (int i = 0; i < n; i++) {\n        struct bbuf *b = list[i];", "    for (int i = n; i-- > 0;) {\n        struct bbuf *b = list[i];", HB),
    ("bc-lru-mru", BC, "    if (!--b->refs) {\n        lru_tail(c, b);", "    if (!--b->refs) {\n        lru_head(c, b);", HB),
    ("bc-write-err-clean", BC, "    if (r) b->flags |= BB_DIRTY;\n    else c->writes++;", "    if (!r) c->writes++;", HB),
    ("bc-evict-err-clean", BC, "                v->flags |= BB_DIRTY;                     /* still newer than the disk */\n", "", HB),
    ("bc-unpin", BC, "    if (ok) b->pins--;", "    (void)0;", HB),
    ("bc-put-wake", BC, "        lru_tail(c, b);\n        c->ops.wake(c->ops.env);                          /* someone may wait for a free buffer */", "        lru_tail(c, b);", HB),
    ("bc-held-busy", BC, "        if (c->bufs[i].refs && !c->bufs[i].pins) *busy = 1;", "        (void)i;", HB),
    ("bc-sync-held", BC, "        if (!(b->flags & BB_DIRTY) || b->pins || b->refs) continue;", "        if (!(b->flags & BB_DIRTY) || b->pins) continue;", HB),
    ("bc-evict-next", BC, "                if (++failed >= c->nbuf) {", "                if (++failed >= 1) {", HB),
    ("bc-put-bug", BC, "        bug(c, \"bc_put of a buffer nobody holds\");", "        (void)0;", HB),
    ("cd-ordered", CDK, "        uint32_t i = order ? order[k] : k;", "        uint32_t i = k;", HC),
    ("blk-progress", V, "        if (now_seen != seen) {", "        if (now_seen != seen && !now_seen) {", BOOT3),
    ("blk-last-look", V, "        on_used(d->v);\n        if (!__atomic_load_n(&d->done[i], __ATOMIC_ACQUIRE)) {", "        if (!__atomic_load_n(&d->done[i], __ATOMIC_ACQUIRE)) {", BOOT3),
    ("bk-bounds", BCK, "    if (blk >= d->sectors / (BCACHE_BS / 512)) return C2O_EINVAL;\n    return blk_read(", "    return blk_read(", BOOT3),
    ("bc-eagain", BC, "            return C2O_EAGAIN;                            /* every buffer pinned: waiting can't help */", "            return 0;", HB),
    # ---- D3: kernel (boot) ----
    ("bk-read-scale", BCK, "    return blk_read(d, blk * (BCACHE_BS / 512), buf, BCACHE_BS / 512);", "    return blk_read(d, blk, buf, BCACHE_BS / 512);", BOOT3),
    ("bk-flush", BCK, "static int k_flush(void *dev) { return blk_flush(dev); }", "static int k_flush(void *dev) { (void)dev; return 0; }", BOOT3),
    ("bk-wake", BCK, "static void k_wake(void *e) { waitq_wake_all(&((struct kcache *)e)->wq); }", "static void k_wake(void *e) { (void)e; }", BOOT3),
    ("cdv-flush", CDV, "        cd_flush(&c->cd);\n        kmutex_unlock(&c->lock);\n        return 0;", "        kmutex_unlock(&c->lock);\n        return 0;", BOOT3),
    ("blk-timeout", V, "    uint64_t deadline = counter_now() + d->timeout_s * counter_freq();", "    uint64_t deadline = 0 * counter_now();", BOOT3),
    # ---- D2: GPT (host) ----
    ("gpt-sig", G, "        if (h[i] != sig[i]) return -1;\n    if (le32(h + 8)", "        (void)sig;\n    if (le32(h + 8)", HG),
    ("gpt-rev", G, "    if (le32(h + 8) >> 16 != 1) return -1;                 /* revision 1.x */\n", "", HG),
    ("gpt-hs-min", G, "    if (hs < 92 || hs > bs) return -1;", "    if (hs > bs) return -1;", HG),
    ("gpt-hs-max", G, "    if (hs < 92 || hs > bs) return -1;", "    if (hs < 92) return -1;", HG),
    ("gpt-crc", G, "    if (c != le32(h + 16)) return -1;\n", "", HG),
    ("gpt-crc-field", G, "    c = crc32_ieee(c, zero4, 4);", "    c = crc32_ieee(c, h + 16, 4);", HG),
    ("gpt-mylba", G, "    if (le64(h + 24) != at || le64(h + 32) >= nblocks) return -1;", "    if (le64(h + 32) >= nblocks) return -1;", HG),
    ("gpt-alt", G, "    if (le64(h + 24) != at || le64(h + 32) >= nblocks) return -1;", "    if (le64(h + 24) != at) return -1;", HG),
    ("gpt-usable", G, "    if (o->first_usable < 2 || o->last_usable >= nblocks - 1 || o->first_usable > o->last_usable) return -1;", "    if (o->first_usable > o->last_usable) return -1;", HG),
    ("gpt-esize", G, " || (o->esize & (o->esize - 1)) || !o->n) return -1;", " || !o->n) return -1;", HG),
    ("gpt-esize-min", G, "    if (o->esize < 128 || o->esize > 4096", "    if (o->esize > 4096", HG),
    ("gpt-array-max", G, "    if (bytes > GPT_ARRAY_MAX) return -1;\n", "", HG),
    ("gpt-array-place", G, "    if (e0 < 2 || e1 >= nblocks - 1 || e1 < e0) return -1;\n", "", HG),
    ("gpt-array-usable", G, "    if (!(e1 < o->first_usable || e0 > o->last_usable)) return -1;\n", "", HG),
    ("gpt-array-crc", G, "    if (crc32_ieee(0, arr, (size_t)h.n * h.esize) != h.array_crc) return COPY_BAD;\n", "", HG),
    ("gpt-part-range", G, " || p->first < h.first_usable || p->last > h.last_usable) return COPY_BAD;", ") return COPY_BAD;", HG),
    ("gpt-overlap", G, "            if (!(out->part[a].last < out->part[b].first || out->part[b].last < out->part[a].first)) return COPY_BAD;", "            (void)b;", HG),
    ("gpt-max-parts", G, "        if (out->nparts == GPT_MAX_PARTS) return COPY_BAD;   /* more partitions than we can show */", "        if (out->nparts == GPT_MAX_PARTS) continue;", HG),
    ("gpt-backup-first", G, "    if (out->primary_ok) {\n        out->from = GPT_FROM_PRIMARY;", "    if (out->primary_ok && !b_ok) {\n        out->from = GPT_FROM_PRIMARY;", HG),
    ("gpt-noent", G, "    if (signed_) return C2O_EINVAL;\n", "", HG),
    ("gpt-readerr-fatal", G, "    int rb = try_copy(rd, ctx, bs, nblocks, nblocks - 1, scratch, out, &signed_);\n    int b_ok = rb == 0;", "    int rb = try_copy(rd, ctx, bs, nblocks, nblocks - 1, scratch, out, &signed_);\n    if (rb < 0) return rb;\n    int b_ok = rb == 0;", HG),
    ("gpt-readerr-lost", G, "    if (rp < 0) return rp;                 /* nothing readable to say there is or isn't a table */\n", "", HG),
    ("gpt-reread", G, "        int r = try_copy(rd, ctx, bs, nblocks, nblocks - 1, scratch, out, &signed_);\n        if (r) return r < 0 ? r : C2O_EINVAL;", "        int r = 0;\n        if (r) return r < 0 ? r : C2O_EINVAL;", HG),
    ("gpt-name-ctl", G, "        if (c < 0x20 || c == 0x7f || (c >= 0x80 && c < 0xa0)) c = '?';   /* no control characters on the console */\n", "", HG),
    ("gpt-name-last-hi", G, "        if (c >= 0xd800 && c <= 0xdbff && i + 1 < 36) {", "        if (c >= 0xd800 && c <= 0xdbff) {", HG),
    ("gpt-surrogate", G, "                c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);", "                c = 0x10000 + ((c - 0xd800) << 10);", HG),
    ("gpt-name-nul", G, "        if (!c) break;\n        if (c >= 0xd800", "        if (c >= 0xd800", HG),
    ("guid-order", G, "static const uint8_t order[16] = { 3, 2, 1, 0, 5, 4, 7, 6,", "static const uint8_t order[16] = { 0, 1, 2, 3, 4, 5, 6, 7,", HG),
    ("guid-tail", G, "    return s[36] ? -1 : 0;", "    return 0;", HG),
    ("crc-poly", CR, "0xedb88320u, 0xf00f9344u", "0xedb88321u, 0xf00f9344u", HG),
    # ---- D2: partitions (boot) ----
    ("part-offset", D, "op == BLK_FLUSH ? 0 : sector + d->start", "op == BLK_FLUSH ? 0 : sector", BOOTG),
    ("part-size", D, "        q->sectors = (p->last - p->first + 1) * per;", "        q->sectors = (p->last - p->first + 2) * per;", BOOTG),
    ("part-ro", D, "        q->ro = d->ro;", "        q->ro = 0;", BOOTG),
    ("part-slot", D, "        q->part = p->slot;", "        q->part = i + 1;", BOOTG),
    ("scan-none", V, "    for (int i = 0; i < ndisks; i++) blk_scan_partitions(&disks[i].bd);   // D2: /dev/vdNpM", "", BOOTG),
    ("bounce-kept", D, "    if (b->opens && !--b->opens && b->bounce) {", "    if (b->opens && !--b->opens && 0) {", BOOT),
    ("part-index", D, "    d->index = d->parent ? d->parent->index : (uint32_t)nblk;", "    d->index = (uint32_t)nblk;", BOOTG),
    ("part-per", D, "        q->start = p->first * per;", "        q->start = p->first;", BOOTG),
    ("part-per-size", D, "        q->sectors = (p->last - p->first + 1) * per;", "        q->sectors = p->last - p->first + 1;", BOOTG),
    ("scan-per", D, "    return blk_read(d, lba * per, buf, (uint64_t)count * per);", "    return blk_read(d, lba + 0 * per, buf, (uint64_t)count * per);", BOOTG),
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
            if test in (BOOT, BOOT9, BOOTG, BOOT3, BOOT4, BOOT5, BOOT6) and subprocess.run("nice -n 15 make -j3 build/c2o.img", shell=True, capture_output=True,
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
