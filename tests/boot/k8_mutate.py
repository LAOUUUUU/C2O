#!/usr/bin/env python3
"""K8 part a mutation checks. Our own code. Run in a scratch copy, never the
worktree (one heavy job on the machine at a time):
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && python3 -u tests/boot/k8_mutate.py SCRATCH [ids...]
Each mutant edits one spot from a pristine backup. Host mutants rebuild and
run the host test that covers the file; boot mutants rebuild the kernel and
run the K8 (and the touched K5/K6) boot cases. Files are restored in
finally, at exit and on signals. A mutant is caught when its tests fail."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
HOST_ELF = "rm -f build/host/test_elf && nice -n 10 make build/host/test_elf >/dev/null 2>&1 && build/host/test_elf"
HOST_UVM = "rm -f build/host/test_uvm && nice -n 10 make build/host/test_uvm >/dev/null 2>&1 && build/host/test_uvm"
BOOT = ("nice -n 10 make -j3 all >/dev/null 2>&1 && ONLY='^(user-env|user-pie|k8-hooks|user-exec|user-args|user-regs-1cpu|"
        "user-fault|pack-kernel)$' nice -n 10 sh tests/boot/run.sh build/c2o.img")
E, BF, U, PE = "kernel/core/elf.c", "kernel/core/binfmt.c", "kernel/mm/uvm.c", "kernel/core/personality.c"
X, P, S = "kernel/core/exec.c", "kernel/core/process.c", "kernel/core/syscall.c"
MUT = [
    # ---- pure code, host tests ----
    ("rel-align", E, "if (info != R_AARCH64_RELATIVE || (where & 7) || !in_image(img, where))", "if (info != R_AARCH64_RELATIVE || !in_image(img, where))", HOST_ELF),
    ("rel-anywhere", E, "if (info != R_AARCH64_RELATIVE || (where & 7) || !in_image(img, where))", "if (info != R_AARCH64_RELATIVE || (where & 7))", HOST_ELF),
    ("rel-any-type", E, "if (info != R_AARCH64_RELATIVE || (where & 7) || !in_image(img, where))", "if ((where & 7) || !in_image(img, where))", HOST_ELF),
    ("rel-no-slide", E, "write64(ctx, where + slide, addend + slide)", "write64(ctx, where + slide, addend)", HOST_ELF),
    ("dyn-needed", E, "case DT_NEEDED: case DT_REL:", "case DT_REL:", HOST_ELF),
    ("dyn-jmprel", E, "        case DT_JMPREL:\n            if (val) return ELF_EDYN;", "        case DT_JMPREL:\n            (void)val;", HOST_ELF),
    ("dyn-relaent", E, "(relaent && relaent != RELA_SIZE)", "0", HOST_ELF),
    ("dyn-two", E, "if (ndyn > 1 || !in_file(dyn_off, dyn_size, len) || dyn_size % 16)", "if (!in_file(dyn_off, dyn_size, len) || dyn_size % 16)", HOST_ELF),
    ("rela-off-seg", E, "va - v <= fs && size <= fs - (va - v)", "va - v <= fs", HOST_ELF),
    ("pie-min", E, "if ((!pie && vaddr < USER_MIN)", "if ((vaddr < USER_MIN)", HOST_ELF),
    ("exec-min", E, "if ((!pie && vaddr < USER_MIN)", "if ((0 && vaddr < USER_MIN)", HOST_ELF),
    ("palign-pow2", E, "if (palign & (palign - 1) || palign > MAX_PIE_ALIGN)", "if (palign > MAX_PIE_ALIGN)", HOST_ELF),
    ("pie-no-reloc-check", E, "int r = elf_relocate(file, len, img, 0, 0, 0);   /* every relocation must be one we apply */", "int r = 0;", HOST_ELF),
    ("chk-wx", BF, "((s->flags & SEG_W) && (s->flags & SEG_X)) ||", "", HOST_ELF),
    ("chk-maxflags", BF, "(s->maxflags && (s->flags & ~s->maxflags))", "0", HOST_ELF),
    ("chk-reserve", BF, "if (s->flags != SEG_RESERVE || s->filesz || s->maxflags) return EXEC_IMG_EWX;", "(void)0;", HOST_ELF),
    ("chk-overlap", BF, "if (a0 < b1 && b0 < a1) return EXEC_IMG_EOVERLAP;", "(void)b0;", HOST_ELF),
    ("chk-slide-align", BF, "if (a < PG || (a & (a - 1)) || slide % a) return EXEC_IMG_EALIGN;", "if (a < PG || (a & (a - 1))) return EXEC_IMG_EALIGN;", HOST_ELF),
    ("chk-fixed-slide", BF, "    } else if (slide) {\n        return EXEC_IMG_EALIGN;", "    } else if (0) {\n        return EXEC_IMG_EALIGN;", HOST_ELF),
    ("chk-min", BF, "if (!reserve && lo < USER_MIN) return EXEC_IMG_ERANGE;", "(void)0;", HOST_ELF),
    ("chk-cap", BF, "if (total > USER_IMAGE_MAX) return EXEC_IMG_EBIG;", "(void)0;", HOST_ELF),
    ("chk-entry", BF, "if ((img->entry & 3) || (need_entry && !entry_ok)) return EXEC_IMG_EENTRY;", "if (img->entry & 3) return EXEC_IMG_EENTRY;", HOST_ELF),
    ("chk-file", BF, "s->filesz > file_len - s->offset", "0", HOST_ELF),
    ("ops-version", PE, "if (o->version != PERS_OPS_VERSION || o->reserved", "if (o->reserved", HOST_ELF),
    ("ops-carry-map", PE, "return o->ret != PERS_RET_CARRY || o->map_error;", "return 1;", HOST_ELF),
    ("uvm-wx", U, "if ((prot & SEG_W) && (prot & SEG_X)) return -1;   /* W^X: the one check for user mappings */", "(void)0;", HOST_UVM),
    ("uvm-maxprot", U, "|| (prot & ~maxprot)) return -1;", ") return -1;", HOST_UVM),
    ("uvm-free-adjacent", U, "return i == vm->n || vm->r[i].start >= end;", "return i == vm->n || vm->r[i].start > end;", HOST_UVM),
    ("uvm-fit-low", U, "    if (at < gap_lo) return 0;\n", "", HOST_UVM),
    ("uvm-oom-leak", U, "            drop_pages(vm, va, a);\n", "", HOST_UVM),
    ("uvm-no-zero", U, "if (pa) memset((void *)(uintptr_t)(pa + vm->pt.va_offset), 0, PAGE);", "(void)0;", HOST_UVM),
    ("uvm-peek-partial", U, "    if (!all_mapped(vm, va, len)) return -1;\n", "", HOST_UVM),
    ("uvm-cap", U, "    if (vm->n == UVM_MAX_REGIONS) return -1;\n", "", HOST_UVM),
    # ---- kernel, boot cases ----
    ("spsr-any", S, "    f->spsr = keep | (f->spsr & SPSR_NZCV);", "    (void)keep;", BOOT),
    ("carry-not-set", S, "        f->spsr |= SPSR_C;", "        (void)0;", BOOT),
    ("carry-not-cleared", S, "        f->spsr &= ~SPSR_C;", "        (void)0;", BOOT),
    ("result-over-exec", S, "    if (!process_current()->exec_done) f->x[0] = (uint64_t)r;", "    f->x[0] = (uint64_t)r;", BOOT),
    ("xreq-flags", S, "    if (u.flags) return C2O_EINVAL;\n", "", BOOT),
    ("exit-value-8bit", S, "process_exit_value((uint32_t)f->x[0]);", "process_exit((int)(f->x[0] & 0xff));", BOOT),
    ("status-unmasked", P, "void process_exit_value(uint32_t value) { do_exit((int)(value & 0xff), value); }", "void process_exit_value(uint32_t value) { do_exit((int)value, value); }", BOOT),
    ("no-thread-start", P, "    if (p->pers->ops && p->pers->ops->thread_start) p->pers->ops->thread_start(p, f);\n    f->spsr = 0;                     /* EL0t", "    f->spsr = 0;                     /* EL0t", BOOT),
    ("thread-start-spsr", P, "    f->spsr = 0;                     /* EL0t, AArch64, interrupts on: whatever the hook did */\n", "", BOOT),
    ("no-exit-hook", P, "    if (data && o && o->exit) o->exit(me, data, PERS_EXIT_PROCESS);", "    (void)data;", BOOT),
    ("no-exec-hook", P, "if (old_data && old_pers->ops && old_pers->ops->exit) old_pers->ops->exit(p, old_data, PERS_EXIT_EXEC);", "(void)old_data;", BOOT),
    ("tpidrro-zero", P, "o && (o->flags & PERS_TPIDRRO_CPU) ? (uint64_t)this_cpu()->id : p->tpidrro", "o && 0 ? (uint64_t)this_cpu()->id : 0", BOOT),
    ("tpidrro-always-cpu", P, "o && (o->flags & PERS_TPIDRRO_CPU) ? (uint64_t)this_cpu()->id : p->tpidrro", "o || 1 ? (uint64_t)this_cpu()->id : p->tpidrro", BOOT),
    ("no-fixup", X, "if (fmt->fixup && (r = fmt->fixup(&b->x, file, len, img, *slide))) {", "if (0) {", BOOT),
    ("no-envp-reg", X, "        if (!part) x->reg[2] = at;   /* envp starts after argv's NULL */\n", "", BOOT),
    ("no-entry-check", X, "    if ((x->entry & 3) || !uvm_executable(&b->vm, x->entry)) {", "    if (x->entry & 3) {", BOOT),
    ("no-abort-hook", X, "            x->pers->ops->exit(x->proc, x->pers_data, PERS_EXIT_ABORT);", "            (void)0;", BOOT),
    ("no-hint", X, "    if (!(want % align) && usable(vm, img, len, want, need_entry)) {", "    if (0) {", BOOT),
    ("argc-unlimited", X, "    return n > max_count ? C2O_E2BIG : n;", "    return n > max_count + 100000 ? C2O_E2BIG : n;", BOOT),
    ("no-guard-reserve", X, "    if (uvm_reserve(&b->vm, lo - STACK_GUARD, STACK_GUARD, UVM_GUARD)) return C2O_ENOMEM;\n", "", BOOT),
    ("no-dcache-clean", X, "    uvm_clean_exec(&b->vm);\n", "", BOOT),
    ("exit-recurse", P, "    if (!me->exiting) {\n        me->exiting = 1;", "    if (1) {\n        me->exiting = 1;", BOOT),
    ("exec-no-thread-exit", P, "    if (old_pers->ops && old_pers->ops->thread_exit) old_pers->ops->thread_exit(p);", "    (void)0;", BOOT),
    ("exit-data-lost", P, "    void *data = me->pers_data;                /* handed over once, even if thread_exit ended it again */", "    void *data = me->exiting > 1 ? me->pers_data : 0;", BOOT),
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
            if test is BOOT and subprocess.run("nice -n 10 make -j3 all", shell=True, capture_output=True, env=env,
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
