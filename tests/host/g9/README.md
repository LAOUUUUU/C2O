# tests/host/g9/

Host tests of the window server ([user/winserver/](../../../user/winserver/README.md)),
the program library `win_client.c` and the heap, under ASan and UBSan.
`make test-ws` runs them alone; they are part of `make test-host`.

| File | What |
|---|---|
| [fake.h](fake.h), [fake.c](fake.c) | A small machine in memory: channels with the kernel's limits, shared memory, a screen that shows only what was flushed, a clock that moves when told, and calls that fail on request. The server gets it as `struct ws_sys`, programs through the system calls below. It aborts on a double close, a wrong unmap or a flush outside the screen, and counts what is left. |
| [c2o.h](c2o.h) | Stands in for `user/lib/c2o.h`, so `win_client.c` is built unchanged. |
| [ws_prog.h](ws_prog.h) | What the server's tests share: starting and ending it, programs that write real packets, their events as one line, what the screen shows. Every `test_w*.c` here is built and run. |
| [test_ws_session.c](test_ws_session.c) | One program's objects and states, through the changes the other parts get: destroys of surfaces, buffers and pools in every relation, slots that stay and are used again, when a buffer is released, what COMMIT applies, configure serials, sub-surface order, masks, cursors, settings, requests passed on, a full room, drawing by other parts, what is at a point; then 60,000 random packets, wrong ones among them, against a model that knows the protocol and nothing of the code: changes, releases, every surface's state and the error at the end have to be the predicted ones, and every count and link is checked again. `test_ws_session random` runs that part alone. |
| [test_ws.c](test_ws.c) | The real loop, session, scene and drawing: the handshake, every error's code, limits at their value and one over, pixels exactly where they belong, releases, clipping, slow readers, no memory, a busy or resized screen, 40 programs and one more, every way to end; then 100,000 random steps of five programs with damaged packets, comparing the screen with a complete redraw. |
| [test_ws_out.c](test_ws_out.c) | The events on their way out: what is joined, 300,000 of them against a model, the queue's limits, packets that only half got away, pings, a dead process whose channel is held. |
| [test_ws_bad.c](test_ws_bad.c) | Programs that misbehave: places, turns by packets, bytes and time, the limits for all programs together, tricks with channels; then 300,000 packets in whole sessions of anything, with failures of the kernel, beside a program whose pictures all have to appear. |
| [test_win_client.c](test_win_client.c) | The library against the real server, and against a strange one: a full channel, no memory, FATAL, a server that leaves, wrong descriptors. |
| [test_heap.c](test_heap.c) | `user/lib/heap.c`. |
| [ws_replay.c](ws_replay.c) | The golden frames for the boot cases. `WS_BENCH=1` times a full screen (build it with -O2). |
| [pure.sh](pure.sh), [pure_probe.c](pure_probe.c) | Whether an object calls anything outside or the kernel, and what that check has to refuse. |
| [mutate.py](mutate.py) | Mutation checks, on a scratch copy only. |
