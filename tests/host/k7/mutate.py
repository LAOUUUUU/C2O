#!/usr/bin/env python3
"""K7 mutation checks. Our own code. Runs ON THE BOX inside a scratch copy
(argv[1]), never the live tree or the Mac checkout:
    rsync -a --delete /root/c2o-k7/ /root/c2o-k7-mut/
    ssh BOX 'python3 -u - /root/c2o-k7-mut [ids...]' < tests/host/k7/mutate.py
 each mutant edits one line from a pristine backup,
rebuilds and runs the tests that cover that file, and is restored in
`finally`, at exit and on SIGINT/SIGTERM. Prints CAUGHT / SURVIVED /
NOBUILD / BADMUT per mutant."""
import atexit, os, signal, subprocess, sys

ROOT = sys.argv[1]
os.chdir(ROOT)
ONLY = sys.argv[2:]   # optional mutant ids

T_SHA = "make -f mk/k7.mk build/k7/test_sha512 build/k7/test_ed25519 && build/k7/test_sha512 && build/k7/test_ed25519"
T_ED = "make -f mk/k7.mk build/k7/test_ed25519 && build/k7/test_ed25519"
T_PACK = "make -f mk/k7.mk build/k7/test_c2pack && build/k7/test_c2pack 5000"
T_MOD = ("make -f mk/k7.mk build/k7/test_module build/k7/modlink && build/k7/test_module 5000 && "
         "python3 -I tests/host/k7/lld_oracle.py build")

S, E, G, P, M = ("kernel/lib/crypto/sha512.c", "kernel/lib/crypto/ed25519.c", "kernel/module/c2sig.c",
                 "kernel/module/c2pack.c", "kernel/module/modload.c")
