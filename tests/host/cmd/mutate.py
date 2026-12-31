#!/usr/bin/env python3
"""Mutation checks of c2o-cmd (the parser, the cleaning, the errors) and of
the links in the startup archive (decision 038). Each mutant changes one
place in the code, builds the host test that covers it and wants that test
to fail. Only in a scratch copy: it refuses to run in a git checkout.

  mutate.py [FIRST [COUNT]]     all of them, or some (for short turns)

The copy needs kernel/include, kernel/fs, kernel/lib, kernel/mm,
kernel/core/cred.c, user/lib/cmd, user/c2o, user/nets.h, tests/host, tools/mkinitfs.py and
build/initfs.img. Our own code."""
import os
import subprocess
import sys

CMD = "user/lib/cmd/"
T = "tests/host/cmd/"
# file, what, instead, test
M = [
    # the parser
    (CMD + "parse.c", "if (i == n && n == argc)", "if (i == n)", "cmd_parse"),
    (CMD + "parse.c", "return n && k == n && !w[n];", "return n && k == n;", "cmd_parse"),
    (CMD + "parse.c", "return !*a && *b == ' ';", "return !*a;", "cmd_parse"),
    (CMD + "parse.c", "if (up[j] + 1 < v) v = up[j] + 1;", "", "cmd_parse"),
    (CMD + "parse.c", "if (now[j - 1] + 1 < v) v = now[j - 1] + 1;", "", "cmd_parse"),
    (CMD + "parse.c", "&& up2[j - 2] + 1 < v) v", "&& up2[j - 2] + 9 < v) v", "cmd_parse"),
    (CMD + "parse.c", "if (m > NEAR_MAX || n > NEAR_MAX) return 99;", "if (n > NEAR_MAX) return 99;", "cmd_parse"),
    (CMD + "parse.c", "m < 3 ? 0 : m < 5 ? 1 : 2", "3", "cmd_parse"),
    (CMD + "parse.c", "return m > 1 && k == m ? 1 : 99;", "return 99;", "cmd_parse"),
    (CMD + "parse.c", "d = 2 * d + !here;", "d = 2 * d + here;", "cmd_parse"),
    (CMD + "parse.c", "if (e < d) d = e, here = 0;", "", "cmd_parse"),
    (CMD + "parse.c", "i < argc && !c_same(argv[i], \"--\")", "i < argc", "cmd_parse"),
    (CMD + "parse.c", "return !*name && (!*a || *a == '=') ? a : 0;", "return !*name ? a : 0;", "cmd_parse"),
    (CMD + "parse.c", "a[1] == letter && !a[2]);", "a[1] == letter);", "cmd_parse"),
    (CMD + "parse.c", "if ((c->opts & CMD_ASKS) && is_flag", "if (is_flag", "cmd_parse"),
    (CMD + "parse.c", "if (((c->opts & CMD_JSON) && is_flag", "if ((is_flag", "cmd_parse"),
    (CMD + "parse.c", "else if (++*i < argc) v = argv[*i];", "else if (++*i <= argc) v = argv[*i];", "cmd_parse"),
    (CMD + "parse.c", "&& r->val[k] >= f->min) return 0;", ") return 0;", "cmd_parse"),
    (CMD + "parse.c", "return v && *v ? cmd_fail", "return 0 ? cmd_fail", "cmd_parse"),
    (CMD + "parse.c", "if (!(r->c->opts & CMD_PATHS)) return 0;", "return 0;", "cmd_parse"),
    (CMD + "parse.c", "if (!r->c->max) return 1;", "if (!r->c->max) return 0;", "cmd_parse"),
    (CMD + "parse.c", "if (r->argc == r->c->max) return", "if (r->argc > r->c->max) return", "cmd_parse"),
    (CMD + "parse.c", "if (r->argc < r->c->min) return", "if (0) return", "cmd_parse"),
    (CMD + "parse.c", "if (!plain && c_same(a, \"--\"))", "if (c_same(a, \"---\"))", "cmd_parse"),
    (CMD + "parse.c", "if (!plain && stray(r, a))", "if (stray(r, a))", "cmd_parse"),
    (CMD + "parse.c", "a[0] == '-' && a[1])", "a[0] == '-')", "cmd_parse"),
    (CMD + "parse.c", "if (argc == 2 && c_same(argv[1], \"--help\"))", "if (argc >= 2 && c_same(argv[1], \"--help\"))", "cmd_parse"),
    (CMD + "parse.c", "if (*p == '/') as = p + 1;", ";", "cmd_parse"),
    (CMD + "parse.c", "if (!c->run_old || !word_is", "if (!c->old || !word_is", "cmd_parse"),
    (CMD + "parse.c", "cmd_to(o, 1);\n    cmd_flush(o);\n    if", "if", "cmd_parse"),
    # errors and the question
    (CMD + "error.c", "put(o, p);", "cmd_put(o, p);", "cmd_parse"),
    (CMD + "error.c", "r->json ? cmd_json_text : cmd_text", "cmd_text", "cmd_parse"),
    (CMD + "error.c", "cmd_to(o, back);", "", "cmd_parse"),
    (CMD + "error.c", "&& !(old && (s->area & CMD_NEW))", "", "cmd_parse"),
    (CMD + "error.c", "if (r->yes) return 0;", "", "cmd_parse"),
    (CMD + "error.c", "if (!o->io->terminal(0))", "if (0)", "cmd_parse"),
    (CMD + "error.c", "int go = ended && same", "int go = same", "cmd_parse"),
    (CMD + "error.c", "same && (n == 1 || n == 3);", "same;", "cmd_parse"),
    (CMD + "error.c", "same &= n < 3 && (b[i] | 32) == yes[n];", "same &= n < 3 && b[i] == yes[n];", "cmd_parse"),
    (CMD + "error.c", "i < got && !ended;", "i < got;", "cmd_parse"),
    (CMD + "error.c", "cmd_text(o, name);\n", "cmd_put(o, name);\n", "cmd_parse"),
    # the cleaning
    (CMD + "out.c", "return c < 0x20 ||", "return c < 0x1b ||", "cmd_text"),
    (CMD + "out.c", "(c >= 0x7f && c < 0xa0)", "(c > 0x7f && c < 0xa0)", "cmd_text"),
    (CMD + "out.c", "(c >= 0x7f && c < 0xa0)", "(c >= 0x7f && c < 0x9b)", "cmd_text"),
    (CMD + "out.c", "c == 0x61c ||", "", "cmd_text"),
    (CMD + "out.c", "(c >= 0x200b && c <= 0x200f)", "(c > 0x200b && c <= 0x200f)", "cmd_text"),
    (CMD + "out.c", "(c >= 0x2028 && c <= 0x202e)", "(c >= 0x2028 && c < 0x202e)", "cmd_text"),
    (CMD + "out.c", "(c >= 0x2060 && c <= 0x206f)", "(c >= 0x2060 && c <= 0x2064)", "cmd_text"),
    (CMD + "out.c", " || c == 0xfeff ||", " ||", "cmd_text"),
    (CMD + "out.c", "c >= 0xc2 && c <= 0xdf", "c >= 0xc0 && c <= 0xdf", "cmd_text"),
    (CMD + "out.c", "c >= 0xf0 && c <= 0xf4", "c >= 0xf0 && c <= 0xf7", "cmd_text"),
    (CMD + "out.c", "if (c == 0xe0) lo = 0xa0;", "", "cmd_text"),
    (CMD + "out.c", "if (c == 0xed) hi = 0x9f;", "", "cmd_text"),
    (CMD + "out.c", "if (c == 0xf0) lo = 0x90;", "", "cmd_text"),
    (CMD + "out.c", "if (c == 0xf4) hi = 0x8f;", "", "cmd_text"),
    (CMD + "out.c", "if ((size_t)i == n) return 0;", "if ((size_t)i == n) return -1;", "cmd_text"),
    (CMD + "out.c", "if (len < 0 || cmd_hidden(c))", "if (len < 0 || (!lines && cmd_hidden(c)))", "cmd_text"),
    (CMD + "out.c", "if (i + 1 == n) break;", "", "fuzz"),
    (CMD + "out.c", "if (p[i + 1] == '\\n') {", "if (1) {", "cmd_text"),
    (CMD + "out.c", "*width += k;", "++*width;", "cmd_text"),
    (CMD + "out.c", "for (; did < n; did++) c->held[c->n++] = p[did];", "", "cmd_text"),
    (CMD + "out.c", "rest(o, c->held, c->n);", "", "cmd_text"),
    (CMD + "out.c", "while (c->n && n) {", "if (c->n && n) {", "cmd_text"),
    (CMD + "out.c", "while (n && o->buf[n - 1] != '\\n') n--;", "", "cmd_text"),
    (CMD + "out.c", "if (!n) n = o->used;", "", "cmd_text"),
    (CMD + "out.c", "if (o->fd != fd) cmd_flush(o);", "", "cmd_text"),
    (CMD + "out.c", "if (v > (max - d) / 10 || d > max) return -1;", "if (v > max / 10) return -1;", "cmd_text"),
    (CMD + "out.c", "if (whole >= 1000 && u < 5) div *= 1000, u++, whole = 1;", "", "cmd_text"),
    (CMD + "out.c", "if (tenth < 100) {", "if (tenth <= 100) {", "cmd_text"),
    (CMD + "json.c", "} else if (cmd_hidden(c)) {", "} else if (c < 0x20) {", "cmd_text"),
    (CMD + "json.c", "c == '\"' || c == '\\\\'", "c == '\"'", "cmd_text"),
    (CMD + "json.c", "j->some &= ~bit;", "", "cmd_text"),
    (CMD + "json.c", "j->list = list ? j->list | bit : j->list & ~bit;", "j->list |= list ? bit : 0;", "cmd_text"),
    (CMD + "out.c", "c == 0xad || ", "", "cmd_text"),
    (CMD + "out.c", "c == 0x115f || ", "", "cmd_text"),
    (CMD + "out.c", "c == 0x180e || ", "", "cmd_text"),
    (CMD + "out.c", "c == 0x3164 || ", "", "cmd_text"),
    (CMD + "out.c", "(c >= 0xfff9 && c <= 0xfffb)", "(c > 0xfff9 && c <= 0xfffb)", "cmd_text"),
    (CMD + "out.c", "c <= 0xe007f", "c < 0xe007f", "cmd_text"),
    (CMD + "out.c", "byte ? 4 : 16;", "byte ? 4 : 12;", "cmd_text"),
    (CMD + "json.c", "(c - 0x10000) >> 10", "c >> 10", "cmd_text"),
    (CMD + "json.c", "if (c > 0xffff) {", "if (0) {", "cmd_text"),
    # answers that can't be written, --version, short names' help
    (CMD + "out.c", "if (!n || (o->fd == 1 && o->failed)) return;", "if (!n) return;", "c2o_run"),
    (CMD + "out.c", "&& o->fd == 1) o->failed = 1;", "&& o->fd == 2) o->failed = 1;", "c2o_run"),
    (CMD + "parse.c", "if (o->failed && !e) {", "if (0) {", "c2o_run"),
    (CMD + "parse.c", "if (o->failed && !e) {", "if (o->failed) {", "c2o_run"),
    (CMD + "parse.c", "if (!r.old) cmd_fail(", "cmd_fail(", "c2o_run"),
    (CMD + "parse.c", "if (has(argc, argv, \"version\", 0) && version(r))", "if (0)", "cmd_parse"),
    (CMD + "parse.c", "c_same(argv[1], \"--version\") && version(&r)", "0", "cmd_parse"),
    (CMD + "parse.c", "cmd_help_old(&r, c);", "cmd_help(&r, c);", "cmd_parse"),
    (CMD + "error.c", "    cmd_to(o, 2);\n    cmd_put(o, what);", "    cmd_put(o, what);", "c2o_run"),
    (CMD + "error.c", "    cmd_to(o, 1);\n    return go", "    return go", "c2o_run"),
    # the command itself
    ("user/c2o/main.c", "if (r <= 0) return -1;", "if (r <= 0) return 0;", "c2o_run"),
    ("user/c2o/main.c", "        p += r;\n        n -= (size_t)r;", "        (void)r;\n        n = 0;", "c2o_run"),
    ("user/c2o/net.c", "if (e == C2O_ENOENT || w->e) return;", "return;", "c2o_run"),
    ("user/c2o/net.c", "        note(&w, e, \"addresses\");\n        cmd", "        cmd", "c2o_run"),
    ("user/c2o/net.c", "    note(&w, e, \"interfaces\");", "", "c2o_run"),
    ("user/c2o/net.c", "    note(&w, e, \"routes\");\n    cmd", "    cmd", "c2o_run"),
    ("user/c2o/net.c", "        note(&w, n, \"counters\");\n    } else", "    } else", "c2o_run"),
    ("user/c2o/net.c", "if (n == C2O_EPRIV) {", "if (n < 0) {", "c2o_run"),
    ("user/c2o/net.c", "if (is_terminal(1)) return 1;", "", "c2o_run"),
    ("user/c2o/net.c", "&& out.type == C2O_T_DEV", "", "c2o_run"),
    ("user/c2o/net.c", "out.dev == con.dev && out.ino == con.ino", "out.dev == con.dev", "c2o_run"),
    ("user/c2o/net.c", "out.dev == con.dev && out.ino == con.ino", "0", "c2o_run"),
    ("user/c2o/net.c", "                r->o->failed = 1;\n", "                ;\n", "c2o_run"),
    # links in the archive
    ("kernel/fs/initfs.c", "if (!n || n >= C2O_PATH_MAX) return 0;", "if (n >= C2O_PATH_MAX) return 0;", "initfs"),
    ("kernel/fs/initfs.c", "if (!n || n >= C2O_PATH_MAX) return 0;", "if (!n || n > C2O_PATH_MAX) return 0;", "initfs"),
    ("kernel/fs/initfs.c", "if (type == INITFS_LINK && !good_target(data, size)) return -1;", "", "initfs"),
    ("kernel/fs/initfs.c", "        if (!p[i]) return 0;\n    return 1;", "        if (!p[i] && i + 1 < n) return 0;\n    return 1;", "initfs"),
    ("kernel/fs/initfs.c", "type != INITFS_DIR && type != INITFS_LINK)", "type != INITFS_DIR && type > 9)", "initfs"),
    ("kernel/fs/initfs.c", "le32(it->base + 8) != 2)", "le32(it->base + 8) > 2)", "initfs"),
    ("kernel/fs/vfs.c", "C2O_O_CREATE | C2O_O_TRUNC | C2O_O_NOFOLLOW,", "C2O_O_CREATE | C2O_O_TRUNC,", "vfs"),
    ("kernel/fs/vfs.c", "} else if (e.type == INITFS_LINK) {", "} else if (0) {", "vfs"),
    ("kernel/fs/vfs.c", "if (l >= 0) r = unpack_parents(", "if (0) r = unpack_parents(", "vfs"),
    ("kernel/fs/vfs.c", "size_t i = base + 1; i < (size_t)len", "size_t i = 1; i < (size_t)len", "vfs"),
    ("kernel/fs/vfs.c", "abs, i, C2O_AT_NOFOLLOW, &st);", "abs, i, 0, &st);", "vfs"),
    ("tools/mkinitfs.py", "if kinds[at] != 3:", "if True:", "mkinitfs"),
    ("tools/mkinitfs.py", "if not leads(kinds, links, name):", "if False:", "mkinitfs"),
    ("tools/mkinitfs.py", "kinds.get(\"/\".join(parts[:-1])) != 2:", "\"/\".join(parts[:-1]) not in kinds:", "mkinitfs"),
    ("tools/mkinitfs.py", "if not data or len(data) >= 4096:", "if not data:", "mkinitfs"),
]
VFS = "kernel/core/cred.c kernel/fs/vfs.c kernel/fs/ramfs.c kernel/fs/path.c kernel/fs/initfs.c kernel/lib/fold.c " \
      "kernel/mm/kmalloc.c kernel/mm/pmm.c kernel/mm/uaccess.c kernel/mm/pgtable.c"


