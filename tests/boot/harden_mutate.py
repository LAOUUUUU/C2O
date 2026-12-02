#!/usr/bin/env python3
"""Hardening mutation checks (decision 008): each mutant changes one line of
the PAN / PAuth / ranges code, rebuilds, and runs the tests that should
catch it. A mutant that doesn't build proves nothing and is reported.

Run ONLY in a scratch copy of the tree, never the live checkout:
    rsync -a --exclude build --exclude .git <tree>/ <scratch>/
    cd <scratch> && python3 tests/boot/harden_mutate.py
Needs clang/ld.lld/llvm tools and qemu-system-aarch64 on PATH."""
import os, subprocess, sys, tempfile

LOGS = tempfile.mkdtemp(prefix="harden-mutate-")

BOOT = "^(pan|pauth-ret|pauth-ret-el2|pauth-ret-nofpac|pauth-ret-none|pauth-cpus|pauth-cpus-el2|el2-max|user-all-max)$"
MUTANTS = [
    # (name, file, old, new, what runs: "boot:<regex>" or "host")
    ("span-kept", "kernel/arch/arm64/start.S", "    bic     x1, x1, #SCTLR_SPAN\n", "", "boot:^pan$"),
    ("pan-not-set", "kernel/arch/arm64/start.S", "    msr     PAN_REG, x0\n", "", "boot:^pan$"),
    ("enia-not-set", "kernel/arch/arm64/start.S", "    orr     x1, x1, #SCTLR_ENIA\n", "", "boot:^pauth-ret$"),
    ("no-key-load", "kernel/arch/arm64/start.S", "    msr     APIAKEYLO_EL1, x2\n    msr     APIAKEYHI_EL1, x3\n", "",
     "boot:^pauth-cpus$"),
    ("secondary-no-harden", "kernel/arch/arm64/start.S", "    bl      cpu_harden                  /* PAN, the kernel's PAuth key */\n",
     "", "boot:^(pan|pauth-cpus)$"),
    ("no-hcr-bits", "kernel/arch/arm64/start.S", "    orr     x0, x0, #HCR_EL2_APK_API    /* else key writes and PAC trap to EL2 */\n",
     "", "boot:^pauth-ret-el2$"),
    ("no-kernel-key-on-entry", "kernel/arch/arm64/vectors.S", "    pauth_key 8, 1\n", "", "boot:^pauth-cpus$"),
    ("no-el0-key-on-return", "kernel/arch/arm64/vectors.S", "    pauth_key 24, 0                     /* EL0's key; the eret synchronises */\n",
     "", "boot:^pauth-cpus$"),
    ("el0-key-on-every-return", "kernel/arch/arm64/vectors.S", "    b.ne    1f\n    pauth_key 24, 0", "    nop\n    pauth_key 24, 0",
     "boot:^pauth-cpus$"),
    # Survives under TCG (no pipeline to see a stale key): kept as a
    # reminder, the ISB is required by the architecture.
    ("no-isb-after-kernel-key", "kernel/arch/arm64/vectors.S", "    isb                                 /* before trap_entry's first PACIASP */\n",
     "", "boot:^pauth-cpus$"),
    ("no-trap-key-check", "kernel/core/ktest_harden.c", "    if (pac_in_trap != sig)\n", "    if (0)\n",
     "boot:^pauth-cpus$"),  # survives when the key swap works: shows the check isn't what passes the case
    ("el0-key-is-kernel-key", "kernel/core/harden.c", "memcpy(&pauth_state[1], out, 32);",
     "memcpy(&pauth_state[1], out, 16); memcpy(&pauth_state[3], out, 16);", "boot:^pauth-cpus$"),
    ("no-pac-ret", "Makefile", "           -mbranch-protection=pac-ret \\\n", "", "boot:^pauth-ret$"),
    ("pauth-never-on", "kernel/core/harden.c", "        pauth_state[0] = 1;\n", "", "boot:^pauth-ret$"),
    ("no-fpac-hint", "kernel/core/trap.c", "ec == EC_FPAC || (ec == EC_IABT_SAME", "(ec == EC_IABT_SAME", "boot:^pauth-ret$"),
    ("no-nofpac-hint", "kernel/core/trap.c", "(ec == EC_IABT_SAME && top != 0xffff && top != 0)", "(0 && top)",
     "boot:^pauth-ret-nofpac$"),
    ("no-pan-hint", "kernel/core/trap.c", "(f->esr & 0x3c) == 0x0c && f->far < USER_TOP", "0", "boot:^pan$"),
    ("ranges-missing-is-identity", "kernel/core/fdt.c", "    if (!r) return -1;                               /* not reachable from the CPU */\n",
     "    if (!r) return 0;\n", "host"),
    ("ranges-empty-refused", "kernel/core/fdt.c", "    if (len == 0) return 0;                          /* identity */\n",
     "    if (len == 0) return -1;\n", "host"),
    ("ranges-no-end-check", "kernel/core/fdt.c", " || end - child > wlen) continue;", ") continue;", "host"),
    ("ranges-no-offset-check", "kernel/core/fdt.c", "if (*a - child >= wlen || end - child > wlen)", "if (end - child > wlen)",
     "host"),
    ("ranges-no-wrap-check", "kernel/core/fdt.c", "        if (out < par || out + size < out) return -1;   /* wraps */\n", "", "host"),
    ("ranges-first-entry-only", "kernel/core/fdt.c", "        if (*a - child >= wlen || end - child > wlen) continue;",
     "        if (*a - child >= wlen || end - child > wlen) return -1;", "host"),
    ("ranges-parent-cells-wrong", "kernel/core/fdt.c", "uint32_t pac = cells(f, parent, \"#address-cells\", 2);",
     "uint32_t pac = cells(f, bus, \"#address-cells\", 2); (void)parent;", "host"),
    ("ranges-len-check-gone", "kernel/core/fdt.c", "    if (len % entry) return -1;\n", "", "host"),
    ("ranges-one-level", "kernel/core/fdt.c", "        bus = up;\n", "        *addr = a; *size = s; return 0;\n", "host"),
    ("cpu-ids-translated", "kernel/core/fdt.c", "if (fdt_reg_raw(f, c, 0, &id, &size)) continue;",
     "if (fdt_reg(f, c, 0, &id, &size)) continue;", "host"),
]

