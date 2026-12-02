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
HOST_UA = "rm -f build/host/test_uaccess && nice -n 10 make build/host/test_uaccess >/dev/null 2>&1 && build/host/test_uaccess"
HOST_PGT = "rm -f build/host/test_pgtable && nice -n 10 make build/host/test_pgtable >/dev/null 2>&1 && build/host/test_pgtable"
BOOT = ("nice -n 10 make -j3 all >/dev/null 2>&1 && ONLY='^(user-env|user-pie|k8-hooks|user-vm|user-exec|user-args|user-regs-1cpu|"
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
    ("uvm-protect-wx", U, "    if ((prot & SEG_W) && (prot & SEG_X)) return -1;   /* never W+X, whatever maxprot says */\n", "", HOST_UVM),
    ("uvm-maxprot", U, "|| (prot & ~maxprot)) return -1;", ") return -1;", HOST_UVM),
    ("protect-maxprot", U, "        if (prot & ~vm->r[i].maxprot) return -1;", "        (void)0;", HOST_UVM),
    ("uvm-free-adjacent", U, "return i == vm->n || vm->r[i].start >= end;", "return i == vm->n || vm->r[i].start > end;", HOST_UVM),
    ("uvm-fit-low", U, "    if (at < gap_lo) return 0;\n", "", HOST_UVM),
    ("uvm-no-zero", U, "    memset(k, 0, PAGE);\n", "", HOST_UVM),
    ("uvm-peek-partial", U, "    if (!all_committed(vm, first, end)) return -1;\n", "", HOST_UVM),
    ("uvm-cap", U, "    if (vm->n + more > UVM_MAX_REGIONS) return -1;\n", "", HOST_UVM),
    ("split-file-ref", U, "        if (fops) fops->get(hi.file);\n", "", HOST_UVM),
    ("split-foff", U, "        hi.foff += addr - vm->r[i].start;\n", "", HOST_UVM),
    ("unmap-guard", U, "        if (vm->r[i].kind == UVM_GUARD) return -1;", "        (void)0;", HOST_UVM),
    ("unmap-keeps-pages", U, "                drop_page(vm, a);\n", "                (void)a;\n", HOST_UVM),
    ("unmap-file-put", U, "        if (r->kind == UVM_FILE && fops) fops->put(r->file);\n        remove_at(vm, i);", "        remove_at(vm, i);", HOST_UVM),
    ("protect-no-remap", U, "            bad |= remap_page(vm, a, r);", "            (void)a;", HOST_UVM),
    ("guard-no-clear", U, "    r->flags &= (uint8_t)~UVM_F_GUARDPG;\n", "", HOST_UVM),
    ("guard-no-grow", U, "        if (below && below->kind == UVM_RESERVED && !(prot & ~below->maxprot)) {", "        if (0 && below) {", HOST_UVM),
    ("guard-before-perm", U, "        if (((access & UVM_WRITE) && !(r->prot & SEG_W)) || ((access & UVM_EXEC) && !(r->prot & SEG_X))) return -1;\n        if (r->flags & UVM_F_GUARDPG) {", "        if (r->flags & UVM_F_GUARDPG) {", HOST_UVM),
    ("no-merge", U, "    if (i == 0 || i == vm->n || vm->r[i].start != addr || vm->r[i - 1].end != addr) return;", "    return;", HOST_UVM),
    ("merge-files", U, "if (a->kind != b->kind || a->kind == UVM_FILE ||", "if (a->kind != b->kind ||", HOST_UVM),
    ("merge-any-prot", U, " || a->prot != b->prot || a->maxprot != b->maxprot ||", " ||", HOST_UVM),
    ("slots-always", U, "    if (reserve_slots(vm, inside(vm, va) + inside(vm, end))) return -1;\n    split_at(vm, va);\n    split_at(vm, end);\n    int i = first_after(vm, va);", "    if (reserve_slots(vm, 2)) return -1;\n    split_at(vm, va);\n    split_at(vm, end);\n    int i = first_after(vm, va);", HOST_UVM),
    ("file-read-error", U, "            if (n < 0) {   /* an I/O error is a fault, never silently zeroed code */", "            if (0) {", HOST_UVM),
    ("next-page-skip-all", "kernel/mm/pgtable.c", "        else if ((t[index_of(va, 3)] & 3) == DESC_PAGE) return va;", "        else if (0) return va;", HOST_PGT),
    ("fault-no-prot", U, "        if (((access & UVM_WRITE) && !(r->prot & SEG_W)) || ((access & UVM_EXEC) && !(r->prot & SEG_X))) return -1;", "        (void)0;", HOST_UVM),
    ("fault-prot0", U, "        if (!r->prot) return -1;\n", "", HOST_UVM),
    ("file-no-fend", U, "if (r->kind == UVM_FILE && va < r->fend) {", "if (r->kind == UVM_FILE) {", HOST_UVM),
    ("guard-present-access", U, "if (!r->prot || (r->flags & UVM_F_GUARDPG)) return PT_UNONE;", "if (!r->prot) return PT_UNONE;", HOST_UVM),
    ("ua-no-hook", "kernel/mm/uaccess.c", "(!uaccess_fault || uaccess_fault(pt, page, write) || !usable(pt, page, write))", "1", HOST_UA),
    ("ua-no-recheck", "kernel/mm/uaccess.c", "uaccess_fault(pt, page, write) || !usable(pt, page, write))", "uaccess_fault(pt, page, write))", HOST_UA),
    ("pt-unone-global", "kernel/mm/pgtable.c", "return AF | NG | AP_RO | PXN | UXN | ATTR_NORMAL | SH_INNER;", "return AF | AP_RO | PXN | UXN | ATTR_NORMAL | SH_INNER;", HOST_PGT),
    ("pt-unone-flags", "kernel/mm/pgtable.c", "    if ((flags & PT_UNONE) && (flags & (PT_U | PT_W | PT_X | PT_DEVICE | PT_BLOCKS))) return -1;\n", "", HOST_PGT),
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
    # ---- part b, kernel ----
    ("no-vm-fault", P, "    if ((vector & 3) == 0 && vm_user_fault(p, f)) return;\n", "", BOOT),
    ("no-perm-faults", "kernel/core/vmcall.c", "permission = fsc >= 0x0c && fsc <= 0x0f;", "permission = 0;", BOOT),
    ("no-asid", P, "    uvm_set_asid(&p->vm, p->asid);   /* live from its first switch-in: unmaps invalidate TLBs */\n", "", BOOT),
    ("no-tlbi", U, "    __asm__ volatile(\"dsb ishst\\n tlbi vale1is, %0\"", "    if (0) __asm__ volatile(\"dsb ishst\\n tlbi vale1is, %0\"", BOOT),
    ("view-leak", X, "    if (file) vm_view_free((uint64_t)(uintptr_t)file, page_up(len ? len : 1));", "    (void)file; (void)len;", BOOT),
    ("mmap-wx", "kernel/core/vmcall.c", "    if ((prot & C2O_PROT_WRITE) && (prot & C2O_PROT_EXEC)) return C2O_EINVAL;   /* never W+X */\n", "", BOOT),
    ("mmap-noreplace", "kernel/core/vmcall.c", "            if (flags & C2O_MAP_NOREPLACE) return C2O_EEXIST;\n", "", BOOT),
    ("mmap-fixed-min", "kernel/core/vmcall.c", "if (at % PAGE || at < USER_MIN || at > USER_TOP - size) return C2O_EINVAL;", "if (at % PAGE) return C2O_EINVAL;", BOOT),
    ("mmap-align", "kernel/core/vmcall.c", "#define VM_ALIGN 0x10000ull", "#define VM_ALIGN 0x1000ull", BOOT),
    ("mmap-file-rd", "kernel/core/vmcall.c", "        if (!(file->flags & C2O_O_READ)) return C2O_EBADF;\n", "", BOOT),
    ("pread-moves-off", "kernel/fs/vfs.c", "    long r = v->ops->read(v, off, io, n);\n    UNLOCK();\n    return r;\n}\n\nlong vfs_write", "    long r = v->ops->read(v, off, io, n);\n    if (r > 0) f->off += (uint64_t)r;\n    UNLOCK();\n    return r;\n}\n\nlong vfs_write", BOOT),
    ("vfs-io-no-prefault", "kernel/core/vmcall.c", "            if (uvm_fault(&p->vm, a, to_user ? UVM_WRITE : UVM_READ)) break;   /* the copy stops there too */", "            (void)a;", BOOT),
    ("ua-file-in-vfs", "kernel/core/vmcall.c", "        if (r && r->kind == UVM_FILE) return -1;", "        (void)r;", BOOT),
    ("ua-any-pt", "kernel/core/vmcall.c", "    if (!p || pt != &p->vm.pt) return -1;", "    if (!p || !pt) return -1;", BOOT),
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