MUTANTS = [
    ("sha-sigma", S, "ror(w[t - 15], 1) ^", "ror(w[t - 15], 2) ^", T_SHA),
    ("sha-pad-edge", S, "if (c->fill > SHA512_BLOCK - 16) {", "if (c->fill >= SHA512_BLOCK - 16) {", T_SHA),
    ("sha-carry-fill", S, "        c->fill += (unsigned)k;", "        c->fill += (unsigned)k + 0;\n        if (n > 200) c->fill = 0;", T_SHA),
    ("ed-no-S-check", E, "    if (!lt32(sig + 32, L_BYTES)) return ED25519_ESCALAR;", "    if (0 && !lt32(sig + 32, L_BYTES)) return ED25519_ESCALAR;", T_ED),
    ("ed-no-small-A", E, "    if (ge_small_order(&A)) return ED25519_ESMALL;", "", T_ED),
    ("ed-no-small-R", E, "    if (ge_small_order(&R)) return ED25519_ESMALL;", "", T_ED),
    ("ed-negzero", E, "    if (fe_iszero(&x) && sign) return -1;", "", T_ED),
    ("ed-noncanon", E, "    if (!lt32(yb, P_BYTES)) return -1;   /* y >= p */", "    if (0 && !lt32(yb, P_BYTES)) return -1;", T_ED),
    ("ed-sign", E, "    if (fe_isodd(&x) != sign) fe_neg(&x, &x);", "    if (fe_isodd(&x) == sign) fe_neg(&x, &x);", T_ED),
    ("ed-cofactor-4", E, "    ge_dbl(&q, &q);\n    return ge_is_identity(&q);", "    return ge_is_identity(&q);", T_ED),
    ("ed-cofactorless", E, "    return ge_small_order(&t) ? ED25519_OK : ED25519_EBAD;", "    return ge_is_identity(&t) ? ED25519_OK : ED25519_EBAD;", T_ED),
    ("ed-no-reduce", E, "        if (geq) {", "        if (geq && 0) {", T_ED),
    ("ed-sub-const", E, "r->v[0] = a->v[0] + 4 * (MASK51 - 18) - b->v[0];", "r->v[0] = a->v[0] + 4 * (MASK51 - 19) - b->v[0];", T_ED),
    ("ed-tobytes-q", E, "    t.v[0] += 19 * q;", "    t.v[0] += 0 * q;", T_ED),
    ("ed-sqrtm1", E, "        fe_mul(&x, &x, &c->sqrtm1);", "", T_ED),
    ("ed-pieces", E, "        if (pieces[i].len) sha512_update(&h, pieces[i].data, pieces[i].len);", "        if (pieces[i].len && i == 0) sha512_update(&h, pieces[i].data, pieces[i].len);", T_ED),
    ("sig-domain", G, 'static const char DOMAIN_INDEX[] = "C2O-SIG-1 index";', 'static const char DOMAIN_INDEX[] = "C2O-SIG-1 pack";', T_PACK),
    ("sig-nul", G, "all[0] = (struct ed25519_piece){ DOMAIN_PACK, sizeof DOMAIN_PACK };", "all[0] = (struct ed25519_piece){ DOMAIN_PACK, sizeof DOMAIN_PACK - 1 };", T_PACK),
    ("sig-keyid", G, "        if (memcmp(id, block + 8, C2SIG_KEYID) != 0) continue;", "", T_PACK),
    ("sig-magic", G, "    if (memcmp(block, MAGIC, sizeof MAGIC) != 0) return C2SIG_EBLOCK;", "    if (0 && memcmp(block, MAGIC, sizeof MAGIC) != 0) return C2SIG_EBLOCK;", T_PACK),
    ("pack-trailing", P, "    if (total < p->len) return C2PACK_EHEADER;   /* bytes after the signature */", "", T_PACK),
    ("pack-gap", P, "    if (!all_zero(h + C2PACK_HEADER + msize, (size_t)(poff - C2PACK_HEADER - msize))) return C2PACK_EHEADER;", "", T_PACK),
    ("pack-reserved", P, "rd32(h + H_FLAGS) || !all_zero(h + H_RESERVED, 20))", "rd32(h + H_FLAGS))", T_PACK),
    ("pack-dotdot", P, "        if (f[start] == '.' && (len == 1 || (len == 2 && f[start + 1] == '.'))) return 0;", "", T_PACK),
    ("pack-dup", P, "            if (paths_clash(e + E_PATH, entry_at(p, j) + E_PATH)) path_err = 1;", "            if (0 && paths_clash(e + E_PATH, entry_at(p, j) + E_PATH)) path_err = 1;", T_PACK),
    ("pack-api", P, "    if ((p->module >= 0) != (p->module_api != 0)) return C2PACK_EMANIFEST;", "", T_PACK),
    ("pack-layout-gap", P, "        if (off != at || size > p->payload_size - off) return C2PACK_ELAYOUT;", "        if (off < at || size > p->payload_size - off) return C2PACK_ELAYOUT;", T_PACK),
    ("pack-padding", P, "    if (!all_zero(p->buf + end, (size_t)pad)) return C2PACK_ELAYOUT;", "    if (0 && !all_zero(p->buf + end, (size_t)pad)) return C2PACK_ELAYOUT;", T_PACK),
    ("pack-case", P, "    while (a[i] && b[i] && lower(a[i]) == lower(b[i])) i++;", "    while (a[i] && b[i] && a[i] == b[i] && lower(0) == 0) i++;", T_PACK),
    ("pack-prefix", P, "    return a[i] == b[i] || (a[i] == 0 && b[i] == '/') || (b[i] == 0 && a[i] == '/');", "    return a[i] == b[i];", T_PACK),
    ("pack-version-dot", P, "(c == '.' && at > 0)", "(c == '.' && at >= 0)", T_PACK),
    ("pack-version-slash", P, "c == '+' || c == '_' || c == '~' || c == '-';", "c == '+' || c == '_' || c == '~' || c == '-' || c == '/';", T_PACK),
    ("pack-checked", P, "    f->data = p->checked[i / 8] >> (i % 8) & 1 ?", "    f->data = 1 ?", T_PACK),
    ("pack-uncheck", P, "    p->checked[i / 8] &= (uint8_t)~bit;", "    (void)0;", T_PACK),
    ("pack-no-manifest", P, "    if (r == C2PACK_OK) r = check_manifest(p);\n    if (r == C2PACK_OK) return C2PACK_OK;", "    if (r == C2PACK_OK && 0) r = check_manifest(p);\n    if (r == C2PACK_OK) return C2PACK_OK;", T_PACK),
    ("mod-veneer-share", M, "            if (rd32(v) == 0x58000050u && rd64(v + 8) != sa) return MOD_ERELOC;", "            if (0 && rd32(v) == 0x58000050u && rd64(v + 8) != sa) return MOD_ERELOC;", T_MOD),
    ("mod-strtab-nul", M, "ss.size == 0 || c->f[ss.off + ss.size - 1])", "ss.size == 0)", T_MOD),
    ("mod-place-cache", M, "    if (i && i == c->cache_i) {", "    if (i && i == c->cache_i + 1) {", T_MOD),
    ("mod-insn-early", M, "#define INSN rd32(place_w)\n    switch (type) {", "#define INSN rd32(place_w)\n    (void)INSN;\n    switch (type) {", T_MOD),
    ("pack-signed-len", P, "        struct ed25519_piece signed_part = { p->buf, C2PACK_HEADER + (size_t)p->manifest_size };",
     "        struct ed25519_piece signed_part = { p->buf, C2PACK_HEADER };", T_PACK),
    ("pack-self-dep", P, "        if (memcmp(d, m + M_NAME, C2PACK_NAME_MAX) == 0) return C2PACK_EMANIFEST;   /* itself */", "", T_PACK),
    ("pack-msize", P, "    if (p->manifest_size != C2PACK_MANIFEST_FIXED + (uint32_t)p->ndeps * C2PACK_DEP +", "    if (p->manifest_size < C2PACK_MANIFEST_FIXED + (uint32_t)p->ndeps * C2PACK_DEP +", T_PACK),
    ("pack-mode", P, "rd16(e + E_MODE) & ~0777u", "rd16(e + E_MODE) & ~07777u", T_PACK),
    ("pack-zero-wipe", P, "    memset(p, 0, sizeof *p);   /* nothing half-checked is left to use */", "", T_PACK),
    ("mod-adr-mask", M, "    return (uint32_t)(x & 3) << 29 | (uint32_t)((x >> 2) & 0x7ffff) << 5;", "    return (uint32_t)(x & 3) << 29 | (uint32_t)(x >> 2) << 5;", T_MOD),
    ("mod-call-range", M, "        if (!fits_signed(x, 28) || (x & 3)) return MOD_ERANGE;", "        if (!fits_signed(x, 29) || (x & 3)) return MOD_ERANGE;", T_MOD),
    ("mod-call-align", M, "        if (!fits_signed(x, 28) || (x & 3)) return MOD_ERANGE;", "        if (!fits_signed(x, 28)) return MOD_ERANGE;", T_MOD),
    ("mod-prel32", M, "        if (!fits_signed(x, 32)) return MOD_ERANGE;", "        if (!fits_signed(x, 33)) return MOD_ERANGE;", T_MOD),
    ("mod-abs32", M, "        if (x < -((int64_t)1 << 31) || x >= ((int64_t)1 << 32)) return MOD_ERANGE;", "        if (x < -((int64_t)1 << 31) || x >= ((int64_t)1 << 33)) return MOD_ERANGE;", T_MOD),
    ("mod-ldst-align", M, "        if (lo & ((1u << scale) - 1)) return MOD_ERANGE;   /* the access can't encode it */", "", T_MOD),
    ("mod-ldst-scale", M, "type == R_LDST64_ABS_LO12_NC ? 3 :", "type == R_LDST64_ABS_LO12_NC ? 2 :", T_MOD),
    ("mod-veneer-addend", M, "            wr64(v + 8, sa);", "            wr64(v + 8, s);", T_MOD),
    ("mod-veneer-ldr", M, "            wr32(v, 0x58000050u);       /* ldr x16, #8 */", "            wr32(v, 0x58000030u);", T_MOD),
    ("mod-place-align", M, "        at = align_up(at, t.align);\n        if (k == i) break;", "        if (k == i) break;", T_MOD),
    ("mod-wx", M, "            ((s.flags & SHF_WRITE) && (s.flags & SHF_EXECINSTR)) || s.align > MOD_MAX_ALIGN ||", "            s.align > MOD_MAX_ALIGN ||", T_MOD),
    ("mod-reloc-bounds", M, "            if (t.type == SHT_NOBITS || !in_file(off, width, t.size)) return MOD_ERELOC;", "            if (t.type == SHT_NOBITS || (0 && !in_file(off, width, t.size))) return MOD_ERELOC;", T_MOD),
    ("mod-api", M, "    if (rd32(d) != MODULE_MAGIC || rd32(d + 4) != MODULE_API_VERSION) return MOD_EDESC;", "    if (rd32(d) != MODULE_MAGIC) return MOD_EDESC;", T_MOD),
    ("mod-imports", M, "        if (rd16(c.syms + k * SYM + 6) == SHN_UNDEF && !find_export(", "        if (0 && !find_export(", T_MOD),
    ("mod-movw-g2", M, "        int checked = (g == 0 || g == 2 || g == 4);", "        int checked = (g == 0 || g == 2);", T_MOD),
    ("mod-tbz", M, "        if (!fits_signed(x, 16) || (x & 3)) return MOD_ERANGE;", "        if (!fits_signed(x, 17) || (x & 3)) return MOD_ERANGE;", T_MOD),
    ("mod-pg-page", M, "        x = (int64_t)((sa & ~0xfffull) - (p & ~0xfffull));", "        x = (int64_t)((sa & ~0xfffull) - p);", T_MOD),
    ("mod-common", M, "        if (shndx == SHN_COMMON) return MOD_ECOMMON;", "", T_MOD),
    ("mod-zero-regions", M, "        if (c.lay.size[r]) memset(mem->write[r], 0, (size_t)c.lay.size[r]);", "", T_MOD),
    ("mod-desc-text", M, "        if (s.type == SHT_NOBITS || place(c, shndx, &r, &off) < 0 || r == MOD_TEXT ||", "        if (s.type == SHT_NOBITS || place(c, shndx, &r, &off) < 0 ||", T_MOD),
    ("mod-layout-match", M, "        if (lay->size[r] != c.lay.size[r] || lay->align[r] != c.lay.align[r]) return MOD_EARG;", "", T_MOD),
]

