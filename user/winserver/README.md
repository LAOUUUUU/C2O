# user/winserver/

`/bin/winserver`, the window server (G9). How it works:
[docs/modules/window-server.md](../../docs/modules/window-server.md); why:
[decision 035](../../docs/decisions/035-window-server.md). `/bin/desk`
([../desk.c](../desk.c)) starts it.

| File | What |
|---|---|
| [ws.h](ws.h) | What the parts hold and call: the contract. Start here. |
| [main.c](main.c) | The loop, one call per part; who is connected. |
| [session.c](session.c) | One program's protocol state: packets in, changes out. |
| [outq.c](outq.c) | Its events on their way out. |
| [scene.c](scene.c) | The windows on the desktop, and what has to be drawn again. |
| [damage.c](damage.c) | That, as at most 16 boxes. |
| [compose.c](compose.c) | Scene to pixels, without what is hidden. |
| [pace.c](pace.c), [pace.h](pace.h) | When a frame is made, who is told of it, how long it took. |
| [seat.c](seat.c), [seat.h](seat.h) | What the keyboards and pointers say, and which program hears of it. |
| [keymap.c](keymap.c) | What a key types (US layout). |
| [cursor.c](cursor.c) | The pointer's picture: our own shapes, or a program's. |
| [sys.c](sys.c), [sys.h](sys.h) | The system behind `struct ws_sys`; which descriptor is what. |
| [server.c](server.c) | `main()`, and the line it prints at the end. |

All but `sys.c` and `server.c` make no system call and run on the host too:
[tests/host/g9/](../../tests/host/g9/README.md). Rules in
[mk/winserver.mk](../../mk/README.md); `make test-ws`.