def run(cmd, log):
    with open(log, "w") as f:
        return subprocess.call(cmd, shell=True, stdout=f, stderr=subprocess.STDOUT)

def main():
    if os.path.isdir(".git"):
        sys.exit("refusing to run in a git checkout: use a scratch copy")
    only = sys.argv[1:]
    caught = survived = broken = 0
    for name, path, old, new, how in MUTANTS:
        if only and name not in only:
            continue
        src = open(path).read()
        if src.count(old) != 1:
            print(f"BROKEN {name}: pattern found {src.count(old)} times in {path}")
            broken += 1
            continue
        open(path, "w").write(src.replace(old, new))
        try:
            if how == "host":
                built = run("nice -n 10 make build/host/test_fdt", f"{LOGS}/{name}-build.log") == 0
                failed = built and run("./build/host/test_fdt", f"{LOGS}/{name}.log") != 0
            else:
                built = run("nice -n 10 make -j3 build/c2o.img", f"{LOGS}/{name}-build.log") == 0
                failed = built and run(f"ONLY='{how[5:]}' sh tests/boot/run.sh build/c2o.img",
                                       f"{LOGS}/{name}.log") != 0
        finally:
            open(path, "w").write(src)
        if not built:
            print(f"BROKEN {name}: did not build")
            broken += 1
        elif failed:
            print(f"caught {name}")
            caught += 1
        else:
            print(f"SURVIVED {name}")
            survived += 1
    run("nice -n 10 make -j3 build/c2o.img build/host/test_fdt", f"{LOGS}/restore.log")
    print(f"logs in {LOGS}")
    print(f"harden mutants: {caught} caught, {survived} survived, {broken} broken")

if __name__ == "__main__":
    main()
