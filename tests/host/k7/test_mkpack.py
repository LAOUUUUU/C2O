#!/usr/bin/env python3
"""Tests for tools/mkpack.py's command line: keygen (mode 600, never
overwrites), refusing a key others can read, build + show round trip with
the right and the wrong public key, a tampered manifest, --openssl signing,
and sign-index. Usage: test_mkpack.py BUILDDIR. Our own code."""
import os, stat, subprocess, sys, tempfile

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools")
MKPACK = os.path.join(TOOLS, "mkpack.py")
sys.path.insert(0, TOOLS)
import mkpack  # noqa: E402

checks = failed = 0


def check(cond, what):
    global checks, failed
    checks += 1
    if not cond:
        failed += 1
        print("test_mkpack: FAILED: " + what)


def run(*args):
    return subprocess.run([sys.executable, "-I", MKPACK] + list(args), capture_output=True, text=True)


def main(build):
    sample = os.path.join(build, "k7", "oracle", "O2", "sample.o")
    with tempfile.TemporaryDirectory() as d:
        key = os.path.join(d, "dev.key")
        r = run("keygen", key)
        check(r.returncode == 0 and "key id" in r.stdout, "keygen works")
        check(stat.S_IMODE(os.stat(key).st_mode) == 0o600, "key file is mode 600")
        before = open(key).read()
        check(run("keygen", key).returncode != 0 and open(key).read() == before, "keygen never overwrites")
        pub = run("pubkey", key).stdout.split()[2].rstrip(",")   # "public key <hex>, key id <hex>"
        check(len(bytes.fromhex(pub)) == 32, "pubkey prints 32 bytes")
        c = run("pubkey", "--c", key).stdout
        check(c.startswith("{ { 0x") and "key id" in c, "pubkey --c prints a keyring entry")

        lib = os.path.join(d, "libx.so")
        with open(lib, "wb") as f:
            f.write(b"library bytes" * 10)
        out = os.path.join(d, "x.c2pack")
        args = ["build", "--key", key, "--name", "linux-support", "--version", "0.1.0", "--serial", "3",
                "--lib", lib + ":lib/libx.so", "--exec", lib + ":bin/x", "--dep", "x86-translator:2"]
        if os.path.exists(sample):
            args += ["--module", sample, "--api", "1"]
        r = run(*(args + ["-o", out]))
        check(r.returncode == 0, "build works: " + r.stderr)
        r = run("show", out, "--pub", pub)
        check(r.returncode == 0 and "signature: good" in r.stdout and "linux-support" in r.stdout,
              "show checks the signature with the right key")
        other = mkpack.public_key(bytes(32)).hex()
        r = run("show", out, "--pub", other)
        check(r.returncode != 0 and "BAD" in r.stdout, "show refuses the wrong key")
        data = bytearray(open(out, "rb").read())
        data[70] ^= 1   # a manifest byte
        bad = os.path.join(d, "bad.c2pack")
        with open(bad, "wb") as f:
            f.write(bytes(data))
        check(run("show", bad, "--pub", pub).returncode != 0, "show refuses a tampered manifest")

        r = run(*(args + ["--openssl", "-o", out + "2"]))
        check(r.returncode == 0 and open(out, "rb").read() == open(out + "2", "rb").read(),
              "--openssl signs the same bytes (Ed25519 is deterministic)")
        r = run("build", "--key", key, "--name", "y", "--version", "1", "--serial", "1", "--module", lib,
                "-o", out + "3")
        check(r.returncode != 0, "a module without --api is refused")

        idx = os.path.join(d, "packs.json")
        with open(idx, "w") as f:
            f.write('{"schema":1,"packs":[]}\n')
        check(run("sign-index", "--key", key, idx).returncode == 0, "sign-index works")
        blk = open(idx + ".sig", "rb").read()
        check(len(blk) == 80 and blk[:8] == mkpack.SIG_MAGIC and
              mkpack.verify(bytes.fromhex(pub), mkpack.DOMAIN_INDEX + open(idx, "rb").read(), blk[16:]),
              "the index signature checks out over its domain")

        os.chmod(key, 0o644)
        r = run(*(args + ["-o", out + "4"]))
        check(r.returncode != 0 and "chmod 600" in r.stderr, "a key others can read is refused")
    print("test_mkpack: %d checks, %d failed" % (checks, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
