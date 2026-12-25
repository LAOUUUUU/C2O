# kernel/net/

The network stack ([docs/modules/net.md](../../docs/modules/net.md)). The
driver is in [../drivers/](../drivers/README.md) (`virtio_net.cpp`).

| File | What |
|---|---|
| [netk.c](netk.c) | N1: the core in the kernel: lock, memory, time, the `net` thread, interfaces, `c2o.net=`, the `net_config` call. |
| [sock.c](sock.c) | N1: sockets as file descriptors: calls 78-84 and 86-88, read, write, readiness, close. |
| [stream.c](stream.c), [sock_int.h](sock_int.h) | N2b: TCP sockets: connecting, accepting, a program's bytes in and out, options ([decision 037](../../docs/decisions/037-stream-sockets.md)); what the two files share. |
| [netabi.c](netabi.c) | N1: errors, addresses, names and the boot option between the calls and the core (pure). |

## Subfolders
- [core/](core/README.md): the pure core: no kernel calls.