def run(test):
    """0: passed. A mutant that doesn't build is no mutant."""
    if test == "mkinitfs":
        return subprocess.run([sys.executable, "-I", "tests/host/test_mkinitfs.py"], capture_output=True).returncode
    src = {"initfs": "tests/host/test_initfs.c kernel/fs/initfs.c", "vfs": "tests/host/test_vfs.c " + VFS}.get(test)
    if not src:
        src = T + {"fuzz": "fuzz_cmd"}.get(test, "test_" + test) + ".c " + " ".join(CMD + f for f in sorted(os.listdir(CMD)) if f.endswith(".c"))
    extra = ""
    if test == "c2o_run":
        src += "".join(" user/c2o/%s.c" % f for f in ("net", "disk", "packs", "table"))
        extra = " -I" + T + "fake -Iuser -Iuser/c2o"
    c = "clang -std=c11 -D_DEFAULT_SOURCE -O1 -w -fsanitize=address,undefined -fno-sanitize-recover=all -Ikernel/include " \
        "-Itests/host -I" + CMD + " -I" + T + extra
    b = subprocess.run(c.split() + ['-DINITFS_IMG="build/initfs.img"'] + src.split() + ["-o", "mutant"], capture_output=True, text=True)
    if b.returncode:
        sys.exit("doesn't build:\n" + b.stderr[:2000])
    try:
        return subprocess.run(["./mutant"], capture_output=True, timeout=60,
                              env=dict(os.environ, ASAN_OPTIONS="allocator_may_return_null=1")).returncode
    except subprocess.TimeoutExpired:
        return -1


def main():
    if subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True, text=True).stdout.strip() == os.getcwd() \
            or os.path.exists(".git"):
        sys.exit("only in a scratch copy")
    first = int(sys.argv[1]) if len(sys.argv) > 1 else 0
    some = list(enumerate(M))[first:first + int(sys.argv[2]) if len(sys.argv) > 2 else None]
    for t in sorted({m[3] for _, m in some}):
        if run(t):
            sys.exit("test_" + t + " fails without a mutant")
    alive = 0
    for i, (path, what, instead, test) in some:
        with open(path, encoding="utf-8") as f:
            good = f.read()
        if good.count(what) < 1:
            sys.exit("mutant %d: not found in %s: %s" % (i, path, what))
        with open(path, "w", encoding="utf-8") as f:
            f.write(good.replace(what, instead, 1))
        try:
            r = run(test)
        finally:
            with open(path, "w", encoding="utf-8") as f:
                f.write(good)
        if not r:
            alive += 1
            print("ALIVE %d %s: %s -> %s" % (i, path, what, instead), flush=True)
    print("mutants %d-%d: %d, alive: %d" % (first, first + len(some) - 1, len(some), alive))
    sys.exit(1 if alive else 0)


main()
