# user/lib/win/

c2o-win (G8): what a program and the window server say to each other, over
one kernel channel per program: the protocol, its encoder and decoder, and the
program's side of a connection. Both sides compile the same codec,
freestanding (only `memset` and `memcpy` from outside, no allocation). The
server is [user/winserver/](../../winserver/README.md). Host tests: [tests/host/win/](../../../tests/host/win/README.md),
rules in [mk/win_proto.mk](../../../mk/README.md).

## Files
| File | What |
|---|---|
| [win_proto.h](win_proto.h) | The protocol: packets, records, ids, limits, every message, the state page. |
| [win_codec.h](win_codec.h) | The API: writer, reader and the helpers for tails. |
| [win_codec.c](win_codec.c) | One table row per message, the record check, the layout asserts. |
| [win_client.h](win_client.h), [win_client.c](win_client.c) | For programs (G9): find and reach the server, collect and send requests, wait for events, pictures in shared memory. Makes system calls. Tested by [tests/host/g9/](../../../tests/host/g9/README.md). |

## Using it
- **Write:** `win_put` adds one record to a packet in your buffer. It fills in
  the head, the pads and the fields that count the tail, and refuses what
  the other side would refuse. `WIN_C_FULL`: send the packet,
  `win_writer_reset`, add the record again.
- **Read:** the server first calls `win_check_packet`; a packet it refuses
  does nothing. Then call `win_next` until `WIN_C_END`. Any positive result is an
  `enum win_error`; the connection ends. Each record is checked before you
  see it, but a later record of the same packet may still be bad. Close
  the descriptors you didn't take.
- The packet's bytes must not change while you use them (a channel read
  gives your own copy). They may be at any address.
- The codec checks what one record can show: ids are in the program's or the
  server's range, not that the object exists. State (HELLO once, ids going
  up, limits per program, buffers inside their pool) is the server's.

## Version 1 only
The codec has no notion of the agreed version. Before there is a version 2:
- the reader and the writer are told the agreed version;
- the table says which version added each message, field, flag and value;
- the writer leaves out or zeroes what the peer lacks, and the reader refuses
  what that version doesn't have;
- tail elements get their size by version.

## Changing the protocol
A new message is its struct and enum value in `win_proto.h` and one row in
`win_codec.c` (plus its struct in `union win_fixed` and its size assert). A
new field in an old message goes at the end of its struct; then write the
row's `v1` as the old size. Its check must accept 0, which is what an older
peer implies. Raise `WIN_VERSION`: a peer sends a new message or field only
once both agreed on a version that has it, and a new event never carries a
descriptor.
