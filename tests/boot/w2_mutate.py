#!/usr/bin/env python3
"""W2 mutation checks (DLLs and the ntdll loader). Our own code. Run in a
scratch copy, never the worktree, with nothing else heavy running:
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && nice -n 15 python3 -u tests/boot/w2_mutate.py SCRATCH [ids...]
Each mutant edits one spot from a pristine backup. Host mutants rebuild and
run the host test that covers the file (pe.c: test_pe and test_ntvm;
nt_vm.c: test_ntvm; ldr_core.c: test_ldr); boot mutants (ldr.c,
nt_module.c) rebuild the image and run the Windows boot cases. Files are
restored in finally, at exit and on signals. A mutant is caught when its
tests fail."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
def host(t): return f"rm -f build/host/test_{t} && nice -n 10 make build/host/test_{t} >/dev/null 2>&1 && build/host/test_{t}"
PEH = host("pe") + " && " + host("ntvm")
VMH = host("ntvm")
LDH = host("ldr")
BOOT = "ONLY='^win' nice -n 10 sh tests/boot/run.sh build/c2o.img"
PE, VM, LC = "packs/windows/common/pe.c", "packs/windows/nt/nt_vm.c", "packs/windows/ntdll/ldr_core.c"
LD, NM = "packs/windows/ntdll/ldr.c", "packs/windows/nt/nt_module.c"
MUT = [
    # ---- pe.c (W2 parts) ----
    ("head-avail", PE, "if ((uint64_t)pe + 4 + COFF_SIZE + OPT_FIXED > avail) return PE_ESHORT;", "if ((uint64_t)pe + 4 + COFF_SIZE + OPT_FIXED > len) return PE_ESHORT;", PEH),
    ("head-table", PE, "if (table_end > avail) return PE_ESHORT;", "if (table_end > len) return PE_ESHORT;", PEH),
    ("head-hdr", PE, "|| hdr > avail) return PE_EHEADER;", "|| hdr > len) return PE_EHEADER;", PEH),
    ("head-raw", PE, "if ((uint64_t)raw_off + copy > len) return PE_ESECTION;", "if ((uint64_t)raw_off + copy > avail) return PE_ESECTION;", PEH),
    ("iter-len", PE, "if (len != d->size || (uint64_t)d->rva + d->size > img->size_of_image) return PE_ERELOC;", "if ((uint64_t)d->rva + d->size > img->size_of_image) return PE_ERELOC;", PEH),
    ("iter-type", PE, "            if (type != REL_DIR64 || target + 8 > img->size_of_image) return PE_ERELOC;", "            if (target + 8 > img->size_of_image) return PE_ERELOC;", PEH),
    ("iter-range", PE, "            if (type != REL_DIR64 || target + 8 > img->size_of_image) return PE_ERELOC;", "            if (type != REL_DIR64) return PE_ERELOC;", PEH),
    ("iter-self", PE, "            if (target + 8 > d->rva && target < (uint64_t)d->rva + d->size) return PE_ERELOC;", "            (void)0;", PEH),
    ("iter-bsize", PE, "        if (bsize < 8 || (bsize & 3) || bsize > len - at) return PE_ERELOC;\n        for (uint64_t e = at + 8; e < at + bsize; e += 2) {\n            uint16_t ent = rd16(t + e);", "        if (bsize < 8 || bsize > len - at) return PE_ERELOC;\n        for (uint64_t e = at + 8; e < at + bsize; e += 2) {\n            uint16_t ent = rd16(t + e);", PEH),
    ("iter-skip-abs", PE, "        if (ent >> 12 == REL_DIR64) {", "        if (ent >> 12 != REL_ABSOLUTE - 1) {", PEH),
    ("movable-stripped", PE, "    if (img->characteristics & PE_FILE_RELOCS_STRIPPED) return 0;\n", "", PEH),
    ("movable-dynbase", PE, "return img->dir[PE_DIR_BASERELOC].size || (img->dll_characteristics & PE_DLLCHAR_DYNAMIC_BASE);", "return img->dir[PE_DIR_BASERELOC].size != 0;", PEH),
    ("tls-align15", PE, "    if (an == 0xf) return PE_ETLS;\n", "", PEH),
    # ---- nt_vm.c: memory calls ----
    ("prot-ewc", VM, "    default: return NT_ST_INVALID_PAGE_PROTECTION;\n    }\n    *guard", "    default: *prot = C2O_PROT_READ | C2O_PROT_WRITE; break;\n    }\n    *guard", VMH),
    ("prot-guard-noaccess", VM, "if (*guard && !*prot) return NT_ST_INVALID_PAGE_PROTECTION;", "(void)0;", VMH),
    ("prot-mods", VM, "if (mods & ~(NT_PAGE_GUARD | NT_PAGE_NOCACHE | NT_PAGE_WRITECOMBINE)) return NT_ST_INVALID_PAGE_PROTECTION;", "(void)0;", VMH),
    ("page-x", VM, "if (prot & C2O_PROT_EXEC) p = (prot & C2O_PROT_READ) ? NT_PAGE_EXECUTE_READ : NT_PAGE_EXECUTE;", "if (prot & C2O_PROT_EXEC) p = NT_PAGE_EXECUTE;", VMH),
    ("alloc-zerobits", VM, "    if (zero_bits) return NT_ST_INVALID_PARAMETER_N(3);\n", "", VMH),
    ("alloc-type", VM, "|| (type & ~(NT_MEM_COMMIT | NT_MEM_RESERVE | NT_MEM_TOP_DOWN)))", ")", VMH),
    ("alloc-gran", VM, "uint64_t start = b & ~(GRAN - 1), len = page_up(b + s) - start;", "uint64_t start = b & ~(PG - 1), len = page_up(b + s) - start;", VMH),
    ("alloc-noreplace", VM, "C2O_MAP_RESERVE | (b ? C2O_MAP_NOREPLACE : 0)", "C2O_MAP_RESERVE | (b ? C2O_MAP_FIXED : 0)", VMH),
    ("alloc-undo", VM, "         o->map((uint64_t)at, len, prot, C2O_MAP_FIXED | C2O_MAP_ANON | (guard ? C2O_MAP_GUARD : 0), -1, 0) < 0) ||\n        nt_vm_add(o, vm, (uint64_t)at, len, NT_MEM_PRIVATE, protect, 0)) {\n        o->unmap((uint64_t)at, len);", "         o->map((uint64_t)at, len, prot, C2O_MAP_FIXED | C2O_MAP_ANON | (guard ? C2O_MAP_GUARD : 0), -1, 0) < 0) ||\n        nt_vm_add(o, vm, (uint64_t)at, len, NT_MEM_PRIVATE, protect, 0)) {\n        (void)0;", VMH),
    ("commit-outside", VM, "if (!a || a->type != NT_MEM_PRIVATE || end > a->base + a->size) return NT_ST_CONFLICTING_ADDRESSES;", "if (!a || a->type != NT_MEM_PRIVATE) return NT_ST_CONFLICTING_ADDRESSES;", VMH),
    ("commit-overwrites", VM, "        if (in.kind == C2O_VM_RESERVED) n++;", "        if (in.kind == C2O_VM_RESERVED || in.kind == C2O_VM_ANON) n++;", VMH),
    ("commit-undo", VM, "            o->map(piece[2 * i], piece[2 * i + 1] - piece[2 * i], 0, C2O_MAP_FIXED | C2O_MAP_RESERVE, -1, 0);", "            (void)0;", VMH),
    ("release-base", VM, "        if (b != a->base) return NT_ST_FREE_VM_NOT_AT_BASE;", "        b = a->base;", VMH),
    ("release-size", VM, "        if (s) return NT_ST_INVALID_PARAMETER_N(3);", "        (void)s;", VMH),
    ("release-list", VM, "        nt_vm_remove(vm, ab);\n        *base = ab;", "        *base = ab;", VMH),
    ("free-image", VM, "    if (a->type != NT_MEM_PRIVATE) return NT_ST_INVALID_PARAMETER_N(2);   /* images: NtUnmapViewOfSection */", "    (void)0;", VMH),
    ("decommit-end", VM, "    if (end > a->base + a->size) return NT_ST_MEMORY_NOT_ALLOCATED;", "    (void)0;", VMH),
    ("decommit-zero", VM, "        end = a->base + a->size;\n    }", "        end = page_up(b + 1);\n    }", VMH),
    ("protect-committed", VM, "        if (in.kind != C2O_VM_ANON && in.kind != C2O_VM_FILE) return NT_ST_NOT_COMMITTED;\n        if (va == start) first = in;", "        if (va == start) first = in;", VMH),
    ("protect-one-alloc", VM, "    if (a ? end > a->base + a->size : (next < vm->n && vm->a[next].base < end)) return NT_ST_CONFLICTING_ADDRESSES;", "    (void)a; (void)next;", VMH),
    ("protect-old", VM, "    *oldprot = nt_vm_page(first.prot, (int)first.guard);", "    *oldprot = newprot;", VMH),
    ("protect-guard", VM, "    if (guard) return NT_ST_NOT_SUPPORTED;", "    (void)guard;", VMH),
    ("query-clip", VM, "        end = min64(end, a->base + a->size);", "        (void)0;", VMH),
    ("query-next", VM, "        if (i < vm->n) end = min64(end, vm->a[i].base);", "        (void)i;", VMH),
    ("query-state", VM, "    out->state = committed ? NT_MEM_COMMIT : NT_MEM_RESERVE;", "    out->state = NT_MEM_COMMIT;", VMH),
    ("list-overlap", VM, "    if (i && vm->a[i - 1].base + vm->a[i - 1].size > base) return -1;\n", "", VMH),
    ("list-find", VM, "    return va - a->base < a->size ? a : 0;", "    return a;", VMH),
    # ---- nt_vm.c: map image ----
    ("map-dll-only", VM, "if (!st && (pe_parse_head(head, headn, f->size, pe) || !(pe->characteristics & PE_FILE_DLL)))", "if (!st && pe_parse_head(head, headn, f->size, pe))", VMH),
    ("map-movable", VM, "        if (!movable) return NT_ST_CONFLICTING_ADDRESSES;", "        (void)movable;", VMH),
    ("map-gran", VM, "        if ((uint64_t)r & (GRAN - 1)) {\n            o->unmap((uint64_t)r, size);\n            return NT_ST_NO_MEMORY;", "        if (0) {\n            o->unmap((uint64_t)r, size);\n            return NT_ST_NO_MEMORY;", VMH),
    ("map-noreloc", VM, "    if (at != pe->image_base && d->size) {", "    if (0 && d->size) {", VMH),
    ("map-delta", VM, "        uint64_t delta = at - pe->image_base;", "        uint64_t delta = at - pe->image_base + 0;\n        delta = 0;", VMH),
    ("map-imagebase", VM, "        if (o->copy_to_user(at + lfanew + 4 + 20 + 24, nb, 8)) return NT_ST_INVALID_IMAGE_FORMAT;", "        (void)nb;", VMH),
    ("map-protect-sections", VM, "        if (prot != C2O_PROT_READ && o->protect(at + s->rva, page_up(s->vsize), prot)) return NT_ST_INVALID_IMAGE_FORMAT;", "        (void)prot;", VMH),
    ("map-headers-ro", VM, "    if (o->protect(at, size, C2O_PROT_READ)) return NT_ST_NO_MEMORY;", "    (void)0;", VMH),
    ("map-raw", VM, "        if (pe->sec[i].raw_size && f->read(f->ctx, pe->sec[i].raw_off, at + pe->sec[i].rva, pe->sec[i].raw_size))", "        if (i && pe->sec[i].raw_size && f->read(f->ctx, pe->sec[i].raw_off, at + pe->sec[i].rva, pe->sec[i].raw_size))", VMH),
    ("map-cleanup", VM, "    if (st && reserved) o->unmap(at, pe->size_of_image);", "    (void)reserved;", VMH),
    ("map-scratch", VM, "            o->unmap((uint64_t)tmp, PE_PAGE);", "            (void)0;", VMH),
    ("unmap-pinned", VM, "if (!a || a->base != base || a->type != NT_MEM_IMAGE || a->pinned) return NT_ST_NOT_MAPPED_VIEW;", "if (!a || a->base != base || a->type != NT_MEM_IMAGE) return NT_ST_NOT_MAPPED_VIEW;", VMH),
    ("unmap-base", VM, "if (!a || a->base != base || a->type != NT_MEM_IMAGE || a->pinned) return NT_ST_NOT_MAPPED_VIEW;", "if (!a || a->type != NT_MEM_IMAGE || a->pinned) return NT_ST_NOT_MAPPED_VIEW;", VMH),
    # ---- ldr_core.c ----
    ("name-trailing-dot", LC, "    if (name[n - 1] == '.') keep = n - 1;      /* \"x.\" : no extension */", "    (void)0;", LDH),
    ("name-dot-in-dir", LC, "    for (const char *p = base; *p; p++) dot |= *p == '.';", "    for (const char *p = name; *p; p++) dot |= *p == '.';", LDH),
    ("name-eq-case", LC, "    while (*a && lower(*a) == lower(*b)) { a++; b++; }\n    return lower(*a) == lower(*b);", "    while (*a && *a == *b) { a++; b++; }\n    return *a == *b;", LDH),
    ("utf8-pair", LC, "        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000) {", "        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) {", LDH),
    ("utf16-overlong", LC, "if (j <= need || c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;", "if (j <= need || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = 0xfffd;", LDH),
    ("apiset-minor", LC, "    if (digits) key[dash - 1] = 0;", "    (void)digits;", LDH),
    ("apiset-dll", LC, "if (n > 4 && key[n - 4] == '.' && key[n - 3] == 'd' && key[n - 2] == 'l' && key[n - 1] == 'l') key[n -= 4] = 0;", "(void)0;", LDH),
    ("apiset-exact", LC, "        if (!*a && !*b) return apisets[i].host;", "        if (!*a) return apisets[i].host;", LDH),
    ("fwd-path", LC, "    if (ldr_has_dir(part) || ldr_dll_name(part, 0, dll, cap) < 0) return -1;", "    if (ldr_dll_name(part, 0, dll, cap) < 0) return -1;", LDH),
    ("fwd-ord-max", LC, "            if (v > 0xffff) return -1;", "            (void)0;", LDH),
    ("fwd-hops", LC, "    for (int hop = 0; hop <= LDR_FORWARD_MAX; hop++) {", "    for (int hop = 0; hop <= 100000; hop++) {", LDH),
    ("resolve-ordinal-status", LC, "            return by_name ? LDR_ENTRYPOINT_NOT_FOUND : LDR_ORDINAL_NOT_FOUND;\n        }\n        if (!e.forwarder) {", "            return LDR_ENTRYPOINT_NOT_FOUND;\n        }\n        if (!e.forwarder) {", LDH),
    ("resolve-base", LC, "            *va = v->base + e.rva;", "            *va = e.rva;", LDH),
    ("resolve-next-name", LC, "        by_name = fs != 0;", "        by_name = 1;", LDH),
    ("bind-ndesc", LC, "        int r = i < ndesc ? pe_import_dll(view, size, pe, i, &dll) : PE_END;", "        int r = pe_import_dll(view, size, pe, i, &dll);", LDH),
    ("bind-slots", LC, "        if (r || (sym.name && copy_name(symname, sizeof symname, sym.name)) || ++slots > LDR_MAX_SLOTS) {", "        if (r || (sym.name && copy_name(symname, sizeof symname, sym.name))) {", LDH),
    ("bind-ordinal", LC, "sym.name ? 0 : sym.hint, &va, what);", "0, &va, what);", LDH),
    ("delay-desc-align", LC, "(desc_rva - d->rva) % 32) return -1;", "0) return -1;", LDH),
    ("delay-terminator", LC, "    for (uint32_t k = 0; k <= idx; k++)\n        if (pe_import_sym(view, pe->size_of_image, &out->dll, k, &out->sym) != PE_OK) return -1;", "    if (pe_import_sym(view, pe->size_of_image, &out->dll, idx, &out->sym) != PE_OK) return -1;", LDH),
    # ---- ldr.c and nt_module.c (boot) ----
    ("ldr-deps-first", LD, "    for (uint32_t i = 0; i < m->ndeps; i++) {\n        uint32_t st = init_tree(op, m->deps[i]);\n        if (st) return st;\n    }\n    if (m->state != M_BOUND) return LDR_SUCCESS;", "    if (m->state == M_BOUND) { m->mark = 0; }\n    for (uint32_t i = 0; 0 && i < m->ndeps; i++) {\n        uint32_t st = init_tree(op, m->deps[i]);\n        if (st) return st;\n    }\n    if (m->state != M_BOUND) return LDR_SUCCESS;", BOOT),
    ("ldr-reserved", LD, "    void *reserved = op->is_static ? (void *)1 : 0;", "    void *reserved = 0;", BOOT),
    ("ldr-refs", LD, "    if (!st) { m->refs++; m->explicit_refs++; }", "    if (!st) { m->explicit_refs++; }", BOOT),
    ("ldr-explicit", LD, "    if (m && m->explicit_refs) {\n        m->explicit_refs--;", "    if (m) {\n        m->explicit_refs--;", BOOT),
    ("ldr-release-deps", LD, "    for (uint32_t i = 0; i < m->ndeps; i++) release(m->deps[i]);", "    (void)0;", BOOT),
    ("ldr-close-page", LD, "    close_page();\n    if (!st) m->state = M_BOUND;", "    if (!st) m->state = M_BOUND;", BOOT),
    ("ldr-rollback", LD, "    if (st) rollback(op);", "    if (st && 0) rollback(op);", BOOT),
    ("ldr-fail-detach", LD, "        if (op->inited[i]->new_in == op) detach(op->inited[i], 0);", "        (void)0;", BOOT),
    ("ldr-shutdown", LD, "    shutdown();\n    die(status);", "    if (status == 0x12345) shutdown();\n    die(status);", BOOT),
    ("ldr-tls-index", LD, "            if (write_image(m->e.dll_base + t.index_rva, &ix, 4)) {", "            if (0 && write_image(m->e.dll_base + t.index_rva, &ix, 4)) {", BOOT),
    ("ldr-lower-retry", LD, "        if (pass && seq(file, lfile)) break;", "        if (pass) break;", BOOT),
    ("ldr-user-dirs", LD, "            if (fl & (SEARCH_USER_DIRS | SEARCH_DEFAULT_DIRS))", "            if (fl & SEARCH_DEFAULT_DIRS)", BOOT),
    ("ldr-delay-handle", LD, "                if (write_image((uint64_t)(uintptr_t)hslot, &h, 8)) st = LDR_INVALID_IMAGE_FORMAT;", "                (void)h;", BOOT),
    ("ldr-nest-outer", LD, "    cur_op = op->outer;\n}", "    cur_op = 0;\n}", BOOT),
    ("ldr-nest-owner", LD, "        if (m->new_in == op) {                /* its edges to older modules go with it */", "        if (m->new_in) {                      /* its edges to older modules go with it */", BOOT),
    ("mod-out-check", NM, "    if (S->copy_to_user(ob, &zero, 8) || S->copy_to_user(os, &zero, 8)) return NT_ST_ACCESS_VIOLATION;", "    (void)zero;", BOOT),
    ("mod-handle", NM, "    if (f->x[0] != NT_CURRENT_PROCESS) return NT_ST_INVALID_HANDLE;", "    (void)0;", BOOT),
    ("mod-fixup-imagebase", NM, "        if (S->exec_write(x, base + lfanew + 4 + 20 + 24, &base, 8)) r = C2O_ENOEXEC;", "        (void)lfanew;", BOOT),
    ("mod-fixup-slide", NM, "        v += slide;", "        v += 0;", BOOT),
    ("mod-vm-pinned", NM, "nt_vm_add(&kops, &pd->vm, elo, ehi - elo, NT_MEM_IMAGE, NT_PAGE_EXECUTE_WRITECOPY, 1) ||", "0 ||", BOOT),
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
            if test is BOOT and subprocess.run("nice -n 10 make -j3 build/c2o.img", shell=True, capture_output=True,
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
