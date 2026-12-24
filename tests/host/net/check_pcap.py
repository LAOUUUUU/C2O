#!/usr/bin/env python3
"""The independent check: tcpdump reads a capture the core made and must
find no bad checksum and nothing malformed or cut short. Skipped (success)
where there is no tcpdump. Also damages one checksum in a copy and requires
the check to notice, so that a silent tcpdump cannot pass. Our own code."""
import os, re, shutil, struct, subprocess, sys

BAD = re.compile(r"bad cksum|bad udp cksum|wrong icmp cksum|incorrect|\[\||truncated|malformed|invalid|bogus|bad-",
                 re.I)


def dump(tool, path):
    r = subprocess.run([tool, "-nn", "-vv", "-r", path], capture_output=True, text=True)
    if r.returncode:
        sys.exit("check_pcap: tcpdump failed: " + r.stderr)
    return r.stdout


def records(data):
    at = 24
    while at < len(data):
        n = struct.unpack_from("<I", data, at + 8)[0]
        yield at + 16, n
        at += 16 + n


def main():
    path = sys.argv[1]
    tool = shutil.which("tcpdump") or ("/usr/sbin/tcpdump" if os.path.exists("/usr/sbin/tcpdump") else None)
    if not tool:
        print("check_pcap: no tcpdump here, skipped")
        return
    out = dump(tool, path)
    data = open(path, "rb").read()
    frames = list(records(data))
    bad = [line for line in out.splitlines() if BAD.search(line)]
    if bad:
        sys.exit("check_pcap: tcpdump objects:\n" + "\n".join(bad[:20]))
    seen = {"arp": out.count("ARP, "), "udp ok": out.count("[udp sum ok]"),
            "echo": out.count("ICMP echo"), "unreachable": out.count("port 9999 unreachable"),
            "time exceeded": out.count("time exceeded"), "fragments": len(re.findall(r"flags \[\+\]", out))}
    damage = ((17, 14 + 20 + 8), (None, 14 + 8), (1, 14 + 20 + 9))
    if sys.argv[2:] == ["tcp"]:
        seen = {"tcp ok": out.count("(correct)"), "syn": out.count("Flags [SEW]"), "syn-ack": out.count("Flags [S.E]"),
                "fin": len(re.findall(r"Flags \[F[P.]", out)), "sack": out.count("sack "), "timestamps": out.count("TS val"),
                "window scale": out.count("wscale"), "df": out.count("flags [DF]"), "ect": out.count("tos 0x2,ECT(0)"),
                "rst": out.count("Flags [R")}
        damage = ((6, 14 + 20 + 14), (6, 14 + 20 + 33))
    missing = [k for k, v in seen.items() if not v]
    if missing:
        sys.exit("check_pcap: not in tcpdump's reading: %s" % ", ".join(missing))
    # The checker's own check: flip a byte in a UDP datagram, then in an IP
    # header, and an ICMP message.
    for proto, at in damage:
        for off, n in frames:
            f = data[off:off + n]
            if (f[12:14] == b"\x08\x00" and (proto is None or f[23] == proto) and not (f[20] & 0x3f or f[21])
                    and n > at and 14 + int.from_bytes(f[16:18], "big") > at):     # not in the padding
                broken = bytearray(data)
                broken[off + at] ^= 0x01
                with open(path + ".broken", "wb") as h:
                    h.write(broken)
                if not BAD.search(dump(tool, path + ".broken")):
                    sys.exit("check_pcap: tcpdump did not notice a damaged frame (protocol %s)" % proto)
                os.unlink(path + ".broken")
                break
    print("check_pcap: tcpdump reads %d frames, no bad checksum or malformed packet (%s)"
          % (len(frames), ", ".join("%s %d" % kv for kv in seen.items())))


if __name__ == "__main__":
    main()
