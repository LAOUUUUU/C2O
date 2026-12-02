#!/usr/bin/env python3
"""Mutation checks for the panic QR code. Our own code. Run in a scratch
copy, never the worktree (one heavy job on the machine at a time):
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && python3 -u tests/boot/panic_mutate.py SCRATCH [host|boot] [ids...]
Each mutant edits one spot from a pristine backup; host mutants rebuild and
run the host test named with them, boot mutants rebuild the kernel and run
the panic-qr boot cases. A mutant the tests don't notice "survives".
Files are restored in finally, at exit and on signals."""
import atexit, os, signal, subprocess, sys, time

ROOT = sys.argv[1]
KIND = sys.argv[2] if len(sys.argv) > 2 and sys.argv[2] in ("host", "boot") else None
ONLY = sys.argv[3:] if KIND else sys.argv[2:]
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
BOOT = ("nice -n 10 make -j3 all >/dev/null 2>&1 && ONLY='^panic-qr' "
        "nice -n 10 sh tests/boot/run.sh build/c2o.img")
Q, D, PP, KL = "kernel/lib/qr.c", "kernel/lib/deflate.c", "kernel/lib/panic_payload.c", "kernel/core/klog.c"
C, PQ = "kernel/core/console.c", "kernel/core/panic_qr.c"

