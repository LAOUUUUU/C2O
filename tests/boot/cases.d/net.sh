# The network (N1, decision 034, docs/modules/net.md): /bin/nettest over the
# loopback, on QEMU's user network with a UDP echo server on 127.0.0.1, and
# against a scripted peer that sends broken frames. Everything stays on this
# machine. Sourced by tests/boot/run.sh. NET_HVF=1 (a Mac) adds the same
# under Apple's hypervisor.
NETDIR="$(dirname "$0")/net"
NETADDR="c2o.net=10.0.2.15/24,10.0.2.2"
net_wanted() { [ -z "$ONLY" ] || echo "$1" | grep -qE "$ONLY"; }
# One more check of case $1, whose text must begin with "ok": a failure
# counts as the case's.
net_check() {  # name, text
  case "$2" in
    ok*) echo "     $2" ;;
    *) echo "FAIL $1: $2"; fails=$((fails + 1)) ;;
  esac
}
net_start() {  # output file, program, its arguments...: in the background, $NETPID; waits for its first line
  : > "$1"
  out="$1"; shift
  python3 "$@" > "$out" 2>/dev/null </dev/null &
  NETPID=$!
  for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
    [ -s "$out" ] && break
    sleep 0.1
  done
}
net_stop() { kill "$NETPID" 2>/dev/null; wait "$NETPID" 2>/dev/null; }

# No device: sockets, waiting, closing, people; then threads at random.
for n in 1 4; do
  APPEND="c2o.test=net c2o.nettest=local"
  run_case net-local-${n}cpu "virt,gic-version=3" $n \
    "c2o: user: nettest: calls ok" \
    "c2o: user: nettest: refusals ok" \
    "c2o: user: nettest: batches ok" \
    "c2o: user: nettest: echo ok" \
    "c2o: user: nettest: waiting and closing ok" \
    "c2o: user: nettest: people ok" \
    "c2o: test: net: all pages back" \
    "c2o: powering off"
  APPEND="c2o.test=net c2o.nettest=stress"
  run_case net-stress-${n}cpu "virt,gic-version=3" $n \
    "c2o: user: nettest: stress ok" \
    "c2o: test: net: all pages back"
done
APPEND="c2o.test=net c2o.nettest=none $NETADDR"
run_case net-none "virt,gic-version=3" 2 \
  "c2o: net: c2o.net= given, but there is no network device" \
  "c2o: user: nettest: no device ok" \
  "c2o: test: net: all pages back"
# A gateway outside the subnet: none of the setup stays.
APPEND="c2o.test=net c2o.nettest=refused c2o.net=10.0.2.15/24,10.0.3.2" QEMU_EXTRA="-device virtio-net-device"
run_case net-refused "virt,gic-version=3" 2 \
  "c2o: net: net0: c2o.net= refused (-37), nothing set up" \
  "c2o: user: nettest: refused setup ok" \
  "c2o: test: net: all pages back"
QEMU_EXTRA=""
# 10 MiB (as small-ram): a pool of 1/8 of that, fewer sockets, the same
# promises.
APPEND="c2o.test=net c2o.nettest=small" MEM=10M
run_case net-small "virt,gic-version=3" 1 \
  "c2o: user: nettest: small machine ok" \
  "c2o: test: net: all pages back"
MEM=512M

# QEMU's user network. 10.0.2.2 is the Mac: the echo server's port on
# 127.0.0.1.
net_user() {  # name machine cpus word device-arguments [expected lines...]
  nu_name="$1"; nu_machine="$2"; nu_cpus="$3"; nu_word="$4"; nu_dev="$5"; shift 5
  net_wanted "$nu_name" || return 0
  mkdir -p "$OUT"
  nu_before=$cases
  net_start "$OUT/$nu_name.port" "$NETDIR/echo.py" 200
  read -r port < "$OUT/$nu_name.port"
  cap="$OUT/$nu_name.pcap"
  APPEND="c2o.test=net c2o.nettest=$(echo "$nu_word" | sed "s/PORT/$port/") $NETADDR"
  QEMU_EXTRA="$nu_dev,netdev=n0 -netdev user,id=n0 -object filter-dump,id=fd,netdev=n0,file=$cap"
  run_case "$nu_name" "$nu_machine" "$nu_cpus" "$@" "c2o: test: net: all pages back"
  net_stop
  [ "$cases" != "$nu_before" ] && [ "$nu_word" != "dead" ] &&
    net_check "$nu_name" "$(python3 "$NETDIR/capture.py" "$cap" "Request who-has=1" "udp sum ok=4" 2>&1)"
  rm -f "$cap"
  APPEND="" QEMU_EXTRA=""
}
MMIO="-device virtio-net-device" PCI="-device virtio-net-pci,romfile="
MODERN="-global virtio-mmio.force-legacy=false $MMIO"
for n in 1 4; do
  net_user net-user-${n}cpu "virt,gic-version=3" $n gw,PORT "$MMIO" \
    "c2o: net: net0: virtio-net (legacy), 52:54:00:12:34:56, MTU 1500, link up, 128 receive slots" \
    "c2o: net: net0: 10.0.2.15/24, gateway 10.0.2.2 (c2o.net=)" \
    "c2o: user: nettest: gateway ok"
  net_user net-user-pci-${n}cpu "virt,gic-version=3" $n gw,PORT "$PCI" \
    "c2o: net: net0: virtio-net (pci), " \
    "c2o: user: nettest: gateway ok"
