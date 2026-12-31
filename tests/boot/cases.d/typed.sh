# /bin/c2o and its short names, typed into the shell (decision 038,
# docs/modules/commands.md). Sourced by tests/boot/run.sh after disk.sh and
# net.sh, whose c2fs_img, disk_dev, net_wanted, net_start and net_check it uses.

# Nothing a terminal could obey came out, and what is JSON is JSON: how many.
typed_check() {  # name, how many JSON lines there have to be
  [ -f "$OUT/$1.log" ] || return 0
  net_check "$1" "$(python3 -I - "$OUT/$1.log" "$2" <<'PY'
import json, sys
b = open(sys.argv[1], "rb").read()
bad = [c for c in b if c < 32 and c not in b"\r\n\t"]
rows = [l for l in b.decode("utf-8", "replace").split("\r\n") if l.startswith(('{"schema"', '{"error"'))]
try:
    for l in rows:
        d = json.loads(l)
        assert set(d) == {"error"} and set(d["error"]) == {"code", "message", "hint"} or d["schema"].startswith("c2o.")
except (ValueError, KeyError, AssertionError) as e:
    sys.exit(print("not JSON:", e, l))
print("ok: %d JSON lines, no control characters" % len(rows) if len(rows) == int(sys.argv[2]) and not bad
      else "wrong: %d JSON lines, control characters %s" % (len(rows), sorted(set(bad))))
PY
)"
}

APPEND="" INPUT="" QEMU_EXTRA="" CPU=cortex-a76
if net_wanted typed-c2o; then
  STEPS='Type help|c2o\r
More about one of them|c2o version --json\r
"c2o.version/1"|c2o nett\r
Did you mean: c2o net?|c2o help disk mount\r
Short name: mount|c2o packs install /share/packs/pktest-2.c2pack\r
installed /share|c2o packs --json\r
"c2o.packs/1"|c2o packs remove pktest\r
[y/N]|n\r
Nothing was changed.|c2o packs remove --yes pktest\r
removed pktest|c2o packs remove pktest --yes\r
c2o packs remove: pktest: not found|c2o packs --jsno\r
no flag|c2o packs instal --json x\r
"usage"|c2o disk --json /tmp /nope\r
"not_found"|c2o disk --bytes /\r
2684|c2o sync\r
c2o disk sync?|c2o disk sync\r
everything is saved|c2o help exit-codes\r
stopped by Ctrl-C|exit 0\r'
  run_case typed-c2o "virt,gic-version=3" 2 \
    "  c2o net ping HOST          asks a host to answer, and times it" \
    "c2o: there is no 'nett'. Did you mean: c2o net? See all with: c2o help" \
    "sh: c2o: exited with 2" \
    "  -r, --read-only  nothing on it can be changed" \
    "c2o: pack: installed pktest 2.0 (serial 2, 3 files, module loaded)" \
    "{\"name\":\"pktest\",\"version\":\"2.0\",\"serial\":2,\"files\":3,\"module\":true}" \
    "Remove the pack 'pktest'? This can't be undone. [y/N] " \
    "c2o packs: there is no flag '--jsno'. See: c2o packs --help" \
    "{\"error\":{\"code\":\"usage\",\"message\":\"there is no 'instal'\",\"hint\":\"Did you mean: c2o packs install? See all with: c2o help packs\"}}" \
    "\"path\":\"/tmp\",\"kind\":\"ram\",\"device\":\"ram\",\"read_only\":false,\"total_bytes\":268435456," \
    "sh: c2o: exited with 4" \
    "/      ram   ram     268435456  " \
    "    5  not to be had now" \
    "c2o: init: ended with status 0"
  typed_check typed-c2o 5
fi

# The eight short names: what they took and printed before they were links.
if net_wanted typed-short; then
  STEPS='Type help|ls /bin\r
l        3 sync|df\r
/dev             dev             0           0           0    -|df /tmp /nope\r
df: /nope: no such file or directory|mount\r
dev on /dev (dev, rw)|mount x\r
usage: mount|umount\r
usage: umount|umount /nope\r
umount: /nope: no such|sync\rhub\r
usage: hub|hub list\r
hub: no packs|hub remove x\r
hub: x: |netinfo\r
route 127.0.0.0/8 on lo0|netinfo -a\r
udp_rx 0|ping -c 1 127.0.0.1\r
1 sent, 1 came back|ping -c 0 127.0.0.1\r
usage: ping|nc 127.0.0.1 9\r
nc: connect: connection refused|nc -l\r
usage: nc|df --help\r
More than that: c2o help disk|sync --version\r
C2O, build |exit 0\r'
  run_case typed-short "virt,gic-version=3" 2 \
    "Mounted on       Kind          KiB        Used        Free  Use" \
    "sh: df: exited with 1" \
    "ram on / (ram, rw)" \
    "usage: mount | mount [-r] DEVICE DIR" \
    "sh: mount: exited with 1" \
    "usage: umount DIR..." \
    "umount: /nope: no such file or directory" \
    "sh: umount: exited with 1" \
    "usage: hub list | hub install FILE | hub remove NAME" \
    "hub: x: not found, or a pack it needs isn't installed" \
    "sh: hub: exited with 1" \
    "lo0: up, MTU 65535" \
    "  address 127.0.0.1/8" \
    "56 bytes from 127.0.0.1: seq 1 ttl 64 time " \
    "usage: ping [-c count] [-s bytes] [-i ms] address" \
    "sh: ping: exited with 2" \
    "sh: nc: exited with 1" \
    "usage: nc address port, or nc -l port" \
    "sh: nc: exited with 2" \
    "df [dir...]" \
    "c2o: init: ended with status 0, 0 orphans reaped, all pages back"
  typed_check typed-short 0
