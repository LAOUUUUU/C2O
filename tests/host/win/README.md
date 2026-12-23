# tests/host/win/

Host tests for c2o-win's encoder and decoder
([user/lib/win/](../../../user/lib/win/README.md)). Built and run by
[mk/win_proto.mk](../../../mk/README.md), with the `CHECK` macros of the other
host tests, under ASan/UBSan.

- `make -f mk/win_proto.mk test-winproto`: the test, then the freestanding
  check.

## Files
| File | What |
|---|---|
| [test_win_codec.c](test_win_codec.c) | The codec's only test program. |

It holds a hand-written sample of every message (written from
`win_proto.h`, not from the codec's table) with its fields at both edges and
values that must be refused; round trips; truncations; violations generated
from the table; shorter and longer fixed parts (with made-up versions);
skipped events; packet order, descriptors and full packets; every kind of
tail; 300,000 mutated and 300,000 random packets, where whatever is accepted
must encode to the same bytes. A new message needs its sample here.