done
net_user net-user-modern "virt,gic-version=3" 4 gw,PORT "$MODERN" \
  "c2o: net: net0: virtio-net (modern), " \
  "c2o: user: nettest: gateway ok"
net_user net-user-msi "virt,gic-version=3,msi=gicv2m" 4 gw,PORT "$PCI" \
  "MSI-X, 3 vectors" \
  "c2o: user: nettest: gateway ok"
net_user net-rate "virt,gic-version=3" 4 rate,PORT "$PCI" \
  "c2o: user: nettest: rate: 1472 bytes: "
# An MTU from the device; a device with none of the features we take, short
# queues, and one that dies.
net_user net-mtu "virt,gic-version=3" 2 mtu,PORT,1400 "$MODERN,host_mtu=1400" \
  "MTU 1400, link up" \
  "c2o: user: nettest: mtu and setup ok"
net_user net-bare "virt,gic-version=3" 2 rate,PORT "$MMIO,mac=52:54:00:aa:bb:cc,status=off,mrg_rxbuf=off,csum=off,guest_csum=off,gso=off,ctrl_vq=off,rx_queue_size=256,indirect_desc=off,event_idx=off,any_layout=off" \
  "52:54:00:aa:bb:cc, MTU 1500, link up" \
  "c2o: user: nettest: rate: 1472 bytes: "
net_user net-dead "virt,gic-version=3" 4 dead "$PCI" \
  "c2o: net: net0: the device broke the protocol; it is reset and the interface is dead" \
  "c2o: user: nettest: dead device ok"

# The cable goes out and comes back, then both while the machine is stopped,
# all of it twice (link.py, through QMP).
if net_wanted net-link; then
  mkdir -p "$OUT"
  sock=$(mktemp -u /tmp/c2o-net-link.XXXXXX)      # short: a socket's path is at most 104 bytes
  net_start "$OUT/net-link.ready" "$NETDIR/link.py" "$sock" "$OUT/net-link.log" 200
  linkpid=$NETPID
  net_user net-link "virt,gic-version=3" 2 link,PORT "-qmp unix:$sock,server=on,wait=off $PCI" \
    "c2o: net: net0: link down" \
    "c2o: net: net0: link up" \
    "c2o: user: nettest: cable ok"
  kill "$linkpid" 2>/dev/null; wait "$linkpid" 2>/dev/null
  rm -f "$sock"
fi

# The scripted peer: broken frames with good ones between them, then a flood
# for ports nobody reads.
net_peer() {  # name cpus word device-arguments [expected lines...]
  np_name="$1"; np_cpus="$2"; np_word="$3"; np_dev="$4"; shift 4
  net_wanted "$np_name" || return 0
  mkdir -p "$OUT"
  np_before=$cases
  net_start "$OUT/$np_name.ports" "$NETDIR/peer.py" "$OUT/$np_name.report" 200
  read -r ours theirs < "$OUT/$np_name.ports"
  LIMIT=60                              # thousands of answers from a Python program on a Mac that may be busy
  APPEND="c2o.test=net c2o.nettest=$np_word $NETADDR"
  QEMU_EXTRA="$np_dev,netdev=n0 -netdev dgram,id=n0,local.type=inet,local.host=127.0.0.1,local.port=$theirs,remote.type=inet,remote.host=127.0.0.1,remote.port=$ours"
  run_case "$np_name" "virt,gic-version=3" "$np_cpus" "$@" "c2o: test: net: all pages back"
  net_stop
  [ "$cases" != "$np_before" ] && net_check "$np_name" "$(cat "$OUT/$np_name.report" 2>&1)"
  APPEND="" QEMU_EXTRA="" LIMIT=20
}
net_peer net-peer-1cpu 1 peer "$MMIO" "c2o: user: nettest: peer ok"
net_peer net-peer-4cpu 4 peer "$PCI" "c2o: user: nettest: peer ok"
net_peer net-flood 2 flood "$PCI" "c2o: user: nettest: flood ok"

