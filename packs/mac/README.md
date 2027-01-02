# packs/mac/

The `mac` pack (Mac track M1, M2): a kernel module that adds the Mach-O
binary format and the Darwin personality (`svc #0x80`, number in x16), and
(M2) our own dyld and libSystem, so ordinary Mac programs run. Built by
[mk/mac.mk](../../mk/mac.mk); see [docs/modules/mac-darwin.md](../../docs/modules/mac-darwin.md)
and [decision 012](../../docs/decisions/012-mach-o-and-darwin-personality.md).

## Files
| File | What |
|---|---|
| [macho.h](macho.h), [macho.c](macho.c) | The Mach-O parser: `macho_probe`, `macho_load` (arm64, thin or fat, to an `exec_image`: static `MH_EXECUTE` and, since M2, dynamic PIE programs and our dyld), `macho_strerror`. Pure code (no kernel calls), tested on the host by `tests/host/test_macho.c`. |
| [darwin_sys.h](darwin_sys.h), [darwin_sys.c](darwin_sys.c) | The Darwin call layer: x16 decoding, indirect calls, carry-flag results, Darwin errno. Pure; calls come in through `struct darwin_ops`. Tested by `tests/host/test_macho_darwin.c`. |
| [darwin.c](darwin.c) | The module itself (`mac`): registers both, runs the Darwin calls on the native kernel, maps our dyld for dynamic programs and builds XNU's start-up stack (M2), kills on unknown calls. Uses only the service table. |
| [dyld/](dyld/) | c2o-dyld v0 (M2): `fixups.c` (chained fixups, export tries; pure, host-tested by `tests/host/test_dyld.c`), `dyld.c` (self-rebase, mapping, binding, initializers), `start.S`. See [docs/modules/mac-dyld.md](../../docs/modules/mac-dyld.md). |
| [libsystem/](libsystem/) | libSystem v0 (M2): `ls.h` (the shared header and the SDK-visible layouts), `sys.S` (Darwin call stubs), `init.c`, `exit.c`, `string.c`, `ctype.c`, `printf.c`, `stdio.c`, `malloc.c`, `stdlib.c`. Host-tested by `tests/host/test_ls_*.c`. |
