# tests/boot/net/

Helpers of the network's boot cases ([../cases.d/net.sh](../cases.d/net.sh)).
They use 127.0.0.1 only. The scripted peer paces itself by the guest's ARP
answers, not by the clock: a Mac with its display off stretches a wait of
2 ms to about 100.

| File | What |
|---|---|
| [echo.py](echo.py) | A UDP echo server the guest reaches through QEMU's user network. |
| [peer.py](peer.py) | A scripted host on the other end of `-netdev dgram`: broken frames, a flood, and a check of every frame the guest sends. |
| [tcphost.py](tcphost.py) | TCP on 127.0.0.1: a server that does what a connection's first line says (echo, reset, a sink that compares SHA-256, a source), 50 clients for a forwarded port, and one visitor whose text a terminal must not obey. |
| [tcppeer.py](tcppeer.py) | `peer.py` with a TCP of its own that breaks the rules: silence, window tricks, junk, a SYN flood, resets; keeps a capture of the guest's frames. |
| [relay.py](relay.py) | A bad cable between two C2Os: loses, doubles and reorders frames, and loses the first two answers to each FIN. |
| [link.py](link.py) | Pulls the cable and puts it back, through QMP. |
| [capture.py](capture.py) | Has `tcpdump` read a capture from QEMU's `filter-dump`. |