# The shell's programs, as a person would use them.
if net_wanted net-shell; then
  INPUT=$(printf 'ping -c 2 -i 100 10.0.2.2\rping -c 1 127.0.0.1\rping 10.0.2\rnetinfo\rexit 0\r')
  APPEND="$NETADDR" QEMU_EXTRA="$MMIO,netdev=n0 -netdev user,id=n0"
  run_case net-shell "virt,gic-version=3" 2 \
    "56 bytes from 10.0.2.2: seq 2 ttl 255 time " \
    "2 sent, 2 came back, fastest " \
    "56 bytes from 127.0.0.1: seq 1 ttl 64 time " \
    "usage: ping [-c count] [-s bytes] [-i ms] address" \
    "net0: up, MTU 1500, virtio-net, 52:54:00:12:34:56" \
    "  address 10.0.2.15/24" \
    "route 0.0.0.0/0 by 10.0.2.2 on net0" \
    "icmp_echo_replied 1"
  INPUT=""
fi

# Two C2Os on one cable: ping, and datagrams of up to 65507 bytes (45
# fragments) both ways, with a capture of what went over it.
if net_wanted net-two && shard_take; then
  mkdir -p "$OUT"
  ports=$(python3 -c 'import socket
s = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2)]
for x in s: x.bind(("127.0.0.1", 0))
print(*(x.getsockname()[1] for x in s))')
  a=${ports% *}; b=${ports#* }
  cases=$((cases + 1))
  two() {  # log, own port, other port, mac, address, words
    timeout $((60 * ${BOOT_SLOW:-1})) qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a76 -smp 2 -m 256M \
      -nographic -monitor none -serial stdio -nic none -kernel "$IMG" -append "c2o.test=net-once c2o.nettest=$6 c2o.net=$5/24" \
      -netdev "dgram,id=n0,local.type=inet,local.host=127.0.0.1,local.port=$2,remote.type=inet,remote.host=127.0.0.1,remote.port=$3" \
      -device "virtio-net-pci,romfile=,netdev=n0,mac=$4" $7 > "$1" 2>&1 </dev/null
  }
  two "$OUT/net-two-b.log" "$b" "$a" 52:54:00:00:00:0b 10.7.0.2 serve "" &
  NETPID=$!
  two "$OUT/net-two-a.log" "$a" "$b" 52:54:00:00:00:0a 10.7.0.1 talk,10.7.0.2 \
    "-object filter-dump,id=fd,netdev=n0,file=$OUT/net-two.pcap"
  wait "$NETPID"
  if grep -q "nettest: talk ok" "$OUT/net-two-a.log" && grep -q "nettest: served" "$OUT/net-two-b.log" &&
     grep -q "net: all pages back" "$OUT/net-two-a.log" && grep -q "net: all pages back" "$OUT/net-two-b.log"; then
    echo "ok   net-two"
    net_check net-two "$(python3 "$NETDIR/capture.py" "$OUT/net-two.pcap" "Request who-has=1" "Reply .* is-at=1" "ICMP echo request=1" "ICMP echo reply=1" "udp sum ok=6" "flags \[\+\]=100" 2>&1)"
  else
    echo "FAIL net-two"; fails=$((fails + 1)); sed 's/^/     | /' "$OUT/net-two-a.log" "$OUT/net-two-b.log"
  fi
fi

if [ "${NET_HVF:-0}" = 1 ]; then
  CPU=host
  net_user net-hvf-user "virt,gic-version=3,accel=hvf" 4 gw,PORT "$PCI" "c2o: user: nettest: gateway ok"
  net_user net-hvf-mmio "virt,gic-version=3,accel=hvf" 1 gw,PORT "$MMIO" "c2o: user: nettest: gateway ok"
  net_user net-hvf-rate "virt,gic-version=3,accel=hvf" 4 rate,PORT "$PCI" "c2o: user: nettest: rate: 1472 bytes: "
  CPU=cortex-a76
fi
APPEND="" QEMU_EXTRA="" INPUT=""