# (id, kind or host test, file, old, new)
MUT = [
    # QR encoder
    ("rs-roots-from-1", "test_qr", Q, "    uint8_t root = 1;\n", "    uint8_t root = 2;\n"),
    ("gf-poly", "test_qr", Q, "((a & 0x80) ? 0x1d : 0)", "((a & 0x80) ? 0x1b : 0)"),
    ("n1-off-by-one", "test_qr", Q, "            if (run >= 5) p += 3 + (run - 5);", "            if (run >= 5) p += 3 + (run - 4);"),
    ("n1-threshold", "test_qr", Q, "            if (run >= 5) p += 3 + (run - 5);", "            if (run >= 6) p += 3 + (run - 5);"),
    ("n1-last-run", "test_qr", Q, "    if (run >= 5) p += 3 + (run - 5);\n    return p;", "    return p;"),
    ("n2-points", "test_qr", Q, "                p += 3;", "                p += 2;"),
    ("n3-pattern", "test_qr", Q, "window == 0x5d0 || window == 0x05d", "window == 0x5d0"),
    ("n3-points", "test_qr", Q, "p += 40;", "p += 39;"),
    ("n4-rounding", "test_qr", Q, "return p + 10 * (dev / total);", "return p + 10 * ((dev + total - 1) / total);"),
    ("mask-tie", "test_qr", Q, "if (best < 0 || p < best) { best = p; mask = k; }", "if (best < 0 || p <= best) { best = p; mask = k; }"),
    ("format-xor", "test_qr", Q, "^ 0x5412;", "^ 0x5413;"),
    ("format-ecc-bits", "test_qr", Q, "(ecc == QR_ECC_L ? 1 : 0) << 3", "(ecc == QR_ECC_L ? 0 : 1) << 3"),
    ("version-bch", "test_qr", Q, "* 0x1f25);", "* 0x1f24);"),
    ("align-v32", "test_qr", Q, "v == 32 ? 26 :", "v == 32 ? 28 :"),
    ("long-blocks-first", "test_qr", Q, "int len = short_len + (b >= nshort);", "int len = short_len + (b < nb - nshort);"),
    ("count-bits-byte", "test_qr", Q, "byt[3] = { 8, 16, 16 }", "byt[3] = { 8, 14, 16 }"),
    ("alnum-order", "test_qr", Q, '" $%*+-./:"', '" $%*+-/.:"'),
    ("pad-order", "test_qr", Q, "for (int pad = 0xec;", "for (int pad = 0x11;"),
    ("terminator", "test_qr", Q, "capacity - bitpos : 4;", "capacity - bitpos : 3;"),
    ("dark-module", "test_qr", Q, "fset(m, size, 8, size - 8, 1);", "fset(m, size, 8, size - 8, 0);"),
    ("skip-timing-col", "test_qr", Q, "if (right == 6) right = 5;", "if (right == 6) right = 6;"),
    ("ec-table", "test_qr", Q, "28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },",
     "28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 28 },"),
    # deflate
    ("dist-base", "test_deflate", D, "16385, 24577 };", "16385, 24576 };"),
    ("len-extra", "test_deflate", D, "3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };", "3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 4, 0 };"),
    ("cl-order", "test_deflate", D, "{ 16, 17, 18, 0, 8, 7,", "{ 16, 17, 18, 0, 7, 8,"),
    ("canonical-count0", "test_deflate", D, "    count[0] = 0;\n", ""),
    ("stale-286", "test_deflate", D, "    l_ll[286] = l_ll[287] = 0;", "    (void)0;"),
    ("adler-mod", "test_deflate", D, "a = (a + p[i]) % 65521;", "a = (a + p[i]) % 65520;"),
    ("zlib-flg", "test_deflate", D, "    put_byte(0x01);", "    put_byte(0x00);"),
    ("rle-18-min", "test_deflate", D, "if (r >= 11) { cl_syms[ncl] = 18;", "if (r >= 10) { cl_syms[ncl] = 18;"),
    ("huff-limit", "test_deflate", D, "        if (worst <= maxbits) return;", "        if (worst <= maxbits + 1) return;"),
    ("one-symbol", "test_deflate", D, "    if (used == 1) {", "    if (0) {"),
    ("len-258-as-284", "test_deflate", D, "    while (len_base[i] > len) i--;\n    return i;\n}\nstatic int dist_code",
     "    if (len == 258) return 27;\n    while (len_base[i] > len) i--;\n    return i;\n}\nstatic int dist_code"),
    ("cl-limit-8", "test_deflate", D, "#define CL_MAX_BITS 7 ", "#define CL_MAX_BITS 8 "),
    ("ll-limit-16", "test_deflate", D, "#define LL_MAX_BITS 15 ", "#define LL_MAX_BITS 16 "),
    ("no-cap-check", "test_deflate", D, "    return ofull ? -1 : (long)opos;", "    return (long)opos;"),
    # payload
    ("digits-rule", "test_panic", PP, "return r <= 3 ? 1 : r <= 6", "return r <= 4 ? 1 : r <= 6"),
    ("digits-group", "test_panic", PP, "int nd = take == 13 ? 4 : digits_for_bits(take);", "int nd = take == 13 ? 4 : 4;"),
    ("line-start", "test_panic", PP, "r->log[at - 1] != '\\n'", "r->log[at] != '\\n'"),
    ("flags-whole", "test_panic", PP, "(from > 0 || !r->log_whole)", "(from > 0 || r->log_whole)"),
    ("search-step", "test_panic", PP, "        else lo = mid + 1;", "        else lo = mid + 2;"),
    ("frame-endian", "test_panic", PP, "(uint8_t)(r->frame[i] >> (8 * b));", "(uint8_t)(r->frame[i] >> (8 * (7 - b)));"),
    ("msg-cap", "test_panic", PP, "if (msg_len > PANIC_MSG_MAX) { msg_len = PANIC_MSG_MAX;", "if (msg_len > PANIC_MSG_MAX + 8) { msg_len = PANIC_MSG_MAX + 8;"),
    ("render-blocks", "test_panic", PP, "top && bot ? \"\\xe2\\x96\\x88\"", "top || bot ? \"\\xe2\\x96\\x88\""),
    ("quiet-3", "test_panic", "kernel/include/panic_payload.h", "#define PANIC_QR_QUIET 4", "#define PANIC_QR_QUIET 3"),
    ("flags-no-loglen", "test_panic", PP, "return flags | ((r->log_len && (from > 0", "return flags | (((from > 0"),
    ("msg-cut-ignored", "test_panic", PP, "unsigned flags = rr.msg_cut ? PF_MSG_CUT : 0;", "unsigned flags = 0;"),
    ("render-plain", "test_panic", PP, "            if (!colour) { top = !top; bot = !bot; }", "            (void)0;"),
    # log ring
    ("klog-drop", "test_klog", KL, "drop = after - KLOG_SIZE - start;", "drop = after - KLOG_SIZE - start - 1;"),
    ("klog-whole", "test_klog", KL, "*whole = start == 0 && drop == 0;", "*whole = start == 0;"),
    ("klog-clamp", "test_klog", KL, "    if (end > now) end = now;\n", "    (void)now;\n"),
    # kernel glue: boot cases
    ("lock-in-panic-path", "boot", C, "static void raw_out(char c) { sink(0, c); }",
     "static void raw_out(char c) {\n    uint64_t f = spin_lock_irqsave(&out_lock);\n    sink(0, c);\n    spin_unlock_irqrestore(&out_lock, f);\n}"),
    ("no-nested-guard", "boot", PQ, "    if (busy) {", "    if (0) {"),
    ("no-log-mark", "boot", C, "    panic_qr_mark();                      /* the QR code's log ends here */", "    (void)0;"),
    ("kprintf-not-logged", "boot", C, "        n = kvfmt(sink_log, 0, fmt, ap);\n        spin_unlock", "        n = kvfmt(sink, 0, fmt, ap);\n        spin_unlock"),
    ("off-ignored", "boot", PQ, 'if (is(v, vn, "0") || is(v, vn, "off")) enabled = 0;', 'if (is(v, vn, "off")) enabled = 0;'),
    ("msg-cut-not-passed", "boot", C, "panic_qr_emit(panic_msg, (size_t)n, cut, 0, 0, raw_out);", "panic_qr_emit(panic_msg, (size_t)n, 0, 0, 0, raw_out);"),
    ("plain-ignored", "boot", PQ, 'else if (is(v, vn, "plain")) { enabled = 1; colour = 0; }', 'else if (is(v, vn, "plain")) { enabled = 1; }'),
    ("fault-no-frame", "boot", PQ, "    rep.has_fault = f != 0;", "    rep.has_fault = 0;"),
]

