#!/usr/bin/env python3
"""K7 part 2 mutation checks (kernel side). Our own code. Run in a scratch
copy, never the worktree (one heavy job on the machine at a time):
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && python3 -u tests/boot/k7_mutate.py SCRATCH [ids...]
Each mutant edits one line from a pristine backup, rebuilds the kernel and
runs the K7 boot cases; files are restored in finally, at exit and on
signals. Part 1's pure code has tests/host/k7/mutate.py."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
BOOT = "nice -n 10 make -j3 all >/dev/null 2>&1 && ONLY='^(module-kernel|pack-kernel|pack-shell|pack-stress|module-wx-text|module-wx-rodata)$' nice -n 10 sh tests/boot/run.sh build/c2o.img"
R, P, K, PK, V, S = ("kernel/core/registry.c", "kernel/core/process.c", "kernel/module/kmodule.c",
                     "kernel/module/pack.c", "kernel/mm/vm.c", "kernel/core/syscall.c")
PE = "kernel/core/personality.c"
MUT = [
    ("get-no-use", PE, "        table[i].uses++;\n        p = table[i].p;", "        p = table[i].p;"),
    ("close-ignores-uses", R, "    if (!uses && m) closing = m;\n    registry_unlock();\n    return uses;", "    if (m) closing = m;\n    registry_unlock();\n    return 0;"),
    ("free-no-put", P, "    if (p->pers) personality_put(p->pers);   /* K7: its module may unload now */", "    (void)0;"),
    ("exec-no-old-put", S, "        personality_put(p->old_pers);\n        p->old_pers = 0;", "        p->old_pers = 0;"),
    ("exec-no-stash", P, "    p->old_pers = old_pers;                    /* given back after dispatch returns */", "    (void)old_pers;"),
    ("no-text-protect", K, "(lay.size[MOD_TEXT] && vm_module_protect(mem.run[MOD_TEXT], page_up(lay.size[MOD_TEXT]), PT_R | PT_X)) ||", "0 ||"),
    ("no-rodata-protect", K, "(lay.size[MOD_RODATA] && vm_module_protect(mem.run[MOD_RODATA], page_up(lay.size[MOD_RODATA]), PT_R))", "0"),
    ("no-name-check", K, "else if ((want_name && !same(lk.name, want_name)) || (want_api && want_api != MODULE_API_VERSION)) {", "else if ((want_name && 0 && !same(lk.name, want_name)) || (want_api && 0 && want_api != MODULE_API_VERSION)) {"),
    ("init-fail-no-drop", K, "        registry_drop(m);               /* hidden all along: nothing uses them */", "        (void)0;"),
    ("init-no-reopen", K, "    registry_reopen();\n    kprintf(\"c2o: module: %s loaded at", "    kprintf(\"c2o: module: %s loaded at"),
    ("stale-le", PK, "    else if (rec && p.serial < rec->serial) {", "    else if (rec && p.serial <= rec->serial) {"),
    ("stale-none", PK, "    else if (rec && p.serial < rec->serial) {", "    else if (0) {"),
    ("dep-serial", PK, "        if (!dr || !dr->installed || dr->serial < d.min_serial) {", "        if (!dr || !dr->installed) {"),
    ("remove-needed", PK, "                r = C2O_EBUSY;\n            }", "            }"),
    ("no-cleanup", PK, "        if (created) remove_tree(dir);      /* nothing left behind */", "        (void)created;"),
    ("remove-keeps-installed", PK, "        rec->installed = 0;   /* the serial stays: anti-rollback */", "        (void)0;"),
    ("sig-as-bad", PK, "    if (r == C2PACK_ESIG || r == C2PACK_EKEY) {", "    if (r == C2PACK_ESIG) {"),
    ("no-payload-check", PK, "    if (r || (r = c2pack_check_payload(&p))) {", "    if (r) {"),
    ("list-no-cap", S, "    if (max > PACK_MAX) max = PACK_MAX;", "    (void)0;"),
    ("window-no-zero", V, "        memset((void *)(uintptr_t)phys_to_virt(pa), 0, PAGE_SIZE);\n        module_pages++;", "        module_pages++;"),
]
backups = {}
def restore():
    for p, d in backups.items():
        open(p, "w").write(d)
atexit.register(restore)
for sg in (signal.SIGINT, signal.SIGTERM):
    signal.signal(sg, lambda *_: (restore(), sys.exit(1)))
counts = {}
for mid, path, old, new in MUT:
    if ONLY and mid not in ONLY: continue
    backups.setdefault(path, open(path).read())
    src = backups[path]
    if src.count(old) != 1:
        res = "BADMUT"
    else:
        try:
            open(path, "w").write(src.replace(old, new))
            b = subprocess.run("nice -n 10 make -j3 all", shell=True, capture_output=True, env=env, timeout=900)
            if b.returncode:
                res = "NOBUILD"
            else:
                r = subprocess.run(BOOT, shell=True, capture_output=True, env=env, timeout=900)
                res = "CAUGHT" if r.returncode else "SURVIVED"
        except subprocess.TimeoutExpired:
            res = "CAUGHT (timeout)"
        finally:
            open(path, "w").write(src)
    counts[res.split()[0]] = counts.get(res.split()[0], 0) + 1
    print("%-24s %s" % (mid, res), flush=True)
restore()
print("summary: " + ", ".join("%s %d" % kv for kv in sorted(counts.items())), flush=True)
