# user/c2o/

`/bin/c2o`, the one command for everything typed, and its short names `nc ping netinfo df hub mount umount sync`
(decision 038): [docs/modules/commands.md](../../docs/modules/commands.md). Built on [../lib/cmd/](../lib/cmd/README.md)
by [mk/cmd.mk](../../mk/README.md).

## Files
| File | What |
|---|---|
| [table.c](table.c) | Every command. Start here. |
| [run.h](run.h) | The functions the table names. |
| [main.c](main.c) | `main`, `c2o`, `help`, `version`; errors in the short names' form. |
| [net.c](net.c) | N1, N2b: `net` (netinfo), `net ping`, `net connect` and `net listen` (nc). |
| [disk.c](disk.c) | Disk lane D6: `disk` (df), `mount`, `unmount`, `sync`; reads `/dev/mounts`. |
| [packs.c](packs.c) | K7: `packs`, `install`, `remove` (hub). |
| [c2o.ld](c2o.ld) | The linker script: three segments. |
