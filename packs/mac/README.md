# packs/mac/

The `mac` pack (Mac track M1): a kernel module that adds the Mach-O binary
format and the Darwin personality (`svc #0x80`, number in x16). Built by
[mk/mac.mk](../../mk/mac.mk); see [docs/modules/mac-darwin.md](../../docs/modules/mac-darwin.md)
and [decision 011](../../docs/decisions/011-mach-o-and-darwin-personality.md).

## Files
| File | What |
|---|---|
| [macho.h](macho.h), [macho.c](macho.c) | The Mach-O parser: `macho_probe`, `macho_load` (static arm64 `MH_EXECUTE`, thin or fat, to an `exec_image`), `macho_strerror`. Pure code (no kernel calls), tested on the host by `tests/host/test_macho.c`. |
| [darwin_sys.h](darwin_sys.h), [darwin_sys.c](darwin_sys.c) | The Darwin call layer: x16 decoding, indirect calls, carry-flag results, Darwin errno. Pure; calls come in through `struct darwin_ops`. Tested by `tests/host/test_macho_darwin.c`. |
| [darwin.c](darwin.c) | The module itself (`mac`): registers both, runs write/getpid on the native kernel, kills on unknown calls. Uses only the module export table. |