backups = {}


def restore():
    for path, data in backups.items():
        with open(path, "w") as f:
            f.write(data)


atexit.register(restore)
for sig in (signal.SIGINT, signal.SIGTERM):
    signal.signal(sig, lambda *_: (restore(), sys.exit(1)))

counts = {}
for mid, path, old, new, test in MUTANTS:
    if ONLY and mid not in ONLY:
        continue
    if path not in backups:
        backups[path] = open(path).read()
    src = backups[path]
    if src.count(old) != 1:
        result = "BADMUT"
    else:
        try:
            with open(path, "w") as f:
                f.write(src.replace(old, new))
            build = test.split(" && ")[0]
            b = subprocess.run(build, shell=True, capture_output=True, timeout=300)
            if b.returncode:
                result = "NOBUILD"
            else:
                r = subprocess.run(test, shell=True, capture_output=True, timeout=600)
                result = "CAUGHT" if r.returncode else "SURVIVED"
        except subprocess.TimeoutExpired:
            result = "CAUGHT (timeout)"
        finally:
            with open(path, "w") as f:
                f.write(src)
    counts[result.split()[0]] = counts.get(result.split()[0], 0) + 1
    print("%-20s %s" % (mid, result), flush=True)
restore()
# Rebuild the clean binaries so the copy is left as it was.
subprocess.run("make -f mk/k7.mk build/k7/test_sha512 build/k7/test_ed25519 build/k7/test_c2pack build/k7/test_module build/k7/modlink",
               shell=True, capture_output=True)
print("summary: " + ", ".join("%s %d" % kv for kv in sorted(counts.items())), flush=True)
