"""Has tcpdump read the captures QEMU's filter-dump made in a boot case:
no bad checksum, nothing malformed, and each kind of packet named is there.
Skipped (success) where there is no tcpdump. Our own code.
  capture.py FILE [REGEX=MINIMUM]..."""
import os
import re
import shutil
import subprocess
import sys

BAD = re.compile(r"bad cksum|bad udp cksum|wrong icmp cksum|incorrect|\[\||truncated|malformed|invalid|bogus|bad-",
                 re.I)


def main():
    tool = shutil.which("tcpdump") or ("/usr/sbin/tcpdump" if os.path.exists("/usr/sbin/tcpdump") else None)
    if not tool:
        print("ok: no tcpdump here, skipped")
        return
    r = subprocess.run([tool, "-nn", "-vv", "-r", sys.argv[1]], capture_output=True, text=True, check=False)
    if r.returncode:
        sys.exit("tcpdump failed: " + r.stderr)
    bad = [line for line in r.stdout.splitlines() if BAD.search(line)]
    if bad:
        sys.exit("tcpdump objects:\n" + "\n".join(bad[:20]))
    counts = []
    for want in sys.argv[2:]:
        regex, least = want.rsplit("=", 1)
        n = len(re.findall(regex, r.stdout))
        counts.append("%s %d" % (regex, n))
        if n < int(least):
            sys.exit("tcpdump found %d of %s, wanted %s" % (n, regex, least))
    print("ok: tcpdump has no complaints (%s)" % ", ".join(counts))


if __name__ == "__main__":
    main()