fi

# The network, with somebody at the other end who sends what a terminal would obey.
if net_wanted typed-net; then
  mkdir -p "$OUT"
  net_start "$OUT/typed-net.port" "$NETDIR/tcphost.py" serve 60
  typed_pid=$NETPID
  read -r port < "$OUT/typed-net.port"
  back=$(python3 -I -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
  net_start "$OUT/typed-net.visit" "$NETDIR/tcphost.py" visit "$back" 60
  # Ctrl-D (\004) ends our side, so what is typed next is the shell's.
  STEPS="Type help|c2o net --json\r
\"c2o.net/1\"|c2o net ping -c 2 --every 100 10.0.2.2\r
2 sent, 2 came back|c2o net ping example.org\r
isn't an address|c2o net connect 10.0.2.2 70000\r
from 1 to 65535|c2o net connect 127.0.0.1 9\r
c2o net connect: 127.0.0.1: connection refused|c2o net connect 10.0.2.2 $port\rescapes\r\004
second line|c2o net listen 7000\r
the visitor's line|from the guest\r\004exit 0\r"
  APPEND="$NETADDR" QEMU_EXTRA="$MMIO,netdev=n0 -netdev user,id=n0,hostfwd=tcp:127.0.0.1:$back-:7000"
  run_case typed-net "virt,gic-version=3" 2 \
    "\"addresses\":[{\"address\":\"10.0.2.15\",\"prefix\":24}]" \
    "\"destination\":\"0.0.0.0\",\"prefix\":0,\"gateway\":\"10.0.2.2\",\"interface\":\"net0\"" \
    "\"udp_rx\":0," \
    "56 bytes from 10.0.2.2: seq 2 ttl 255 time " \
    "c2o net ping: 'example.org' isn't an address. Give four numbers, like 10.0.2.2: names don't work yet." \
    "c2o net connect: PORT is a number from 1 to 65535, not '70000'. See: c2o net connect --help" \
    "Nothing takes connections there: check the port." \
    "from outside: \\x1b[2J\\x1b]0;owned\\x07 \\u{202e} \\xff end é" \
    "the visitor's line" \
    "c2o: init: ended with status 0"
  typed_check typed-net 1
  grep -qF "got: b'from the guest" "$OUT/typed-net.visit" && got="ok: the visitor read what was typed" || got="the visitor got nothing"
  [ -f "$OUT/typed-net.log" ] && net_check typed-net "$got"
  net_stop
  NETPID=$typed_pid; net_stop
  STEPS="" INPUT="" APPEND="" QEMU_EXTRA=""
fi

if net_wanted typed-disk; then
  I=$(c2fs_img typed)
  APPEND="c2o.data=none" QEMU_EXTRA=$(disk_dev "$I" d0)
  STEPS='Type help|mkdir /data\rc2o disk mount --read-only /dev/vd0p4 /data\r
mounted /dev/vd0p4 on /data (read-only)|c2o disk\r
  read-only|c2o disk --json /data/hello.txt\r
"c2o.disk/1"|c2o disk mount /dev/vd0p4 /data\r
c2o disk mount: /dev/vd0p4 on /data: in use|c2o disk unmount /data /nope\r
c2o disk unmount: /nope: no such|c2o disk mount /dev/vd0p4 /data\recho kept > /data/note\rc2o disk sync\r
everything is saved|c2o disk unmount /data\rc2o disk mount /dev/vd0p3 /data\r
or not a valid file system|exit 0\r'
  run_case typed-disk "virt,gic-version=3" 2 \
    "c2o: c2fs: /data is /dev/vd0p4, read-only (" \
    "/data  c2fs  /dev/vd0p4   17 MB" \
    "\"path\":\"/data/hello.txt\",\"kind\":\"c2fs\",\"device\":\"/dev/vd0p4\",\"read_only\":true,\"total_bytes\":16777216," \
    "in use. Close what uses it" \
    "unmounted /data" \
    "sh: c2o: exited with 4" \
    "c2o: c2fs: /data is /dev/vd0p4, read-write (" \
    "c2o: c2fs: /data unmounted (/dev/vd0p4 closed cleanly)" \
    "c2o disk mount: /dev/vd0p3 on /data: I/O error, or not a valid file system. Check that it is the right device." \
    "c2o: init: ended with status 0"
  typed_check typed-disk 1
  STEPS="" APPEND="" QEMU_EXTRA=""
fi

# The smallest machine: every page there is, back at the end.
if net_wanted typed-small; then
  MEM=10M STEPS='Type help|c2o\r
More about one|c2o net ping -c 1 -s 65000 127.0.0.1\r
1 sent, 1 came back|c2o disk\rc2o packs\r
no packs installed|exit 0\r'
  run_case typed-small "virt,gic-version=3" 1 \
    "65000 bytes from 127.0.0.1: seq 1 ttl 64 time " \
    "c2o: init: ended with status 0, 0 orphans reaped, all pages back"
  typed_check typed-small 0
  MEM=512M STEPS=""
fi
STEPS=""
