# user/lib/cmd/

c2o-cmd: what every typed command shares (decision 038). How it works and how to add a command:
[docs/modules/commands.md](../../../docs/modules/commands.md). Freestanding, no memory of its own, no system calls.
Tests: [tests/host/cmd/](../../../tests/host/cmd/README.md), run by [mk/cmd.mk](../../../mk/README.md).

## Files
| File | What |
|---|---|
| [cmd.h](cmd.h) | The API. |
| [internal.h](internal.h) | What the files share. |
| [parse.c](parse.c) | From argv to a command, its flags and words; what is close to a mistyped word. |
| [help.c](help.c) | Pages and lists, from the table. |
| [error.c](error.c) | Errors, exit codes, what the kernel's error numbers mean, the `[y/N]` question. |
| [out.c](out.c) | Lines, text from outside made harmless, numbers, sizes, columns. |
| [json.c](json.c) | The JSON writer. |