def write(path, text):
    """Write and stamp the file 2 s ahead: make 3.81 (macOS) keeps 1-second
    times, so a mutant written in the second of the last build would
    otherwise not be rebuilt and the old binary would be tested."""
    open(path, "w").write(text)
    t = time.time() + 2
    os.utime(path, (t, t))

backups = {}
def restore():
    for p, d in backups.items():
        write(p, d)
atexit.register(restore)
for sg in (signal.SIGINT, signal.SIGTERM):
    signal.signal(sg, lambda *_: (restore(), sys.exit(1)))

counts = {}
for mid, kind, path, old, new in MUT:
    if ONLY and mid not in ONLY:
        continue
    if KIND and (kind == "boot") != (KIND == "boot"):
        continue
    backups.setdefault(path, open(path).read())
    src = backups[path]
    if src.count(old) != 1:
        res = f"BADMUT ({src.count(old)} matches)"
    else:
        try:
            write(path, src.replace(old, new))
            if kind == "boot":
                r = subprocess.run(BOOT, shell=True, capture_output=True, env=env, timeout=1200)
                out = r.stdout.decode(errors="replace")
                res = "CAUGHT" if r.returncode else "SURVIVED"
                if "boot tests: 0 cases" in out:
                    res = "NOBUILD"
            else:
                b = subprocess.run(f"nice -n 10 make build/host/{kind}", shell=True, capture_output=True,
                                   env=env, timeout=900)
                if b.returncode:
                    res = "NOBUILD"
                else:
                    r = subprocess.run(f"nice -n 10 build/host/{kind}", shell=True, capture_output=True,
                                       env=env, timeout=900)
                    res = "CAUGHT" if r.returncode else "SURVIVED"
        except subprocess.TimeoutExpired:
            res = "CAUGHT (timeout)"
        finally:
            write(path, src)
    counts[res.split()[0]] = counts.get(res.split()[0], 0) + 1
    print(f"{res:10} {mid} ({kind})", flush=True)
print("totals:", counts)
