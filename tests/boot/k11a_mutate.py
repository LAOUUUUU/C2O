#!/usr/bin/env python3
"""K11a mutation checks (shared-memory objects). Our own code.
Run in a scratch copy, never the worktree, at low priority:
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && nice -n 15 python3 -u tests/boot/k11a_mutate.py SCRATCH [ids...]
Each mutant edits one spot from a pristine backup. Host mutants rebuild and
run the host test that covers the file; boot mutants rebuild the kernel and
run the K11a boot cases (plus the user-VM ones that share uvm.c). Files are
restored in finally, at exit and on signals. A mutant is caught when its
tests fail (or time out)."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
if os.path.isdir(os.path.join(ROOT, ".git")):
    sys.exit("refusing to mutate a git checkout: copy it to a scratch folder first")
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
def host(t):
    return f"rm -f build/host/{t} && nice -n 15 make build/host/{t} >/dev/null 2>&1 && build/host/{t}"
H_SHM, H_UVM = host("test_shm"), host("test_uvm")
H_BOTH = H_SHM + " && " + H_UVM
BOOT = ("ONLY='^(k11a-shm|k11a-shm-1cpu|k11a-stress|user-vm)$' "
        "nice -n 15 sh tests/boot/run.sh build/c2o.img")
S, U, VC, SC = "kernel/mm/shm.c", "kernel/mm/uvm.c", "kernel/core/vmcall.c", "kernel/core/shmcall.c"
MUT = [
    # ---- the object (host) ----
    ("shm-no-zero", S, "        memset(kva(pa), 0, PAGE);\n", "", H_SHM),
    ("shm-size-max", S, "if (!size || size > C2O_SHM_SIZE_MAX) return C2O_EINVAL;", "if (!size) return C2O_EINVAL;", H_SHM),
    ("shm-limit-objects", S, "objs + 1 > C2O_SHM_PROC_OBJECTS", "objs > C2O_SHM_PROC_OBJECTS", H_SHM),
    ("shm-limit-bytes", S, " || (pages + o->npages) * PAGE > limit_bytes", "", H_SHM),
    ("shm-limit-kernel", S, "    if (o->owner) {\n        if (used + 1", "    if (1) {\n        if (used + 1", H_SHM),
    ("shm-table-full", S, "    if (slot < 0) return C2O_EAGAIN;\n", "    if (slot < 0) slot = 0;\n", H_SHM),
    ("shm-id-reused", S, "    o->id = next_id++;", "    o->id = (uint64_t)slot + 1;", H_SHM),
    ("shm-put-early", S, "    if (old != 1) return;", "    if (old > 2) return;", H_SHM),
    ("shm-phys-freed", S, "    if (o->base) {\n        if (o->release) o->release(o->arg);\n    } else {",
     "    if (o->base) {\n        pmm_free(o->base, 0);\n    } else {", H_SHM),
    ("shm-page-bound", S, "    if (index >= o->npages) return 0;\n", "", H_SHM),
    ("shm-nomem-leak", S, "            free_pages(o, i);\n", "", H_SHM),
    ("shm-phys-unaligned", S, "if (!pa || pa % PAGE ||", "if (!pa ||", H_SHM),
    ("shm-usage-all", S, "        if (table[i] && table[i]->owner == owner) {", "        if (table[i]) {", H_SHM),
    # ---- shared regions (host) ----
    ("uvm-shm-x", U, "        if (prot & SEG_X) return -1;\n", "", H_UVM),
    ("uvm-shm-maxprot-x", U, "        maxprot &= ~(unsigned)SEG_X;\n", "", H_UVM),
    ("uvm-shm-range", U, "    if (off > bytes || size > bytes - off) return -1;", "    if (off > bytes) return -1;", H_UVM),
    ("uvm-shm-offset", U, "    if (!o || off % PAGE || size % PAGE) return -1;", "    if (!o || size % PAGE) return -1;", H_UVM),
    ("uvm-split-noref", U, "        hi.foff += addr - vm->r[i].start;\n        shm_get(hi.file);", "        hi.foff += addr - vm->r[i].start;", H_UVM),
    ("uvm-split-nooff", U, "    } else if (hi.kind == UVM_SHM) {\n        hi.foff += addr - vm->r[i].start;", "    } else if (hi.kind == UVM_SHM) {", H_UVM),
    ("uvm-merge-any", U, "    if (a->kind == UVM_SHM && (a->file != b->file || a->foff + (a->end - a->start) != b->foff)) return;\n", "", H_UVM),
    ("uvm-merge-gap", U, " || a->foff + (a->end - a->start) != b->foff)) return;", ")) return;", H_UVM),
    ("uvm-merge-noput", U, "    if (b->kind == UVM_SHM) shm_put(b->file);   /* a holds the object too */\n", "", H_UVM),
    ("uvm-drop-frees", U, "        if (r->kind == UVM_SHM) {   /* never freed here", "        if (0) {   /* never freed here", H_UVM),
    ("uvm-destroy-frees", U, "            if (!pt_unmap(&vm->pt, a, PAGE)) vm->shm_pages--;", "            (void)a;", H_UVM),
    ("uvm-destroy-noput", U, "        if (vm->r[i].kind == UVM_SHM) shm_put(vm->r[i].file);\n", "", H_UVM),
    ("uvm-unmap-noput", U, "            shm_put(r->file);   /* ...before the object may free them */", "            (void)0;", H_UVM),
    ("uvm-shm-guard", U, "        if (vm->r[i].kind == UVM_SHM) return -1;   /* one-shot guards are a process's own business */\n", "", H_UVM),
    ("uvm-fill-index", U, "shm_page(r->file, (r->foff + (va - r->start)) / PAGE)", "shm_page(r->file, (va - r->start) / PAGE)", H_UVM),
    ("uvm-fill-count", U, "        pte_sync();\n        vm->shm_pages++;\n        return 0;", "        pte_sync();\n        return 0;", H_UVM),
    ("uvm-bytes", U, "            vm->shm_bytes -= r->end - r->start;\n", "", H_UVM),
    ("uvm-committed", U, " || r->kind == UVM_SHM;\n}", ";\n}", H_UVM),
    # ---- calls and files (boot) ----
    ("mmap-ro-writable", VC, "    else if (!(file->flags & C2O_O_WRITE)) sm.maxprot = SEG_R;     /* a read-only handle: never writable */\n", "", BOOT),
    ("mmap-ro-prot", VC, "    if (!r && (prot & ~sm.maxprot)) r = C2O_EBADF;                 /* not open for writing */\n", "", BOOT),
    ("mmap-range", VC, "    if (!r && (off > bytes || size > bytes - off)) r = C2O_EINVAL;", "    if (!r && off > bytes) r = C2O_EINVAL;", BOOT),
    ("mmap-flags", VC, "if ((flags & (C2O_MAP_ANON | C2O_MAP_RESERVE | C2O_MAP_GUARD)) || (prot & C2O_PROT_EXEC)) return C2O_EINVAL;",
     "if (prot & C2O_PROT_EXEC) return C2O_EINVAL;", BOOT),
    ("mmap-any-file", VC, "    if (!sm.o) r = C2O_EINVAL;                                     /* only shared-memory objects map shared */", "    if (0) r = C2O_EINVAL;", BOOT),
    ("restrict-writable", SC, "    int r = o ? shm_file(o, C2O_O_READ, &ro) : C2O_EINVAL;", "    int r = o ? shm_file(o, C2O_O_READ | C2O_O_WRITE, &ro) : C2O_EINVAL;", BOOT),
    ("flush-no-put", SC, "        shm_put(n->o);\n        kfree(n);", "        kfree(n);", BOOT),
    ("create-extra-ref", SC, "    shm_put(o);   /* the file holds it now (or nothing does, and it is gone) */\n", "", BOOT),
    ("file-no-ref", SC, "    shm_get(o);\n    return 0;", "    return 0;", BOOT),
    ("create-flags", SC, "    if (flags) return C2O_EINVAL;\n    shm_flush();", "    (void)flags;\n    shm_flush();", BOOT),
    ("stats-shared", SC, "out->shared_pages = __atomic_load_n(&q->vm.shm_pages, __ATOMIC_RELAXED);", "out->shared_pages = __atomic_load_n(&q->vm.pages, __ATOMIC_RELAXED);", BOOT),
    ("stats-no-pid", SC, "    if (!found) return C2O_ESRCH;", "    (void)found;", BOOT),
    ("stat-type", SC, "    st->type = C2O_T_SHM;", "    st->type = C2O_T_FILE;", BOOT),
    ("shm-no-global-cap", S, "        if (user_pages + o->npages > pmm_total_pages() / 2) return C2O_EAGAIN;\n", "", H_SHM),
    ("shm-no-kernel-slots", S, "        if (used + 1 > SHM_MAX_OBJECTS - SHM_KERNEL_SLOTS) return C2O_EAGAIN;\n", "", H_SHM),
    ("release-direct", SC, "    struct shm_node *n = container_of(v, struct shm_node, v);\n    struct shm_node *head", "    struct shm_node *n = container_of(v, struct shm_node, v);\n    shm_put(n->o);\n    kfree(n);\n    return;\n    struct shm_node *head", BOOT),
    ("stats-no-flush", SC, "    shm_flush();   /* counts with every closed object's put done */\n", "", BOOT),
    ("flush-drops-rest", SC, "        n = next;\n    }\n    kmutex_unlock(&flush_lock);", "        n = 0;\n        (void)next;\n    }\n    kmutex_unlock(&flush_lock);", BOOT),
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
            if test is BOOT and subprocess.run("nice -n 15 make -j3 build/c2o.img", shell=True, capture_output=True,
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
